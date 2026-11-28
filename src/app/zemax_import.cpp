#include "project.hpp"
#include <QMap>
#include <QJsonArray>
#include <QRegularExpression>
#include <QSet>
#include <QStringConverter>
#include <algorithm>

using namespace optics;
namespace {
[[noreturn]] void fail(const QString& message) {
    throw std::invalid_argument(("Zemax ZMX: " + message).toStdString());
}
double numeric(const QStringList& args, qsizetype index, const QString& record) {
    bool ok = false;
    const double v = args.value(index).toDouble(&ok);
    if (!ok || !std::isfinite(v)) fail("неверное число в записи " + record);
    return v;
}
int integer(const QStringList& args, qsizetype index, int low, int high, const QString& record) {
    const double v = numeric(args,index,record);
    if (v < low || v > high || std::floor(v) != v) fail("неверный номер или количество в записи " + record);
    return int(v);
}
struct Row {
    Surface surface;
    QString type = "STANDARD";
    QMap<int,double> parameters;
    bool curvature=false, thickness=false, diameter=false, infinite=false;
    bool floatingAperture = false;
    int aperturePickup = 0;
};
// Our finite-conjugate pupil is referenced to the first vertex. Zemax's EPD
// is at the paraxial entrance pupil; transfer it through the pre-stop ABCD.
double pupilScale(const SequentialSystem& s, const Catalog& c) {
    if (s.objectDistance == 0) return 1;
    double A=1,B=0,C=0,D=1,n=1;
    for (size_t i=0;i<s.stop;++i) {
        const auto& a=s.surfaces[i];
        const double next=c.get(a.material).index(s.wavelengths[s.primary].um);
        const double power=a.radius==0?0:(next-n)/a.radius;
        C-=power*A; D-=power*B; n=next;
        A+=a.thickness/n*C; B+=a.thickness/n*D;
    }
    if (std::abs(A)<1e-12 || std::abs(A+B/s.objectDistance)<1e-12)
        fail("входной зрачок в особом сопряжении");
    return std::abs(A/(A+B/s.objectDistance));
}
}

Project importZemax(const QByteArray& bytes, const Catalog& catalog) {
    if (bytes.isEmpty() || bytes.size()>32*1024*1024) fail("пустой файл или размер превышает 32 МБ");
    // Zemax files occur as ASCII/UTF-8 and UTF-16 with a BOM. Also recognize
    // BOM-less UTF-16 by the first ASCII keyword, not by the host byte order.
    QStringDecoder decoder(bytes.startsWith("\xff\xfe") || bytes.startsWith("\xfe\xff")
        ? QStringConverter::Utf16 : bytes.size()>1 && bytes[1]=='\0'
        ? QStringConverter::Utf16LE : bytes[0]=='\0' ? QStringConverter::Utf16BE : QStringConverter::Utf8);
    QString text=decoder.decode(bytes);
    if (decoder.hasError()) fail("неверная кодировка. Используйте ASCII, UTF-8 или UTF-16");
    if (text.startsWith(QChar(0xfeff))) text.remove(0,1);
    if (text.contains(QChar(0))) fail("двоичный файл. Сохраните схему в текстовом формате .ZMX");
    Project p; p.catalog=catalog;
    auto& s=p.system;
    s.surfaces.clear(); s.fields.clear(); s.wavelengths.clear(); s.solves.clear();
    s.defocus=0; s.objectDistance=0; s.primary=0;
    std::vector<Row> rows;
    QMap<QString,std::vector<double>> fieldData;
    QMap<int,Wavelength> waves;
    int fieldCount=-1,waveCount=-1,primary=1,stop=-1;
    bool mode=false,units=false,aperture=false,fieldType=false;
    double fNumber=0, objectNA=0, unitsToMm=1;
    bool floatByStop=false,afocal=false;
    QJsonArray warnings,sourceSurfaceNumbers;
    auto warn=[&](const QString& message){if(!warnings.contains(message))warnings.append(message);};
    // These records describe display, analysis defaults or cached results.
    // Everything else must be interpreted explicitly or rejected.
    const QSet<QString> metadata={"VERS","NOTE","PFIL","LANG","GCAT",
        "SDMA","OMMA","ROPD","PICB","POLS","GSTD","NSCD","COFN","GLRS",
        "EFFL","PUPD","HIDE","SLAB","MEMA","SCOL","POPS","VDSZ","FIMP"};
    const QRegularExpression whitespace("\\s+");
    int lineNumber=0;
    for (const auto& raw:text.split('\n')) {
        ++lineNumber;
        const auto line=raw.trimmed();
        if (line.isEmpty() || line.startsWith('!')) continue;
        const auto tokens=line.split(whitespace,Qt::SkipEmptyParts);
        const auto key=tokens.front().toUpper();
        const auto args=tokens.mid(1);
        const auto context=key+" в строке "+QString::number(lineNumber);
        if (key=="MODE") { if(args.value(0)!="SEQ") fail("поддерживается последовательный режим MODE SEQ"); mode=true; }
        else if (key=="UNIT") {
            const auto unit = args.value(0);
            if (unit == "IN") unitsToMm = 25.4;
            else if (unit == "CM") unitsToMm = 10;
            else if (unit != "MM") fail("неподдерживаемая единица длины " + unit);
            units = true;
        }
        else if (key=="RAIM") {
            s.rayAiming = RayAiming(integer(args, 1, 0, 2, context) + 1);
        }
        else if (key=="OBNA") {
            if (aperture) fail("несколько определений апертуры");
            objectNA = numeric(args, 0, context);
            if (objectNA <= 0 || objectNA >= 1) fail("числовая апертура объекта должна быть между 0 и 1");
            aperture = true;
        }
        else if (key=="NAME") s.name=line.mid(4).trimmed().toStdString();
        else if (key=="ENPD") { if(aperture)fail("несколько определений апертуры"); s.pupilDiameter=numeric(args,0,context); aperture=true; }
        else if (key=="FNUM") {
            if(aperture)fail("несколько определений апертуры");
            fNumber=numeric(args,0,context);
            if(fNumber<=0 || (args.size()>1 && integer(args,1,0,1,context)!=0))fail("поддерживается положительное FNUM для бесконечного сопряжения");
            aperture=true;
        }
        else if(key=="FLOA") {
            if(aperture || !args.isEmpty())fail("некорректное определение апертуры FLOA");
            floatByStop=true;aperture=true;
        }
        else if (key=="FTYP") {
            s.fieldType=FieldType(integer(args,0,0,2,context));
            if(args.size()<4) fail("FTYP должен содержать число полей и длин волн");
            if(integer(args,1,0,1,context)!=0)fail("радиальная нормализация полей пока не поддерживается");
            fieldCount=integer(args,2,1,50,context); waveCount=integer(args,3,1,20,context); fieldType=true;
            if(args.size()>6)afocal=integer(args,6,0,1,context)!=0;
        }
        else if (key=="XFLN" || key=="YFLN" || key=="FWGN") {
            if(fieldData.contains(key)) fail("повтор записи "+context);
            auto& values=fieldData[key];
            for(qsizetype i=0;i<args.size();++i)values.push_back(numeric(args,i,context));
        }
        else if (key=="VDXN" || key=="VDYN" || key=="VCXN" || key=="VCYN" || key=="VANN" || key=="HYPR" || key=="ISNA") {
            for(qsizetype i=0;i<args.size();++i)if(numeric(args,i,context)!=0)fail("ненулевой параметр "+context+" не поддерживается");
        }
        else if (key=="GFAC") {
            s.apodizationFactor = numeric(args, 0, context);
            s.pupilApodization = integer(args, 1, 0, 2, context);
        }
        else if (key=="ENVD") {
            if(numeric(args,0,context)!=20 || numeric(args,1,context)!=1)fail("поддерживается среда 20 °C и 1 атм");
            for(qsizetype i=2;i<args.size();++i)if(numeric(args,i,context)!=0)fail("неподдерживаемый параметр среды");
        }
        else if (key=="WAVM") {
            int index=integer(args,0,1,1000,context);
            if(waves.contains(index))fail("повтор номера длины волны");
            waves[index]={numeric(args,1,context),numeric(args,2,context)};
        }
        else if (key=="PWAV") primary=integer(args,0,1,20,context);
        else if (key=="MNUM") {
            if(integer(args,0,1,1000,context)!=1)fail("несколько конфигураций Zemax пока не поддерживаются");
            if(args.size()>1 && integer(args,1,1,1000,context)!=1)fail("активная конфигурация Земакс пока не поддерживается");
        }
        else if(key=="BLNK") continue;
        else if(key=="TOL") {
            if(!args.isEmpty()) {
                if(args.front()!="TOFF")fail("неподдерживаемая запись "+context);
                for(qsizetype i=1;i<args.size();++i)if(numeric(args,i,context)!=0)fail("ненулевое смещение допуска пока не поддерживается");
            }
        }
        else if (key=="DMFS" || key=="TRAC" || key=="TRAR" || key=="REAY" ||
                 key=="REAX" || key=="RAID" || key=="RELI" || key=="MNCA" || key=="MXCA" ||
                 key=="MNEA" || key=="MXEA" || key=="MNCG" || key=="MXCG" ||
                 key=="MNEG" || key=="MXEG" || key=="CTGT" || key=="CTLT" ||
                 key=="OPDX" || key=="OPDC" || key=="DMVA" || key=="DMGT" || key=="DMLT") {
            for(qsizetype i=0;i<args.size();++i)numeric(args,i,context);
            warn("Функция качества Zemax не перенесена; импортируется сохранённая геометрия.");
        }
        else if(key=="CSUM") {
            integer(args,0,0,2147483647,context);
        }
        else if(key=="TOFF" || key=="PUSH") {
            for(qsizetype i=0;i<args.size();++i)if(numeric(args,i,context)!=0)fail("ненулевой параметр "+context+" не поддерживается");
        }
        else if(key=="MOFF") {
            // Empty, single-configuration settings saved by Zemax 13.
            const QStringList defaults={"0","1","\"\"","0","0","0","1","1","0","0.0","\"\""};
            if(args!=defaults)fail("нестандартные настройки конфигурации пока не поддерживаются");
        }
        else if (key=="SURF") {
            if(integer(args,0,0,501,context)!=int(rows.size()))fail("номера поверхностей должны идти по порядку от нуля");
            rows.emplace_back(); rows.back().surface.name="Surface "+std::to_string(rows.size()-1);
        }
        else if(metadata.contains(key)) continue;
        else {
            if(rows.empty())fail("неподдерживаемая запись "+context);
            auto& row=rows.back(); auto& a=row.surface;
            if(key=="TYPE") {
                row.type=args.value(0);
                if (row.type != "STANDARD" && row.type != "EVENASPH" && row.type != "COORDBRK" &&
                    row.type != "TOROIDAL" && row.type != "PARAXIAL" && row.type != "TILTSURF")
                    fail("неподдерживаемый тип " + row.type + " на поверхности " + QString::number(rows.size()-1));
            }
            else if(key=="COMM") a.name=line.mid(4).trimmed().toStdString();
            else if(key=="CURV") {const double c=numeric(args,0,context);a.radius=c==0?0:1/c;row.curvature=true;}
            else if(key=="DISZ") {
                row.infinite=args.value(0).compare("INFINITY",Qt::CaseInsensitive)==0;
                a.thickness=row.infinite?0:numeric(args,0,context);row.thickness=true;
            }
            else if(key=="DIAM") {a.semiDiameter=numeric(args,0,context);row.diameter=true;}
            else if(key=="CONI") a.conic=numeric(args,0,context);
            else if (key=="CHZH" || key=="MAZH" || key=="PZUP" || key=="PZTH" || key=="CVSL" || key=="PPAR" || key=="VPAR" || key=="VCON") {
                if (args.isEmpty() && key != "VCON") fail("пустая запись связи " + context);
                for (qsizetype i = 0; i < args.size(); ++i) numeric(args, i, context);
                warn(key + ": перенесено сохранённое значение связи; при правках связь не пересчитывается.");
            }
            else if(key=="PARM") {
                int index=integer(args,0,0,1000,context);
                if(row.parameters.contains(index))fail("повтор параметра");
                row.parameters[index]=numeric(args,1,context);
            }
            else if(key=="GLAS") {
                const int type = integer(args, 1, 0, 2, context);
                a.material = args.value(0).toStdString();
                if (a.material == "MIRROR") {
                    a.kind = SurfaceKind::Mirror;
                    a.material = "AIR";
                } else if (type == 1) {
                    Material model;
                    model.name = "ZMX model " + std::to_string(rows.size()-1);
                    model.nd = numeric(args, 3, context);
                    model.vd = numeric(args, 4, context);
                    model.minWavelength = .365;
                    model.maxWavelength = .85;
                    p.catalog.add(model);
                    a.material = model.name;
                    warn("Модельное стекло: дисперсия приближена по nd/Vd; частичная дисперсия Zemax не перенесена.");
                } else {
                    if (a.material == "S-LAH66") {
                        try { p.catalog.get(a.material); }
                        catch (const std::invalid_argument&) {
                            // OHARA S-LAH66 manufacturer datasheet, Sellmeier coefficients.
                            p.catalog.add({a.material, {1.39280586, .679577094, 1.38702069},
                                {.00608475118, .0233925351, 95.8354094}, 1.77250, 49.60, .365, 2.3254});
                        }
                    }
                    try { p.catalog.get(a.material); }
                    catch (const std::invalid_argument&) {
                        fail("неизвестное стекло " + QString::fromStdString(a.material) +
                             ". Загрузите каталог стекла в редакторе материалов.");
                    }
                    if (type == 2) warn("Стекло с допуском заменено номиналом указанного каталога.");
                }
            }
            else if(key=="STOP") {if(stop!=-1)fail("несколько поверхностей STOP");stop=int(rows.size()-1);}
            else if (key=="COAT") {
                if (!args.isEmpty() && args.front() != "NONE")
                    warn("Покрытия Zemax не перенесены. Геометрия сохранена, пропускание и отражение могут отличаться.");
            }
            else if (key=="CLAP" || key=="FLAP") {
                const double inner = numeric(args, 0, context);
                const double outer = numeric(args, 1, context);
                if (inner < 0 || outer <= inner) fail("неверная круглая апертура " + context);
                for (qsizetype i=2;i<args.size();++i)
                    if(numeric(args,i,context)!=0) fail("смещённая апертура пока не поддерживается");
                a.clearRadius = outer;
                a.aperture.obscuration = inner;
                row.floatingAperture = key == "FLAP";
            }
            else if (key=="OBSC") {
                a.obscurationInner = numeric(args, 0, context);
                a.obscurationOuter = numeric(args, 1, context);
                if (a.obscurationInner < 0 || a.obscurationOuter <= a.obscurationInner)
                    fail("неверное экранирование " + context);
                for (qsizetype j=2;j<args.size();++j)
                    if(numeric(args,j,context)!=0) fail("смещённое экранирование пока не поддерживается");
            }
            else if (key=="SQAP" || key=="ELAP") {
                if (args.size() > 2)
                    row.aperturePickup = integer(args, 2, 0, int(rows.size()-1), context);
                for (qsizetype i=3;i<args.size();++i)
                    if(numeric(args,i,context)!=0) fail("смещённая апертура пока не поддерживается");
                a.aperture.shape = key == "SQAP" ? ApertureShape::Rectangle : ApertureShape::Ellipse;
                a.aperture.halfX = numeric(args, 0, context);
                a.aperture.halfY = numeric(args, 1, context);
                if (a.aperture.halfX <= 0 || a.aperture.halfY <= 0)
                    fail("полуразмеры явной апертуры должны быть положительными");
            }
            else if (key=="XDAT" && row.type=="TOROIDAL") {
                const int dataNumber = integer(args, 0, 1, 2, context);
                const auto value = numeric(args, 1, context);
                if (value != (dataNumber == 1 ? 0 : 100)) fail("асферические дополнительные данные тороида пока не поддерживаются");
            }
            else if(key=="MIRR") {
                // MIRR controls the layout drawing, not the optical medium.
                for(qsizetype i=0;i<args.size();++i)numeric(args,i,context);
            }
            else fail("неподдерживаемая запись "+context+" (поверхность "+QString::number(rows.size()-1)+")");
        }
    }
    if(!mode || !units || !aperture || !fieldType)fail("отсутствует обязательная запись MODE, UNIT, FTYP или апертуры");
    if(rows.size()<3)fail("нужны объект, физическая поверхность и изображение");
    if(stop<1 || stop>=int(rows.size())-1)fail("STOP должен указывать на поверхность между объектом и изображением");
    s.stop=size_t(stop-1);
    if (s.rayAiming == RayAiming::Legacy) s.rayAiming = RayAiming::Off;
    s.signedMirrorSpacing = std::any_of(rows.begin(), rows.end(), [](const Row& row) {
        return row.surface.kind == SurfaceKind::Mirror || row.type == "COORDBRK";
    });
    for (auto& row : rows) {
        auto& a = row.surface;
        a.clipSemiDiameter = false;
        a.radius *= unitsToMm;
        a.thickness *= unitsToMm;
        a.semiDiameter *= unitsToMm;
        a.clearRadius *= unitsToMm;
        a.aperture.obscuration *= unitsToMm;
        a.obscurationInner *= unitsToMm;
        a.obscurationOuter *= unitsToMm;
        a.aperture.halfX *= unitsToMm;
        a.aperture.halfY *= unitsToMm;
    }
    s.pupilDiameter *= unitsToMm;
    s.pupilGrid = 33;
    const double fieldScale = s.fieldType == FieldType::Angle ? 1 : unitsToMm;

    for(const auto& key:{QString("XFLN"),QString("YFLN"),QString("FWGN")})
        if(!fieldData.contains(key) || fieldData[key].size()<size_t(fieldCount))fail("отсутствует или обрезана запись "+key);
    for(int i=0;i<fieldCount;++i)s.fields.push_back({fieldScale * fieldData["XFLN"][i],fieldScale * fieldData["YFLN"][i],fieldData["FWGN"][i]});
    for(int i=1;i<=waveCount;++i) {
        if(!waves.contains(i))fail("отсутствует активная длина волны WAVM "+QString::number(i));
        s.wavelengths.push_back(waves[i]);
    }
    if(primary>waveCount)fail("PWAV указывает за пределы активных длин волн");
    s.primary=size_t(primary-1);
    // A zero-distance object can coincide with a dummy air plane. Move the
    // native first vertex downstream without inventing an infinite conjugate.
    size_t firstPhysical=1;
    double objectDistance=rows.front().surface.thickness;
    if(!rows.front().infinite && objectDistance==0 && s.fieldType==FieldType::ObjectHeight) {
        const auto& dummy=rows[1];const auto& a=dummy.surface;
        if(stop==1 || dummy.type!="STANDARD" || a.radius!=0 || a.conic!=0 || a.material!="AIR" ||
           !dummy.parameters.empty() || dummy.infinite || a.thickness<=0 || !dummy.diameter)
            fail("объект на нулевом расстоянии требует вспомогательной плоскости в воздухе и положительного зазора");
        for(const auto& f:s.fields)if(std::hypot(f.x,f.y)>a.semiDiameter)fail("поле объекта выходит за пределы вспомогательной апертуры");
        firstPhysical=2;objectDistance=a.thickness;--s.stop;
        warn("Вспомогательная плоскость на объекте исключена; начало координат перенесено к следующей поверхности, расстояние объекта сохранено.");
    }
    bool reflected = false;
    for(size_t i=0;i<rows.size();++i) {
        auto& row=rows[i];auto& a=row.surface;
        if (a.kind == SurfaceKind::Mirror) reflected = !reflected;
        const auto parm = [&](int key) { return row.parameters.value(key); };
        if (row.type == "COORDBRK") {
            if (a.radius != 0 || a.conic != 0 || a.material != "AIR")
                fail("некорректный разрыв координат");
            a.kind = SurfaceKind::Stop;
            a.coordinateOnly = int(i) != stop;
            a.semiDiameter = std::max(1., a.semiDiameter);
            a.coordinates.mode = CoordinateMode::Relative;
            a.coordinates.shift = {parm(1)*unitsToMm, parm(2)*unitsToMm, 0};
            a.coordinates.tilt = {parm(3), parm(4), parm(5)};
            if (parm(6) != 0 && parm(6) != 1) fail("неизвестный порядок COORDBRK");
            a.coordinates.order = parm(6) == 0 ? CoordinateOrder::TranslateThenTilt : CoordinateOrder::TiltThenTranslate;
        } else if (row.type == "TOROIDAL") {
            a.profile = parm(1) == 0 ? SurfaceProfile::CylinderY : SurfaceProfile::Toroidal;
            a.rotationRadius = parm(1)*unitsToMm;
        } else if (row.type == "PARAXIAL") {
            if (a.radius != 0 || a.material != "AIR") fail("параксиальная линза с заданной кривизной или средой");
            a.kind = SurfaceKind::Stop;
            a.idealFocalLength = parm(1)*unitsToMm;
            warn("Идеальная параксиальная линза: расчёт фазы Zemax не перенесён.");
        } else if (row.type == "TILTSURF") {
            if (a.radius != 0 || a.conic != 0) fail("наклонная плоскость должна быть плоской");
            a.tilt = {std::atan2(parm(2), std::hypot(1., parm(1)))/deg, -std::atan(parm(1))/deg, 0};
        }
        if (row.aperturePickup != 0) {
            if (size_t(row.aperturePickup) >= i) fail("ссылка апертуры должна вести к предыдущей поверхности");
            const auto& linked = rows[size_t(row.aperturePickup)].surface.aperture;
            if (linked.shape != a.aperture.shape || linked.halfX != a.aperture.halfX ||
                linked.halfY != a.aperture.halfY) fail("сохранённая апертура не совпадает с источником связи");
            warn("Связь апертуры перенесена как сохранённый фиксированный размер.");
        }
        if (row.floatingAperture)
            warn("Плавающие апертуры FLAP: сохранены размеры из файла.");

        if(!row.curvature || !row.thickness)fail("нет CURV/DISZ на поверхности "+QString::number(i));
        for(auto it=row.parameters.cbegin();it!=row.parameters.cend();++it) {
            if(it.value()==0)continue;
            if ((row.type == "COORDBRK" && it.key() <= 6) ||
                (row.type == "TOROIDAL" && it.key() == 1) ||
                ((row.type == "PARAXIAL" || row.type == "TILTSURF") && it.key() <= 2)) continue;
            // EVENASPH parameter 1 is r^2, 2 is r^4, ... 8 is r^16.
            if(row.type!="EVENASPH" || it.key()<2 || it.key()>8)fail("неподдерживаемый ненулевой PARM на поверхности "+QString::number(i));
            a.asphere[size_t(it.key()-2)]=it.value() / std::pow(unitsToMm, 2*it.key()-1);
        }
        if(i==0 || i+1==rows.size()) {
            if (a.clearRadius != 0 || a.aperture.shape != ApertureShape::Circle || a.obscurationOuter != 0)
                fail("явная апертура объекта или изображения пока не поддерживается");
            if(a.radius!=0 || a.conic!=0 || (row.type!="STANDARD" && row.type!="TILTSURF") || a.material!="AIR" ||
               std::any_of(a.asphere.begin(),a.asphere.end(),[](double v){return v!=0;}))fail("криволинейный объект или изображение и среда кроме воздуха пока не поддерживаются");
            if(i==0) {
                s.objectTilt = a.tilt;
                // Older files use 1e10 in place of the literal INFINITY.
                s.objectDistance=row.infinite || objectDistance>=1e10?0:objectDistance;
                if(!row.infinite && objectDistance<1e10 && objectDistance<=0)fail("расстояние объекта должно быть положительным или INFINITY");
            } else {
                if(row.infinite || a.thickness!=0) fail("DISZ изображения должен быть нулём");
                s.imageTilt = a.tilt;
            }
            continue;
        }
        if(i<firstPhysical)continue;
        if (row.infinite || !row.diameter || a.semiDiameter < 0)
            fail("конечный DISZ и неотрицательный DIAM обязательны на поверхности " + QString::number(i));
        if (a.semiDiameter == 0) {
            if (a.radius != 0 || a.material != "AIR" || a.clearRadius != 0)
                fail("нулевой DIAM у физической поверхности " + QString::number(i));
            a.semiDiameter = std::max(1., s.pupilDiameter / 2);
            warn("Нулевой DIAM плоской служебной поверхности заменён размером для отображения.");
        }
        if(a.thickness<0 && i+2==rows.size() && !reflected && !a.coordinateOnly) {
            s.defocus=a.thickness;a.thickness=0;
            warn("Виртуальное изображение: отрицательный последний промежуток сохранён в defocus; текущая трассировка CAD не рассчитывает обратную проекцию к этому изображению.");
        }
        s.surfaces.push_back(a);
        sourceSurfaceNumbers.append(int(i));
    }
    for (size_t i = 1; i < s.surfaces.size(); ++i) {
        const auto& previous = s.surfaces[i-1];
        const auto& current = s.surfaces[i];
        if (!previous.coordinateOnly && previous.thickness == 0 && !current.coordinateOnly &&
            previous.tilt.norm2() == 0 && current.tilt.norm2() == 0) {
            const double radius = std::min(previous.semiDiameter, current.semiDiameter);
            const double gap = sag(current, 0, radius) - sag(previous, 0, radius);
            if (std::isfinite(gap) && gap < -1e-9)
                warn(QString("Поверхности %1 и %2 пересекаются в пределах полудиаметра. Сохранён порядок Zemax.")
                         .arg(sourceSurfaceNumbers.at(qsizetype(i-1)).toInt())
                         .arg(sourceSurfaceNumbers.at(qsizetype(i)).toInt()));
        }
    }
    if (objectNA > 0) {
        if (s.objectDistance <= 0) fail("OBNA требует конечного расстояния до объекта");
        s.pupilDiameter = 2 * s.objectDistance * std::tan(std::asin(objectNA));
    }
    if(fNumber>0) {
        const double efl=paraxial(s,p.catalog,s.wavelengths[s.primary].um).efl;
        s.pupilDiameter=std::abs(efl)/fNumber;
    }
    if(floatByStop) {
        double A=1,B=0,C=0,D=1,n=1;
        for(size_t i=0;i<s.stop;++i) {
            const auto& a=s.surfaces[i];const double next=p.catalog.get(a.material).index(s.wavelengths[s.primary].um);
            const double power=a.radius==0?0:(next-n)/a.radius;
            C-=power*A;D-=power*B;n=next;A+=a.thickness/n*C;B+=a.thickness/n*D;
        }
        const double magnification=std::abs(A+(s.objectDistance>0?B/s.objectDistance:0));
        if(magnification<1e-12)fail("FLOA: диафрагма в особом сопряжении зрачка");
        const auto& apertureSurface = s.surfaces.at(s.stop);
        s.pupilDiameter = 2 * (apertureSurface.clearRadius > 0 ? apertureSurface.clearRadius : apertureSurface.semiDiameter) / magnification;
        warn("FLOA преобразована в фиксированный диаметр зрачка на первичной длине волны; это определение не пересчитывается автоматически после изменения схемы.");
    } else if (objectNA == 0) s.pupilDiameter*=pupilScale(s,p.catalog);
    const auto errors=s.validate(p.catalog);
    if(!errors.empty())fail(QString::fromStdString(errors.front()));
    p.mode=0;
    if(afocal)warn("Афокальное пространство Zemax: CAD показывает геометрию; анализы в мм не эквивалентны угловым анализам Zemax. Угловые OPD/PSF/MTF не поддерживаются.");
    p.workspace["zemaxImport"]=QJsonObject{{"afocalImageSpace",afocal},{"virtualImage",s.defocus<0},
        {"floatByStop",floatByStop},{"sourceSurfaceNumbers",sourceSurfaceNumbers},{"warnings",warnings}};
    p.workspace["importNotes"]="Zemax ZMX: sequential prescription imported in mm/um. "
        "Surface numbers exclude object/image; STOP is retained as the system stop. "
        "DIAM is used for geometry; explicit apertures control clipping. "
        "Scalar Optical CAD tracing does not reproduce Zemax polarization or all analysis conventions.";
    return p;
}

QString zemaxAnalysisLimitation(const Project& p) {
    const auto imported=p.workspace["zemaxImport"].toObject();
    if(imported["virtualImage"].toBool())
        return "Zemax: геометрия виртуального изображения импортирована; обратная проекция и анализы изображения пока не поддержаны.";
    if(imported["afocalImageSpace"].toBool())
        return "Zemax: афокальная геометрия импортирована; угловые анализы изображения пока не поддержаны.";
    return {};
}

#include "shape_editor.hpp"
#include "number_input.hpp"
#include <QComboBox>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>
using namespace optics;
ShapeEditor::ShapeEditor(const Project& p, size_t index, QWidget* parent)
    : QDialog(parent), project_(p), index_(index) {
    setObjectName("shapeDialog");
    setWindowTitle(QString("Профиль и апертура · S%1").arg(index + 1));
    resize(620, 500);
    const auto& s = p.system.surfaces.at(index);
    auto* outer = new QVBoxLayout(this);
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    auto* body = new QWidget;
    auto* layout = new QFormLayout(body);
    scroll->setWidget(body);
    outer->addWidget(scroll);
    auto spin = [&](const char* name, double value, double lo, double hi) {
        auto* box = new DecimalSpinBox;
        box->setObjectName(name);
        box->setDecimals(9);
        box->setRange(std::min(lo, value), std::max(hi, value));
        box->setValue(value);
        box->setProperty("initialDisplay", box->value());
        return box;
    };
    interaction_=new QComboBox;interaction_->setObjectName("surfaceInteraction");
    interaction_->addItems({"Standard — преломление","Зеркало","Диафрагма","Paraxial — идеальная линза","Coordinate break — разрыв координат"});
    interaction_->setCurrentIndex(s.coordinateOnly?4:s.idealFocalLength!=0?3:int(s.kind));
    layout->addRow("Тип поверхности",interaction_);
    enabled_=new QCheckBox("Участвует в расчёте");enabled_->setObjectName("surfaceEnabled");enabled_->setChecked(s.enabled);
    layout->addRow(enabled_);
    auto* disabledNote=new QLabel("При исключении сохраняются промежуток и преобразование координат; взаимодействие, апертура и покрытие пропускаются. STOP сначала переназначьте другой поверхности.");disabledNote->setWordWrap(true);layout->addRow(disabledNote);
    focal_=spin("idealFocalLength",s.idealFocalLength==0?100:s.idealFocalLength,-1e6,1e6);layout->addRow("Фокус paraxial, мм",focal_);
    poseOrder_=new QComboBox;poseOrder_->setObjectName("surfacePoseOrder");poseOrder_->addItems({"Перенос → Наклон","Наклон → Перенос"});poseOrder_->setCurrentIndex(int(s.poseOrder));layout->addRow("Порядок собственных ΔX/ΔY/ΔZ и Rx/Ry/Rz",poseOrder_);
    profile_ = new QComboBox;
    profile_->setObjectName("surfaceProfile");
    profile_->addItems({"Стандартная осесимметричная", "Цилиндр · кривизна по X",
                        "Цилиндр · кривизна по Y", "Тороидальная", "Polynomial — XY полином 2–3 порядка", "Biconic — биконическая"});
    profile_->setCurrentIndex(int(s.profile));
    layout->addRow("Профиль", profile_);
    radius_ = spin("profileRadius", s.radius, -1e6, 1e6);
    radiusX_=spin("biconicRadiusX",s.radiusX,-1e6,1e6);conicX_=spin("biconicConicX",s.conicX,-1e4,1e4);
    conic_=spin("profileConic",s.conic,-1e4,1e4);
    layout->addRow("Коника k (у биконики kY)",conic_);
    layout->addRow("Биконика Rx, мм (0 — ∞)",radiusX_);layout->addRow("Биконика kX",conicX_);
    rotation_ = spin("rotationRadius", s.rotationRadius, -1e6, 1e6);
    auto* xyBody = new QWidget;
    auto* xyForm = new QFormLayout(xyBody);
    const char* terms[] = {"x², мм⁻¹",  "xy, мм⁻¹",  "y², мм⁻¹", "x³, мм⁻²",
                           "x²y, мм⁻²", "xy², мм⁻²", "y³, мм⁻²"};
    bool hasXY = false;
    for (size_t i = 0; i < 7; ++i) {
        xy_[i] = new QLineEdit(QString::number(s.xySag[i], 'g', 17));
        xy_[i]->setObjectName(QString("xyCoefficient%1").arg(i));
        xyForm->addRow(QString::fromUtf8(terms[i]), xy_[i]);
        hasXY |= s.xySag[i] != 0;
    }
    layout->addRow(xyBody);
    xyBody->setVisible(s.profile == SurfaceProfile::XYPolynomial || hasXY);
    connect(profile_, &QComboBox::currentIndexChanged, this,
            [xyBody, hasXY](int i) { xyBody->setVisible(i == 4 || hasXY); });
    layout->addRow("Радиус, мм (у тора Ry)", radius_);
    layout->addRow("Радиус вращения тора Rx, мм", rotation_);
    semi_ = spin("mechanicalSemiDiameter", s.semiDiameter, .000001, 1e5);
    layout->addRow("Механический полудиаметр, мм", semi_);
    clipDiameter_ = new QCheckBox("Виньетировать по механическому полудиаметру");
    clipDiameter_->setChecked(s.clipSemiDiameter);
    layout->addRow(clipDiameter_);
    clearRadius_ = spin("clearRadius", s.clearRadius, 0, 1e5);
    layout->addRow("Радиус явной апертуры, мм (0 — без ограничения)", clearRadius_);
    auto* asphere = new QWidget;
    auto* asphereForm = new QFormLayout(asphere);
    for (size_t i = 0; i < even_.size(); ++i) {
        even_[i] = new QLineEdit(QString::number(s.asphere[i], 'g', 17));
        asphereForm->addRow(QString("A%1").arg(2*i+4), even_[i]);
    }
    auto* showAsphere = new QCheckBox("Коэффициенты чётной асферики");
    const bool hasAsphere = std::any_of(s.asphere.begin(), s.asphere.end(), [](double a) { return a != 0; });
    showAsphere->setChecked(hasAsphere);
    asphere->setVisible(hasAsphere);
    connect(showAsphere, &QCheckBox::toggled, asphere, &QWidget::setVisible);
    layout->addRow(showAsphere);
    layout->addRow(asphere);
    aperture_ = new QComboBox;
    aperture_->setObjectName("surfaceAperture");
    aperture_->addItems({"Круг", "Эллипс", "Прямоугольник"});
    aperture_->setCurrentIndex(int(s.aperture.shape));
    layout->addRow("Световая апертура", aperture_);
    x_ = spin("apertureHalfX", s.aperture.halfX, .000001, 1e5);
    y_ = spin("apertureHalfY", s.aperture.halfY, .000001, 1e5);
    obscuration_ = spin("apertureObscuration", s.aperture.obscuration, 0, 1e5);
    layout->addRow("Полуразмер X, мм", x_);
    layout->addRow("Полуразмер Y, мм", y_);
    layout->addRow("Радиус центрального экрана, мм", obscuration_);
    auto* note =
        new QLabel("Для XY полинома задайте R=0 и k=0; коэффициенты определены в локальных X/Y. 0 "
                   "радиуса означает плоское направление. Маска помещается внутри механического "
                   "круга. Для новых профилей доступны геометрические анализы и первый порядок "
                   "4×4; волновые расчёты пока не аттестованы.");
    note->setWordWrap(true);
    layout->addRow(note);
    auto* message = new QLabel;
    message->setObjectName("shapeMessage");
    message->setWordWrap(true);
    outer->addWidget(message);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Save)->setObjectName("shapeSave");
    buttons->button(QDialogButtonBox::Save)->setText("Сохранить");
    buttons->button(QDialogButtonBox::Cancel)->setText("Отмена");
    outer->addWidget(buttons);
    auto enable = [&] {
        rotation_->setEnabled(profile_->currentIndex() == 3);
        x_->setEnabled(aperture_->currentIndex() != 0);
        y_->setEnabled(aperture_->currentIndex() != 0);
    };
    auto interactionState=[this]{const int type=interaction_->currentIndex();focal_->setEnabled(type==3);profile_->setEnabled(type<3);radius_->setEnabled(type==0 || type==1);conic_->setEnabled(type==0 || type==1);};
    interactionState();connect(interaction_,&QComboBox::currentIndexChanged,this,interactionState);
    enable();
    connect(profile_, &QComboBox::currentIndexChanged, this,
            [this] { rotation_->setEnabled(profile_->currentIndex() == 3); });
    connect(aperture_, &QComboBox::currentIndexChanged, this, [this] {
        x_->setEnabled(aperture_->currentIndex() != 0);
        y_->setEnabled(aperture_->currentIndex() != 0);
    });
    for (auto* box : {radius_, rotation_, semi_, x_, y_, obscuration_})
        connect(box, &QDoubleSpinBox::valueChanged, message, [message] { message->clear(); });
    connect(profile_, &QComboBox::currentIndexChanged, message, [message] { message->clear(); });
    connect(aperture_, &QComboBox::currentIndexChanged, message, [message] { message->clear(); });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, this, [this, message] {
        try {
            auto p = project_;
            p.system.surfaces[index_] = surface();
            validateProject(p);
            accept();
        } catch (const std::exception& e) {
            message->setText(QString::fromUtf8(e.what()));
        }
    });
}
Surface ShapeEditor::surface() const {
    auto read = [](QDoubleSpinBox* box, double original) {
        return box->value() == box->property("initialDisplay").toDouble() ? original : box->value();
    };
    auto s = project_.system.surfaces.at(index_);
    s.enabled=enabled_->isChecked();s.poseOrder=CoordinateOrder(poseOrder_->currentIndex());
    const int interaction=interaction_->currentIndex();s.coordinateOnly=interaction==4;
    s.kind=interaction==1?SurfaceKind::Mirror:interaction==2 || interaction==4?SurfaceKind::Stop:SurfaceKind::Refract;
    s.idealFocalLength=interaction==3?read(focal_,s.idealFocalLength==0?100:s.idealFocalLength):0;
    if(interaction==3 && s.idealFocalLength==0)throw std::invalid_argument("Фокус paraxial не может быть нулём");
    if(s.coordinateOnly && s.coordinates.mode==CoordinateMode::None)s.coordinates.mode=CoordinateMode::Relative;
    if(interaction>=2){s.coating={};s.material="AIR";}
    s.profile = SurfaceProfile(profile_->currentIndex());
    s.radius = read(radius_, s.radius);s.conic=read(conic_,s.conic);
    s.radiusX=s.profile==SurfaceProfile::Biconic?read(radiusX_,s.radiusX):0;
    s.conicX=s.profile==SurfaceProfile::Biconic?read(conicX_,s.conicX):0;
    s.rotationRadius =
        s.profile == SurfaceProfile::Toroidal ? read(rotation_, s.rotationRadius) : 0;
    for (size_t i = 0; i < 7; ++i) {
        bool ok = false;
        s.xySag[i] = uiNumber(xy_[i]->text(), &ok);
        if (!ok)
            throw std::invalid_argument("Коэффициент XY должен быть конечным числом");
    }
    s.semiDiameter = read(semi_, s.semiDiameter);
    s.clipSemiDiameter = clipDiameter_->isChecked();
    s.clearRadius = read(clearRadius_, s.clearRadius);
    for (size_t i = 0; i < even_.size(); ++i) {
        bool ok = false;
        s.asphere[i] = uiNumber(even_[i]->text(), &ok);
        if (!ok) throw std::invalid_argument("Коэффициент асферики должен быть конечным числом");
    }
    if(interaction>=2){s.profile=SurfaceProfile::Standard;s.radius=s.conic=s.radiusX=s.conicX=s.rotationRadius=0;s.xySag={};s.asphere={};s.oddAsphere={};}
    s.aperture.shape = ApertureShape(aperture_->currentIndex());
    s.aperture.halfX = read(x_, s.aperture.halfX);
    s.aperture.halfY = read(y_, s.aperture.halfY);
    s.aperture.obscuration = read(obscuration_, s.aperture.obscuration);
    return s;
}

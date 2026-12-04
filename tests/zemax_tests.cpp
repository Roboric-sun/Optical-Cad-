#include "project.hpp"
#include "automation.hpp"
#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QStringConverter>
#include <iostream>

using namespace optics;
namespace {
int checks=0;
void check(bool ok,const char* message) {++checks;if(!ok)throw std::runtime_error(message);}
void near(double a,double b,double epsilon,const char* message) {check(std::abs(a-b)<epsilon,message);}
void rejects(const QByteArray& bytes,const char* message) {
    try {importZemax(bytes);} catch(const std::invalid_argument&){++checks;return;}
    throw std::runtime_error(message);
}
}
int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    try {
        QFile input(QString::fromUtf8(OPTICS_SOURCE_DIR)+"/examples/zemax/singlet.zmx");
        check(input.open(QIODevice::ReadOnly),"fixture opens");
        // Git checkout may use CRLF on Windows. Keep text mutations below
        // independent of checkout line endings and exercise CRLF explicitly.
        auto bytes=input.readAll();
        bytes.replace("\r\n","\n");
        const auto imported=importZemax(bytes);
        auto crlf=bytes;crlf.replace("\n","\r\n");
        check(serializeProject(importZemax(crlf))==serializeProject(imported),"CRLF and LF prescriptions import identically");
        const auto& s=imported.system;
        check(s.surfaces.size()==2 && s.stop==0,"object/image removed and STOP mapped");
        check(s.wavelengths.size()==3 && s.primary==1,"inactive padded WAVM slot excluded despite positive weight");
        check(s.fields.size()==3 && s.fields.back().y==7,"FTYP field count excludes padding");
        near(s.pupilDiameter,10,1e-14,"ENPD diameter unchanged at infinity");
        near(s.surfaces[0].radius,50,1e-14,"curvature inverted to radius");
        near(s.surfaces[1].radius,-50,1e-14,"curvature sign retained");
        near(s.imageZ(),51.7,1e-12,"image distance includes last physical thickness");
        near(s.wavelengths[1].um,.5875618,1e-15,"Zemax wavelengths remain in um");
        // Independent thick-lens formula, not another importer round trip.
        const double n=imported.catalog.get("N-BK7").index(.5875618);
        const double power=(n-1)*(1./50-1./-50+(n-1)*5/(n*50*-50));
        near(paraxial(s,imported.catalog,.5875618).efl,1/power,1e-10,"EFL agrees with thick lens equation");
        const auto ray=trace(s,imported.catalog,pupilRay(s,imported.catalog,{0,0,1},.5875618,.2,.4));
        check(ray.status==TraceStatus::Complete,"imported real ray reaches image");
        const auto restored=deserializeProject(serializeProject(imported));
        check(serializeProject(restored)==serializeProject(imported),"native save retains prescription and import notes");
        auto changed=bytes;changed.replace("STOP\n","");changed.replace("SURF 2\n","SURF 2\nSTOP\n");
        check(importZemax(changed).system.stop==1,"internal stop is not converted into a non-refracting surface");
        changed=bytes;changed.replace("TYPE STANDARD\nCURV -0.02","TYPE EVENASPH\nPARM 1 0\nPARM 2 1e-7\nPARM 8 2e-24\nCURV -0.02");
        const auto asphere=importZemax(changed);
        near(asphere.system.surfaces[1].asphere[0],1e-7,1e-20,"PARM 2 maps to A4, not A6");
        near(asphere.system.surfaces[1].asphere[6],2e-24,1e-35,"PARM 8 maps to A16");
        changed.replace("PARM 1 0","PARM 1 1e-5");rejects(changed,"nonzero A2 cannot be dropped");
        changed=bytes;changed.replace("ENPD 10","FNUM 5 0");
        near(importZemax(changed).system.pupilDiameter,std::abs(1/power)/5,1e-10,"FNUM converted to EPD with infinite-conjugate EFL");
        changed=bytes;changed.replace("DISZ INFINITY","DISZ 200");changed.replace("FTYP 0","FTYP 1");
        const auto finite=importZemax(changed);
        check(finite.system.objectDistance==200 && finite.system.fieldType==FieldType::ObjectHeight,"finite object height preserved");
        auto finiteWithGap = changed;
        for (int row : {3, 2, 1})
            finiteWithGap.replace("SURF " + QByteArray::number(row) + "\n", "SURF " + QByteArray::number(row + 1) + "\n");
        finiteWithGap.replace("SURF 2\n", "SURF 1\nTYPE STANDARD\nCURV 0\nDISZ 5\nDIAM 12.5\nSURF 2\n");
        for (bool floatingAperture : {false, true}) {
            auto prescription = finiteWithGap;
            if (floatingAperture) prescription.replace("ENPD 10", "FLOA");
            const auto plane = importZemax(prescription);
            const auto planeSpot = spot(plane.system, plane.catalog, {}, 9);
            check(!planeSpot.traceFailed(), "Reference plane traces the finite-conjugate pencil");
            for (const auto* transform : {"COORDBRK", "COORDBRK\nPARM 5 30"}) {
                auto changedFrame = prescription;
                changedFrame.replace("SURF 1\nTYPE STANDARD", QByteArray("SURF 1\nTYPE ") + transform);
                const auto local = importZemax(changedFrame);
                check(local.system.surfaces[0].coordinateOnly, "Coordinate row remains optically inactive");
                near(local.system.pupilDiameter, plane.system.pupilDiameter, 1e-12,
                     "Coaxial coordinate break preserves finite-conjugate EPD for ENPD and FLOA");
                const auto localSpot = spot(local.system, local.catalog, {}, 9);
                check(!localSpot.traceFailed() && localSpot.samples.size() == planeSpot.samples.size(),
                      "Coaxial coordinate break preserves ray throughput");
                near(localSpot.rms, planeSpot.rms, 1e-10, "Coaxial coordinate break preserves spot RMS");
            }
            for (const auto* transform : {"COORDBRK\nPARM 1 1", "COORDBRK\nPARM 4 3"}) {
                auto noncoaxial = prescription;
                noncoaxial.replace("SURF 1\nTYPE STANDARD", QByteArray("SURF 1\nTYPE ") + transform);
                rejects(noncoaxial, "Noncoaxial pre-stop transfer requires a differential pupil model");
            }
        }
        changed.replace("STOP\n","");changed.replace("SURF 2\n","SURF 2\nSTOP\n");
        const double A=1-5/n*(n-1)/50, B=5/n;
        near(importZemax(changed).system.pupilDiameter,10*std::abs(A/(A+B/200)),1e-12,"finite-conjugate entrance pupil plane converted");
        for(auto encoding:{QStringConverter::Utf16LE,QStringConverter::Utf16BE}) {
            auto text=QString::fromUtf8(bytes);text.replace("Front",QString::fromUtf8("Передняя"));
            QStringEncoder encoder(encoding);
            const QByteArray encoded=encoder(text);
            for(bool bom:{false,true}) {
                const auto data=(bom?(encoding==QStringConverter::Utf16LE?QByteArray("\xff\xfe"):QByteArray("\xfe\xff")):QByteArray{})+encoded;
                check(importZemax(data).system.surfaces[0].name=="Передняя","UTF-16 endian/BOM detection preserves Cyrillic");
            }
        }
        check(importZemax(QByteArray("\xef\xbb\xbf")+bytes).system.surfaces.size()==2,"UTF-8 BOM accepted");
        const auto result=executeRequest({{"operation","import_zemax"},{"data",QString::fromUtf8(bytes)}});
        check(result["project"].isObject(),"batch API imports text without a preexisting project");
        const std::vector<std::pair<QByteArray,QByteArray>> invalid={
            {"MODE SEQ","MODE NSC"},{"UNIT MM","UNIT UNKNOWN"},{"TYPE STANDARD","TYPE NONSEQCO"},
            {"N-BK7","MISSING_GLASS"},{"N-BK7 0","N-BK7 1"},{"SURF 2","SURF 9"},
            {"PWAV 2","PWAV 4"},{"ENPD 10","ENPD nan"},{"CURV -0.02","CURV inf"},
            {"DIAM 12.5","DIAM -1"},{"VCYN 0 0 0","VCYN 0 .1 0"},
            {"DISZ INFINITY","DISZ 0"},{"TOFF 0 0 0 0 0 0 0","TOFF 1 0 0 0 0 0 0"},
            {"ENVD 20 1","ENVD 25 1"},{"FTYP 0","FTYP 3"},
            {"FLAP 0 12.5 0","FLAP 0 -1 0"}};
        changed=bytes;changed.replace("DISZ 5\n","DISZ -2\n");
        check(importZemax(changed).system.surfaces[0].thickness==-2,"Signed imported interval retained for formal tracing");
        for(const auto& [from,to]:invalid) {changed=bytes;changed.replace(from,to);rejects(changed,"unsupported/malformed prescription accepted");}
        for(const auto& extra:{"MNUM 2 1\n","UNKNOWN 1\n","SQAP -2 2\n"})
            rejects(bytes+extra,"unsupported feature silently ignored");
        changed=bytes;changed.replace("STOP\n","");rejects(changed,"missing STOP accepted");
        rejects(bytes.left(bytes.indexOf("SURF 3")),"truncated image endpoint accepted");
        rejects({},"empty file accepted");
        changed = bytes;
        changed.replace("DIAM 12.5", "DIAM 3");
        changed.replace("FLAP 0 12.5 0\n", "");
        const auto visualDiameter = importZemax(changed);
        check(spot(visualDiameter.system, visualDiameter.catalog, {}, 9).samples.size() == 3*49,
              "DIAM alone cannot clip imported rays");
        changed.replace("SURF 2\n", "CLAP 0 3 0\nSURF 2\n");
        const auto clipped = importZemax(changed);
        check(spot(clipped.system, clipped.catalog, {}, 9).samples.size() < 3*49,
              "Explicit circular aperture clips imported rays");
        check(serializeProject(deserializeProject(serializeProject(clipped))) == serializeProject(clipped),
              "Independent aperture and pupil settings persist");
        changed = bytes;
        changed.replace("SURF 2\n", "SURF 2\nCOAT AR\n");
        check(!importZemax(changed).workspace["zemaxImport"].toObject()["warnings"].toArray().isEmpty(),
              "Coating import produces an explicit warning");
        changed=bytes;changed.replace("ENPD 10","FLOA");
        near(importZemax(changed).system.pupilDiameter,25,1e-12,"FLOA uses physical stop diameter");
        const QByteArray floatingPrescription = R"(MODE SEQ
UNIT MM
FLOA
FTYP 0 0 1 1 0 0 0
XFLN 0
YFLN 0
FWGN 1
WAVM 1 .55 1
PWAV 1
SURF 0
TYPE STANDARD
CURV 0
DISZ INFINITY
DIAM 0
SURF 1
TYPE PARAXIAL
PARM 1 100
CURV 0
DISZ 50
DIAM 30
SURF 2
STOP
TYPE STANDARD
CURV 0
DISZ 45
DIAM 5
SURF 3
TYPE STANDARD
CURV 0
DISZ 0
DIAM 0
)";
        for (bool clipStop : {false, true}) {
            auto prescription = floatingPrescription;
            if (clipStop) prescription.replace("DIAM 5\n", "DIAM 5\nCLAP 0 5\n");
            auto floating = importZemax(prescription);
            near(floating.system.pupilDiameter, 20, 1e-12, "FLOA includes paraxial power before STOP");
            for (const auto mode : {RayAiming::Legacy, RayAiming::Off, RayAiming::Paraxial, RayAiming::Real}) {
                auto& system = floating.system;
                system.rayAiming = mode;
                const auto edge = trace(system, floating.catalog, pupilRay(system, floating.catalog, {}, .55, 0, 1),
                                        false, system.stop, clipStop);
                check(edge.status == TraceStatus::Complete, "FLOA marginal ray reaches STOP in every aiming mode");
                near(edge.exitPoint.y, 5, 1e-8, "FLOA marginal ray reaches the physical stop edge");
                const auto defocused = spot(system, floating.catalog, {}, 33);
                check(!defocused.traceFailed() && defocused.samples.size() == 797,
                      "The stop passes the entire FLOA pencil in every aiming mode");
                near(defocused.rms, .351956, 1e-6, "All four aiming modes give the expected defocused RMS");
            }
        }
        changed=bytes;changed.replace("TOL\nTOFF 0 0 0 0 0 0 0","TOL TOFF 0 0 0 0 0 0 0");
        check(importZemax(changed).system.surfaces.size()==2,"Zemax 13 compound tolerance header accepted");
        changed.replace("TOL TOFF 0 0 0 0 0 0 0","TOL TOFF 0 0 1 0 0 0 0");
        rejects(changed,"nonzero compound tolerance offsets cannot be discarded");
        changed=bytes;changed.replace("DISZ 46.7","DISZ -1000");
        const auto virtualImage=importZemax(changed);
        near(virtualImage.system.defocus,-1000,1e-12,"negative image interval retained as native defocus");
        check(virtualImage.system.virtualImage && !virtualImage.system.afocalImageSpace,
              "virtual image is geometrically traceable");
        const auto reopenedVirtual = deserializeProject(serializeProject(virtualImage));
        check(reopenedVirtual.system.virtualImage, "virtual plane survives native save");
        auto legacy = QJsonDocument::fromJson(serializeProject(virtualImage)).object();
        auto legacySeq = legacy["sequential"].toObject();
        legacySeq.remove("virtualImage");
        legacy["sequential"] = legacySeq;
        legacy["version"] = 14;
        check(deserializeProject(QJsonDocument(legacy).toJson()).system.virtualImage,
              "old imported virtual projects gain explicit projection");
        changed=bytes;changed.replace("FTYP 0 0 3 3 0 0 0","FTYP 0 0 3 3 0 0 1");
        const auto afocal = importZemax(changed);
        check(afocal.system.afocalImageSpace && !afocal.system.virtualImage,
              "afocal flag selects angular image analysis");
        const auto afocalSaved = QJsonDocument::fromJson(serializeProject(afocal)).object();
        check(afocalSaved["version"] == 19 && deserializeProject(serializeProject(afocal)).system.afocalImageSpace,
              "afocal space survives native save");
        auto oldAfocal = afocalSaved;
        auto oldSequence = oldAfocal["sequential"].toObject();
        oldSequence.remove("afocalImageSpace");
        oldAfocal["sequential"] = oldSequence;
        oldAfocal["version"] = 18;
        check(deserializeProject(QJsonDocument(oldAfocal).toJson()).system.afocalImageSpace,
              "older Zemax imports inherit angular analysis from their metadata");
        auto toggled = afocal;
        toggled.system.afocalImageSpace = false;
        check(!deserializeProject(serializeProject(toggled)).system.afocalImageSpace,
              "Turning angular mode off survives save without discarding the original import flag");
        auto spherical = imported.system;
        spherical.fields = {{0,0,1}};
        spherical.surfaces.resize(1);
        spherical.surfaces[0].kind = SurfaceKind::Mirror;
        spherical.surfaces[0].radius = -200;
        spherical.surfaces[0].material = "AIR";
        spherical.surfaces[0].conic = -1;
        spherical.surfaces[0].thickness = -100;
        check(spherical.validate(imported.catalog).empty(), "Negative image gap validates after a centered mirror");
        near(paraxial(spherical, imported.catalog, .5875618).bfl, -100, 1e-12, "Mirror has signed back focal distance");
        near(spot(spherical, imported.catalog, {}, 9).rms, 0, 1e-8, "Parabolic mirror physically focuses a collimated disk");
        spherical.rayAiming = RayAiming::Legacy;
        spherical.surfaces[0].radius = 0;
        spherical.surfaces[0].tilt = {45,0,0};
        spherical.surfaces[0].thickness = 20;
        const auto foldedRay = trace(spherical, imported.catalog, {{0,0,-10},{0,0,1},.5875618});
        check(foldedRay.status == TraceStatus::Complete, "Automatic fold projects onto the new image plane");
        near(foldedRay.image.y, 20, 1e-9, "Image follows the reflected axis");

        auto intermediate = imported.system;
        intermediate.stop = 1;
        intermediate.fields = {{0,0,1}};
        intermediate.pupilGrid = 9;
        const auto section = fieldSpots(intermediate, imported.catalog, [] { return false; }, 0).front();
        const auto primary = intermediate.wavelengths[intermediate.primary].um;
        const auto marginal = trace(intermediate, imported.catalog,
            pupilRay(intermediate, imported.catalog, {}, primary, 0, 1), false, 0);
        const double imageZ = sequentialFrames(intermediate).nominal.at(1).position.z;
        const double expectedHeight = marginal.exitPoint.y + (imageZ - marginal.exitPoint.z)
            * marginal.exitDirection.y/marginal.exitDirection.z;
        const auto measured = std::find_if(section.samples.begin(), section.samples.end(), [&](const SpotSample& ray) {
            return ray.px == 0 && ray.py == 1 && ray.wavelength == primary;
        });
        check(measured != section.samples.end(), "A plane before STOP retains the full system launch aperture");
        near(measured->image.y, expectedHeight, 1e-12, "Intermediate spot is projected onto the following nominal plane");

        auto tilted = imported.system;
        tilted.objectDistance = 50;
        tilted.fieldType = FieldType::ObjectHeight;
        tilted.fields = {{0, 10, 1}};
        tilted.objectTilt = {-45, 0, 0};
        tilted.imageTilt = {30, 0, 0};
        const auto launch = pupilRay(tilted, imported.catalog, tilted.fields[0], primary, 0, 0);
        near(launch.origin.y, 10, 1e-12, "Tilted object preserves the projected field coordinate");
        near(launch.origin.z, -60, 1e-12, "Tilted object uses the signed plane sag");
        const auto tippedRay = trace(tilted, imported.catalog, launch, true, SIZE_MAX, false);
        check(tippedRay.status == TraceStatus::Complete, "Ray intersects the tilted image physically");
        const auto tiltedSpot = spot(tilted, imported.catalog, tilted.fields[0], 9);
        check(tiltedSpot.chiefImage.has_value(), "Tilted spot reports a primary chief reference");
        near(tiltedSpot.chiefImage->y, tippedRay.image.y, 1e-12, "Tilted spot uses projected image XY");
        near(tippedRay.image.z - sequentialFrames(tilted).image.position.z,
             tippedRay.image.y * std::tan(30 * deg), 1e-12, "Physical tilted-plane intersection remains unchanged");

        const auto binocular = porroBinocularProject(64,8);
        validateProject(binocular);
        for (size_t k=0; k<2; ++k) {
            const auto channel = configurationProject(binocular,k);
            const auto& model = channel.system;
            const auto chief = trace(model, channel.catalog, pupilRay(model,channel.catalog,{},.5875618,0,0));
            check(chief.status == TraceStatus::Complete && chief.surfaceIndices.size()==10,
                  "Each Porro channel traces all refractive and reflecting faces");
            near(chief.exitPoint.x, k == 0 ? -12 : 52, 1e-8, "Porro channels are 64 mm apart at their eyepieces");
            near(chief.exitDirection.z, 1, 1e-10, "Four prism reflections restore forward direction");
            const auto offAxis = trace(model, channel.catalog, pupilRay(model,channel.catalog,{0,.01,1},.5875618,0,0));
            check(offAxis.status==TraceStatus::Complete, "Off-axis binocular chief ray survives");
            near(offAxis.exitDirection.y / offAxis.exitDirection.z, 8*std::tan(.01*deg), 1e-9,
                 "Porro folds give upright angular magnification");
        }
        std::cout<<checks<<" Zemax checks passed\n";
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}

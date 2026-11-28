#include "project.hpp"
#include <QJsonArray>
using namespace optics;
Project foldedMirrorProject() {
    Project p;p.system.name="Сложенный ход — зеркало 45°";
    Surface mirror;mirror.name="Плоское зеркало";mirror.kind=SurfaceKind::Mirror;mirror.tilt.x=45;mirror.thickness=0;mirror.semiDiameter=5;
    Surface screen;screen.name="Плоскость после поворота";screen.kind=SurfaceKind::Stop;screen.thickness=20;screen.semiDiameter=5;
    screen.coordinates.mode=CoordinateMode::Relative;screen.coordinates.shift={0,20,0};screen.coordinates.tilt={-90,0,0};
    p.system.surfaces={mirror,screen};p.system.stop=0;p.system.fields={{0,0,1},{0,.5,1}};
    p.system.pupilDiameter=3;p.workspace["sequentialViews"]=QJsonArray{0,1};return p;
}
Project coordinateGroupProject() {
    Project p;p.system.name="Смещённая линза — возврат к глобальной системе";
    auto& front=p.system.surfaces[0];front.coordinates.mode=CoordinateMode::Relative;
    front.coordinates.shift={0,2,0};front.coordinates.tilt={3,0,0};
    p.system.surfaces[1].thickness=0;
    Surface exit;exit.name="Возврат к глобальной плоскости";exit.kind=SurfaceKind::Stop;
    exit.thickness=3;exit.coordinates.mode=CoordinateMode::ReturnFrame;exit.coordinates.shift={0,0,49};
    p.system.surfaces.push_back(exit);p.system.pupilDiameter=3;p.system.fields={{0,0,1},{0,.5,1}};
    p.workspace["sequentialViews"]=QJsonArray{0,1};return p;
}
Project afocalTelescopeProject() {
    Project p;p.system.name="Афокальный телескоп — увеличение −2";
    const double n=p.catalog.get("N-BK7").index(.5875618);
    Surface a,b,c,d;
    const double thickness=5,phi=(n-1)/100;
    const double power1=-2*phi+thickness*phi*phi/n;
    const double power2=2*power1;
    const double phi2=-power2/(1+std::sqrt(1+thickness/n*power2));
    a.radius=100;b.radius=-100;c.radius=(n-1)/phi2;d.radius=-c.radius;
    const double A1=1-thickness*phi/n,D2=1-thickness*phi2/n;
    a.thickness=c.thickness=thickness;b.thickness=-A1/power1-D2/power2;d.thickness=10;
    a.material=c.material="N-BK7";a.name="Объектив, передняя";b.name="Объектив, задняя";
    c.name="Окуляр, передняя";d.name="Окуляр, задняя";
    p.system.surfaces={a,b,c,d};p.system.pupilDiameter=2;p.system.fields={{0,0,1},{0,.2,1}};
    p.system.afocalImageSpace = true;
    p.system.wavelengths={{.5875618,1}};p.system.primary=0;p.workspace["sequentialViews"]=QJsonArray{0};return p;
}

Project porroBinocularProject(double interpupillaryDistance, double magnification) {
    if (interpupillaryDistance < 45 || interpupillaryDistance > 80 ||
        magnification < 2 || magnification > 12)
        throw std::invalid_argument("Порро: межзрачковое расстояние 45–80 мм, увеличение 2–12×");

    Project project;
    auto& system = project.system;
    system.name = "Бинокуляр Порро — два канала";
    system.surfaces.clear();
    system.fields = {{0,0,1}, {0,.5,1}};
    system.wavelengths = {{.5875618,1}};
    system.primary = 0;
    system.pupilDiameter = 8;
    const double objective = 100;
    const double eyepiece = objective / magnification;
    const double index = project.catalog.get("N-BK7").index(system.wavelengths.front().um);
    // The effective first-order spacing is sum(distance / refractive index).
    const double airAfterPrisms = objective + eyepiece - 26 - 88/index;

    const auto add = [&](const char* name, Vec3 position, Vec3 normal, SurfaceKind kind,
                         const char* glass = "AIR", double focalLength = 0) {
        Surface face;
        face.name = name;
        face.kind = kind;
        face.material = glass;
        face.idealFocalLength = focalLength;
        face.thickness = 0;
        face.semiDiameter = 12;
        face.coordinates.mode = CoordinateMode::ReturnFrame;
        face.coordinates.shift = position;
        face.coordinates.tilt = {-std::asin(normal.y)/deg, std::atan2(normal.x,normal.z)/deg, 0};
        system.surfaces.push_back(face);
    };
    const Vec3 z{0,0,1}, y{0,1,0}, x{1,0,0};
    add("Объектив (идеальная линза)", {0,0,0}, z, SurfaceKind::Stop, "AIR", objective);
    add("Порро 1 — вход", {0,0,20}, z, SurfaceKind::Refract, "N-BK7");
    add("Порро 1 — отражение 1", {0,0,32}, (z-y).unit(), SurfaceKind::Mirror);
    add("Порро 1 — отражение 2", {0,20,32}, (y+z).unit(), SurfaceKind::Mirror);
    add("Порро 1 — выход", {0,20,20}, z, SurfaceKind::Refract);
    add("Порро 2 — вход", {0,20,14}, z, SurfaceKind::Refract, "N-BK7");
    add("Порро 2 — отражение 1", {0,20,2}, (-z-x).unit(), SurfaceKind::Mirror);
    add("Порро 2 — отражение 2", {20,20,2}, (x-z).unit(), SurfaceKind::Mirror);
    add("Порро 2 — выход", {20,20,14}, z, SurfaceKind::Refract);
    add("Окуляр (идеальная линза)", {20,20,14+airAfterPrisms}, z, SurfaceKind::Stop, "AIR", eyepiece);
    system.surfaces.back().thickness = 15;

    const auto frames = sequentialFrames(system);
    for (const double sign : {-1., 1.}) {
        Configuration channel;
        channel.name = sign < 0 ? "Левый канал" : "Правый канал";
        for (size_t i = 0; i < frames.surfaces.size(); ++i) {
            const auto offset = frames.surfaces[i].inverseRotate({sign*interpupillaryDistance/2,0,0});
            channel.values.push_back({{DesignParameter::DecenterX, i}, offset.x});
            channel.values.push_back({{DesignParameter::DecenterY, i}, offset.y});
            channel.values.push_back({{DesignParameter::DecenterZ, i}, offset.z});
        }
        project.configurations.push_back(std::move(channel));
    }
    project.workspace["sequentialViews"] = QJsonArray{0};
    return project;
}

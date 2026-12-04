#include "optics/model.hpp"
#include "prepared_trace.hpp"
#include <limits>
#include <algorithm>

namespace optics {
double SequentialSystem::imageZ(const Catalog& c) const {
    return solves.empty() ? imageZ() : resolvedSystem(*this, c).imageZ();
}
std::vector<double> SequentialSystem::vertices(const Catalog& c) const {
    return solves.empty() ? vertices() : resolvedSystem(*this, c).vertices();
}
double SequentialSystem::imageZ() const {
    if(hasCoordinates(*this))throw std::invalid_argument("У локального изображения нет единой глобальной Z; используйте sequentialFrames().image");
    if (!solves.empty()) return resolvedSystem(*this).imageZ();
    return sequentialFrames(*this).image.position.z;
}
std::vector<double> SequentialSystem::vertices() const {
    if (!solves.empty()) return resolvedSystem(*this).vertices();
    std::vector<double> out;
    for (const auto& frame : sequentialFrames(*this).nominal)
        out.push_back(frame.position.z);
    return out;
}
SequentialSystem SequentialSystem::demo() {
    SequentialSystem s;
    Surface front;
    front.name = "Линза · передняя";
    front.radius = 50;
    front.thickness = 5;
    front.material = "N-BK7";
    Surface back;
    back.name = "Линза · задняя";
    back.radius = -50;
    back.thickness = 46.7;
    s.surfaces = {front, back};
    return s;
}
std::vector<std::string> SequentialSystem::validate(const Catalog& catalog) const {
    if (!solves.empty()) {
        try { return resolvedSystem(*this, catalog).validate(catalog); }
        catch (const std::exception& e) { return {e.what()}; }
    }
    std::vector<std::string> out;
    if (inputStokes && !validStokes(*inputStokes)) out.push_back("Некорректный входной вектор Стокса");
    if (afocalImageSpace && (virtualImage || fieldType == FieldType::ParaxialImageHeight ||
                             fieldType == FieldType::RealImageHeight))
        out.push_back("Афокальный режим требует поля в углах или высотах объекта");
    if (surfaces.empty() || surfaces.size() > 500)
        out.push_back("Нужно от 1 до 500 поверхностей");
    if (stop >= surfaces.size() || (stop < surfaces.size() && !surfaces[stop].enabled))
        out.push_back("Диафрагма не существует");
    if (!std::isfinite(objectSemiDiameter) || objectSemiDiameter < 0 || !std::isfinite(imageSemiDiameter) || imageSemiDiameter < 0)
        out.push_back("Некорректный световой полудиаметр объекта / изображения");
    if (!std::isfinite(pupilDiameter) || pupilDiameter <= 0 || pupilDiameter > 1e5)
        out.push_back("Некорректный диаметр зрачка");
    if (!std::isfinite(objectDistance) || objectDistance < 0 || !std::isfinite(defocus) ||
        !finite(objectTilt) || !finite(imageTilt) || pupilApodization < 0 || pupilApodization > 2 ||
        !std::isfinite(apodizationFactor) || apodizationFactor < 0)
        out.push_back("Некорректное положение объекта / дефокус");
    if (fields.empty() || fields.size() > 50 || wavelengths.empty() || wavelengths.size() > 20 ||
        primary >= wavelengths.size())
        out.push_back("Некорректные поля или длины волн");
    if (pupilGrid < 3 || pupilGrid > 65)
        out.push_back("Сетка зрачка должна быть 3…65");
    if((hasCoordinates(*this) || hasAnamorphicSurfaces(*this)) && fieldType!=FieldType::Angle && fieldType!=FieldType::ObjectHeight)out.push_back("Локальные системы поддерживают углы и высоты объекта; высоты изображения ещё не поддержаны");
    for (auto f : fields) {
        if (!validField(*this, f)) out.push_back("Некорректное поле зрения / тип поля / расстояние объекта");
        else if (fieldType != FieldType::Angle) {
            try { angularField(*this, catalog, f); }
            catch (const std::exception& e) { out.push_back(e.what()); }
        }
    }
    for (auto w : wavelengths)
        if (!std::isfinite(w.um) || w.um < 0.2 || w.um > 5 || !std::isfinite(w.weight) ||
            w.weight <= 0)
            out.push_back("Некорректная длина волны");
    double fieldWeight = 0, waveWeight = 0;
    std::vector<double> spectral;
    for (const auto& f : fields) fieldWeight += f.weight;
    for (const auto& w : wavelengths) { waveWeight += w.weight; spectral.push_back(w.um); }
    if (!std::isfinite(fieldWeight) || !std::isfinite(waveWeight))
        out.push_back("Сумма весов полей или волн переполняется");
    for (size_t i = 0; i < surfaces.size(); ++i) {
        auto& s = surfaces[i];
        if (!s.coating.empty()) {
            try {
                if (s.coordinateOnly || s.idealFocalLength != 0 ||
                    (s.kind == SurfaceKind::Stop && !s.coating.layers.empty()) ||
                    (s.kind == SurfaceKind::Mirror && s.coating.polarizer))
                    throw std::invalid_argument("Покрытие или поляризатор несовместимы с типом поверхности");
                validateCoating(s.coating, catalog, spectral);
            } catch (const std::exception& e) { out.push_back(s.name + ": " + e.what()); }
        }
        if (!s.enabled) {
            if (!std::isfinite(s.thickness)) out.push_back("Некорректная толщина исключённой поверхности " + std::to_string(i+1));
            continue;
        }
        if (int(s.kind) < 0 || int(s.kind) > int(SurfaceKind::Stop)) out.push_back("Неизвестный тип поверхности");
        if (!std::isfinite(s.radius) || !std::isfinite(s.thickness) ||
            !std::isfinite(s.semiDiameter) || s.semiDiameter <= 0 || !std::isfinite(s.conic) ||
            !finite(s.tilt) || !finite(s.decenter) || !std::isfinite(s.transmission) ||
            s.transmission < 0 || s.transmission > 1 || !std::isfinite(s.reflectivity) || !std::isfinite(s.clearRadius) || s.clearRadius < 0 ||
            !std::isfinite(s.idealFocalLength) || !std::isfinite(s.obscurationInner) ||
            !std::isfinite(s.obscurationOuter) || s.obscurationInner < 0 || s.obscurationOuter < s.obscurationInner || (s.coordinateOnly && (i == stop || s.kind != SurfaceKind::Stop)) ||
            s.reflectivity < 0 || s.reflectivity > 1)
            out.push_back("Некорректная геометрия поверхности " + std::to_string(i + 1));
        if(int(s.profile)<0 || int(s.profile)>5 || !std::isfinite(s.rotationRadius) || !std::isfinite(s.radiusX) || !std::isfinite(s.conicX) || int(s.poseOrder)<0 || int(s.poseOrder)>1 ||
           (s.profile!=SurfaceProfile::Biconic && (s.radiusX!=0 || s.conicX!=0)) ||
           (s.profile!=SurfaceProfile::Toroidal && s.rotationRadius!=0))out.push_back("Некорректный профиль поверхности");
        bool xy=false;for(double a:s.xySag){xy|=a!=0;if(!std::isfinite(a))out.push_back("Некорректный коэффициент XY");}
        if((s.profile!=SurfaceProfile::XYPolynomial&&xy)||(s.profile==SurfaceProfile::XYPolynomial&&(s.radius!=0||s.conic!=0)))out.push_back("XY полином требует плоскую базу R=0, k=0; коэффициенты разрешены только у XY");
        if(s.profile!=SurfaceProfile::Standard) {
            bool poly=false;for(double a:s.asphere)poly|=a!=0;for(double a:s.oddAsphere)poly|=a!=0;
            if(poly || (s.profile==SurfaceProfile::Toroidal && s.conic!=0))out.push_back("Новый профиль не поддерживает эти асферические коэффициенты/конику");
            for(int k=0;k<64;++k){const double angle=2*pi*k/64;try{if(!std::isfinite(sag(s,s.semiDiameter*cos(angle),s.semiDiameter*sin(angle))))throw std::invalid_argument("domain");surfaceNormal(s,s.semiDiameter*cos(angle),s.semiDiameter*sin(angle));}catch(...){out.push_back("Механический полудиаметр выходит из действительной области профиля");break;}}
        }
        const auto& mask=s.aperture;
        if(int(mask.shape)<0 || int(mask.shape)>2 || !std::isfinite(mask.halfX) || !std::isfinite(mask.halfY) ||
           mask.halfX<=0 || mask.halfY<=0 || !std::isfinite(mask.obscuration) || mask.obscuration<0 || (s.clipSemiDiameter && mask.obscuration>=s.semiDiameter) || (s.clearRadius>0 && mask.obscuration>=s.clearRadius))
            out.push_back("Некорректная апертура или экранирование");
        if(s.profile==SurfaceProfile::Standard && s.radius!=0 && 1+s.conic>0 &&
           (mask.shape!=ApertureShape::Circle || mask.obscuration>0)) {
            const double domain=std::abs(s.radius)/std::sqrt(1+s.conic);
            const double extent=mask.shape==ApertureShape::Rectangle?std::hypot(mask.halfX,mask.halfY):std::max(mask.halfX,mask.halfY);
            if(mask.obscuration>=std::min(domain,s.semiDiameter) || (mask.shape!=ApertureShape::Circle && extent>=domain))out.push_back("Маска выходит за реальную область поверхности или закрывает весь просвет");
        }
        if(mask.shape!=ApertureShape::Circle) {
            const double extent=mask.shape==ApertureShape::Rectangle?std::hypot(mask.halfX,mask.halfY):std::max(mask.halfX,mask.halfY);
            if((s.clipSemiDiameter && extent>s.semiDiameter+1e-12) || mask.obscuration>=std::min(mask.halfX,mask.halfY))out.push_back("Маска должна помещаться в механический круг и иметь открытый просвет");
        }
        for (double a : s.asphere)
            if (!std::isfinite(a))
                out.push_back("Некорректная асферика");
        for (double a : s.oddAsphere)
            if (!std::isfinite(a)) out.push_back("Некорректная нечётная асферика");
        try {
            const auto& material = catalog.get(s.material);
            for (auto w : wavelengths) {
                material.index(w.um);
                if (s.kind == SurfaceKind::Refract && s.idealFocalLength == 0)
                    material.absorptionPerMm(w.um);
            }
        } catch (const std::exception& e) {
            out.push_back(e.what());
        }
    }
    try {sequentialFrames(*this);}catch(const std::exception& e){out.push_back(e.what());}
    const auto clear = clearSemiDiameters(*this);
    for (size_t i = 0; i < surfaces.size(); ++i)
        if (surfaces[i].enabled && surfaces[i].clipSemiDiameter && (!(clear[i] > 1e-9) || !std::isfinite(clear[i]) ||
            !std::isfinite(sag(surfaces[i], clear[i], 0))))
            out.push_back("Нулевой просвет на поверхности " + std::to_string(i + 1) +
                          ": проверьте пересечение соседних поверхностей и область профиля");
    return out;
}
double sag(const Surface& s, double x, double y) {
    if(s.profile!=SurfaceProfile::Standard)return shapedSag(s,x,y);
    double q = x * x + y * y, z = 0;
    if (s.radius != 0) {
        double rad = 1 - (1 + s.conic) * q / (s.radius * s.radius);
        if (rad < 0)
            return std::numeric_limits<double>::quiet_NaN();
        z = q / (s.radius * (1 + sqrt(rad)));
    }
    double qp = q * q;
    for (double a : s.asphere) {
        z += a * qp;
        qp *= q;
    }
    qp = q * sqrt(q);
    for (double a : s.oddAsphere) { z += a * qp; qp *= q; }
    return z;
}
static Vec3 sagNormal(const Surface& s, Vec3 p) {
    if(s.profile!=SurfaceProfile::Standard)return shapedNormal(s,p.x,p.y);
    double q = p.x * p.x + p.y * p.y, derivative = 0;
    if (s.radius != 0) {
        double rad = 1 - (1 + s.conic) * q / (s.radius * s.radius);
        if (rad <= 0)
            return {0, 0, 1};
        derivative = 1 / (s.radius * sqrt(rad));
    }
    double qp = q;
    for (size_t i = 0; i < s.asphere.size(); ++i) {
        derivative += 2 * (i + 2) * s.asphere[i] * qp;
        qp *= q;
    }
    qp = sqrt(q);
    for (size_t i = 0; i < s.oddAsphere.size(); ++i) {
        derivative += (2 * i + 3) * s.oddAsphere[i] * qp;
        qp *= q;
    }
    return Vec3{-derivative * p.x, -derivative * p.y, 1}.unit();
}
Vec3 surfaceNormal(const Surface& s,double x,double y){return sagNormal(s,{x,y,0});}
std::optional<SurfaceHit> intersectFramedSurface(const Surface& s, const RigidFrame& pose, const Ray& ray,
                                           bool aperture) {
    if(s.profile==SurfaceProfile::Toroidal)return intersectToroidal(s,pose,ray,aperture);
    if(s.profile==SurfaceProfile::XYPolynomial)return intersectXYPolynomial(s,pose,ray,aperture);
    Vec3 o = pose.local(ray.origin), d = pose.inverseRotate(ray.direction);
    std::vector<double> roots;
    bool poly = s.profile == SurfaceProfile::Biconic;
    for (double a : s.asphere)
        poly |= a != 0;
    for (double a : s.oddAsphere) poly |= a != 0;
    if (!poly) {
        if (s.radius == 0) {
            if (std::abs(d.z) < 1e-13)
                return {};
            roots.push_back(-o.z / d.z);
        } else {
            const double mx=s.profile==SurfaceProfile::CylinderY?0:1,my=s.profile==SurfaceProfile::CylinderX?0:1;
            double k = 1 + s.conic, A = mx*d.x * d.x + my*d.y * d.y + k * d.z * d.z,
                   B = 2 * (mx*o.x * d.x + my*o.y * d.y - s.radius * d.z + k * o.z * d.z),
                   C = mx*o.x * o.x + my*o.y * o.y - 2 * s.radius * o.z + k * o.z * o.z;
            if (std::abs(A) < 1e-14) {
                if (std::abs(B) > 1e-14)
                    roots.push_back(-C / B);
            } else {
                double disc = B * B - 4 * A * C;
                if (disc < 0)
                    return {};
                double q = -0.5 * (B + std::copysign(sqrt(disc), B));
                if (std::abs(q) > 1e-15) {
                    roots.push_back(q / A);
                    roots.push_back(C / q);
                } else
                    roots.push_back(-B / (2 * A));
            }
        }
    } else {
        if (std::abs(d.z) < 1e-13)
            return {};
        double t = -o.z / d.z;
        for (int i = 0; i < 40; ++i) {
            Vec3 p = o + d * t;
            double z = sag(s, p.x, p.y);
            if (!std::isfinite(z))
                return {};
            double f = p.z - z;
            if (std::abs(f) < 1e-9) {
                roots.push_back(t);
                break;
            }
            Vec3 n = sagNormal(s, p);
            double der = d.dot(n) / n.z;
            if (std::abs(der) < 1e-13)
                return {};
            t -= f / der;
        }
    }
    std::sort(roots.begin(), roots.end());
    for (double t : roots) {
        if (t < -1e-7 || !std::isfinite(t))
            continue;
        Vec3 p = o + d * t;
        double zs = sag(s, p.x, p.y);
        if (!std::isfinite(zs) || std::abs(zs - p.z) > 1e-6)
            continue;
        if (aperture && !insideSurfaceAperture(s,p.x,p.y))
            continue;
        return SurfaceHit{pose.world(p), pose.rotate(sagNormal(s, p)), std::max(0.0, t)};
    }
    return {};
}
std::optional<SurfaceHit> intersectSurface(const Surface& s,const Pose& pose,const Ray& ray,bool aperture) {
    return intersectFramedSurface(s,RigidFrame::fromPose(pose),ray,aperture);
}
RayTrace trace(const SequentialSystem& sys, const Catalog& cat, Ray ray, bool toImage,
               size_t through, bool aperture) {
    try {
        if (!sys.solves.empty()) return trace(resolvedSystem(sys,cat),cat,ray,toImage,through,aperture);
        return PreparedTrace(sys,cat,aperture).trace(ray,toImage,through,aperture);
    } catch (const std::exception&) {
        RayTrace failed;
        failed.points.push_back(ray.origin);
        return failed;
    }
}

RayTrace PreparedTrace::trace(Ray ray, bool toImage, size_t through, bool aperture) const {
    const auto& sys = system;
    const auto& cat = catalog;
    RayTrace out;
    out.points.push_back(ray.origin);
    out.power = ray.power;
    double n = 1, absorption = 0;
    const auto attenuate = [&](double distance) {
        if (absorption <= 0 || distance <= 0) return;
        const double before = out.power;
        out.power *= std::exp(-absorption * distance);
        out.bulkAbsorbedPower += before - out.power;
    };
    try {
        if (!finite(ray.origin) || !finite(ray.direction) || !std::isfinite(ray.power) || ray.power < 0 ||
            !std::isfinite(ray.wavelength) || ray.wavelength < .2 || ray.wavelength > 5 || sys.surfaces.empty())
            throw std::invalid_argument("Invalid ray");
        ray.direction = ray.direction.unit();
        if (aperture && sys.objectDistance > 0 && sys.objectSemiDiameter > 0) {
            const auto pose = RigidFrame::fromPose({{0,0,-sys.objectDistance},sys.objectTilt});
            const auto o = pose.local(ray.origin), d = pose.inverseRotate(ray.direction);
            if (std::abs(d.z)<1e-12 || std::hypot(o.x-d.x*o.z/d.z,o.y-d.y*o.z/d.z)>sys.objectSemiDiameter) {
                out.status=TraceStatus::Vignetted; return out;
            }
        }
        if (!ray.polarization && trackPolarization)
            ray.polarization = Polarization{transverseAxis(ray.direction, {1, 0, 0}), sys.inputStokes.value_or(Vec3{})};
        if (ray.polarization && (!validStokes(ray.polarization->stokes) || !finite(ray.polarization->axis)))
            throw std::invalid_argument("Некорректное состояние поляризации луча");
        for (size_t i = 0; i < sys.surfaces.size() && i <= through; ++i) {
            auto& s = sys.surfaces[i];
            if (s.coordinateOnly || !s.enabled) continue;
            const auto& p=frames.surfaces.at(i);
            auto hit = intersectFramedSurface(s, p, ray, false);
            double segmentSign = 1;
            if (!hit && i > 0 &&
                (sys.formalGeometry || sys.signedMirrorSpacing || sys.surfaces[i-1].thickness <= 0)) {
                // A signed sequential prescription may put the next interface
                // behind the last one. Keep the ray direction and use signed OPL.
                auto reverse = ray;
                reverse.direction = -ray.direction;
                hit = intersectFramedSurface(s, p, reverse, false);
                segmentSign = -1;
            }
            if (!hit) {
                out.failedSurface = i;
                out.status =
                    intersectFramedSurface(s, p, ray, false) ? TraceStatus::Vignetted : TraceStatus::Miss;
                return out;
            }
            out.opl += segmentSign * n * hit->distance;
            attenuate(hit->distance);
            out.points.push_back(hit->point);
            out.surfaceIndices.push_back(i);
            out.exitPoint=hit->point;out.exitDirection=ray.direction;out.index=n;out.exitPolarization=ray.polarization;
            if (aperture) {
                const auto point = p.local(hit->point);
                if (!insideSurfaceAperture(s,point.x,point.y) ||
                    (s.clipSemiDiameter && std::hypot(point.x, point.y) > clear[i] + 1e-9)) {
                    out.status = TraceStatus::Vignetted; out.failedSurface = i; return out;
                }
            }
            if (s.coating.polarizer) {
                const auto result = applyPolarizer(*s.coating.polarizer, ray.polarization,
                                                   ray.direction, p.basis[0], p.basis[1]);
                out.power *= result.fraction;
                ray.polarization = result.state;
            }
            const bool polarized = ray.polarization || !s.coating.layers.empty();
            auto apply = [&](JonesDiagonal amplitudes) {
                const Vec3 axis = incidenceAxis(ray.direction, hit->normal,
                    ray.polarization ? ray.polarization->axis : p.basis[0]);
                const auto result = applyJones(ray.polarization, ray.direction, axis, amplitudes);
                out.power *= result.fraction;
                ray.polarization = result.state;
            };
            auto film = [&](double nn) {
                return coatingResponse(s.coating, cat, n, nn,
                    std::abs(ray.direction.dot(hit->normal)), ray.wavelength);
            };
            Vec3 next;
            if (s.idealFocalLength != 0) {
                const auto d = p.inverseRotate(ray.direction);
                const auto h = p.local(hit->point);
                next = p.rotate({d.x - std::abs(d.z) * h.x / s.idealFocalLength,
                                 d.y - std::abs(d.z) * h.y / s.idealFocalLength, d.z}).unit();
                if (ray.polarization) ray.polarization->axis = transverseAxis(next, ray.polarization->axis);
            } else if (s.kind == SurfaceKind::Mirror) {
                next = reflect(ray.direction, hit->normal);
                if (polarized) apply(s.coating.layers.empty() ? JonesDiagonal{-1, 1}
                            : film(cat.get(s.material).index(ray.wavelength)).reflected);
                out.power *= s.reflectivity;
            } else if (s.kind == SurfaceKind::Stop)
                next = ray.direction;
            else {
                const auto& medium = cat.get(s.material);
                const double nn = medium.index(ray.wavelength);
                if (!refract(ray.direction, hit->normal, n, nn, next)) {
                    if (polarized) out.power = 0;
                    out.status = TraceStatus::TotalInternalReflection;
                    out.failedSurface = i;
                    return out;
                }
                if (polarized) {
                    apply(film(nn).transmitted);
                    out.power *= s.transmission;
                } else out.power *= (1 - fresnel(ray.direction, hit->normal, n, nn)) * s.transmission;
                n = nn;
                absorption = medium.absorptionPerMm(ray.wavelength);
            }
            ray.origin = hit->point;
            ray.direction = next;
        }
        out.exitPoint = ray.origin;
        out.exitDirection = ray.direction;
        out.exitPolarization = ray.polarization;
        out.index = n;
        if (toImage) {
            const auto origin=frames.image.local(ray.origin),direction=frames.image.inverseRotate(ray.direction);
            if (std::abs(direction.z) < 1e-12) {
                out.status = TraceStatus::Miss;
                return out;
            }
            double t = -origin.z / direction.z;
            if (t < 0 && !sys.virtualImage && sys.surfaces.back().thickness >= 0 && !sys.formalGeometry) {
                out.status = TraceStatus::Miss;
                return out;
            }
            out.image = ray.origin + ray.direction * t;
            out.backwardImageProjection = t < 0;
            if (!out.backwardImageProjection) attenuate(t);
            out.imageLocal=frames.image.local(out.image);
            out.points.push_back(out.image);
            if (aperture && sys.imageSemiDiameter > 0 && std::hypot(out.imageLocal.x,out.imageLocal.y) > sys.imageSemiDiameter) {
                out.status = TraceStatus::Vignetted; out.failedSurface = sys.surfaces.size(); return out;
            }
        }
        out.status = TraceStatus::Complete;
    } catch (const std::exception&) {
        out.status = TraceStatus::Invalid;
    }
    return out;
}
Ray pupilRay(const SequentialSystem& s, const Catalog& c, Field f, double w, double px, double py) {
    if (!s.solves.empty()) return pupilRay(resolvedSystem(s, c), c, f, w, px, py);
    return PreparedTrace(s,c,false).aim(angularField(s,c,f), w, px, py);
}

PreparedTrace::PreparedTrace(const SequentialSystem& s, const Catalog& c, bool apertures)
    : system(s), catalog(c), frames(sequentialFrames(s)),
      clear(apertures || hasCoordinates(s) ? clearSemiDiameters(s) : std::vector<double>{}),
      local(hasCoordinates(s)), physicalStop(usesPhysicalStop(s)),
      trackPolarization(s.inputStokes || std::any_of(s.surfaces.begin(), s.surfaces.end(),
          [](const auto& surface) { return surface.enabled && !surface.coating.empty(); })) {
    if (s.rayAiming == RayAiming::Legacy || s.stop >= s.surfaces.size() ||
        s.primary >= s.wavelengths.size()) return;
    const auto& first = frames.surfaces.front();
    const double margin = s.surfaces.front().semiDiameter *
        (std::abs(first.basis[0].z) + std::abs(first.basis[1].z));
    launchZ = s.objectDistance > 0 ? -s.objectDistance
        : std::min(-std::max(30., s.pupilDiameter * 2), first.position.z - margin - 1);
    const double wavelength = s.wavelengths[s.primary].um;
    const auto& stopFrame = frames.surfaces[s.stop];
    const auto atStop = [&](Ray ray) -> std::optional<Vec3> {
        const auto hit = trace(ray, false, s.stop, false);
        if (hit.status != TraceStatus::Complete) return {};
        return stopFrame.local(hit.exitPoint);
    };
    constexpr double h = 1e-5;
    for (const auto axis : {Vec3{1,0,0}, Vec3{0,1,0}}) {
        const auto transfer = [&](double height, double slope) {
            return atStop({Vec3{0,0,launchZ} + axis * (height + launchZ * slope),
                           Vec3{0,0,1} + axis * slope, wavelength});
        };
        const auto nearPlus = transfer(h, 0), nearMinus = transfer(-h, 0);
        const auto farPlus = transfer(0, h), farMinus = transfer(0, -h);
        double location = 0;
        double magnification = 1;
        if (nearPlus && nearMinus && farPlus && farMinus) {
            const auto A = (*nearPlus - *nearMinus) / (2 * h);
            const auto B = (*farPlus - *farMinus) / (2 * h);
            if (A.norm2() > 1e-18) {
                location = A.dot(B) / A.norm2();
                const auto M = A + (s.objectDistance > 0 ? B / s.objectDistance : Vec3{});
                if (M.norm2() > 1e-18) magnification = M.norm();
            }
        }
        const double radius = s.pupilDiameter * magnification / 2;
        if (axis.x != 0) {
            entrancePlane.x = location;
            paraxialStopRadius.x = radius;
        } else {
            entrancePlane.y = location;
            paraxialStopRadius.y = radius;
        }
    }
    realStopRadius = paraxialStopRadius;
    if (s.rayAiming == RayAiming::Real) {
        const auto x1 = atStop(launch({}, wavelength, 1, 0));
        const auto x0 = atStop(launch({}, wavelength, -1, 0));
        const auto y1 = atStop(launch({}, wavelength, 0, 1));
        const auto y0 = atStop(launch({}, wavelength, 0, -1));
        if (x1 && x0 && (*x1 - *x0).norm() > 1e-9) realStopRadius.x = (*x1 - *x0).norm() / 2;
        if (y1 && y0 && (*y1 - *y0).norm() > 1e-9) realStopRadius.y = (*y1 - *y0).norm() / 2;
    }
}

// TILTSURF changes the sag, but its X/Y field coordinates retain the system axes.
static Vec3 objectPoint(const SequentialSystem& system, double sx, double sy) {
    const double distance = system.objectDistance;
    Vec3 point{-distance * sx, -distance * sy, -distance};
    if (system.objectTilt.norm2() != 0) {
        const auto normal = Pose{{}, system.objectTilt}.rotate({0, 0, 1});
        if (std::abs(normal.z) < 1e-12)
            throw std::invalid_argument("Наклонная плоскость объекта не задаёт единственную высоту вдоль оси Z");
        point.z -= (normal.x * point.x + normal.y * point.y) / normal.z;
    }
    return point;
}

Ray PreparedTrace::launch(Field f, double wavelength, double px, double py) const {
    const double sx = tan(f.x * deg), sy = tan(f.y * deg);
    const double radius = system.pupilDiameter / 2;
    const double distance = system.objectDistance;
    if (distance > 0) {
        const Vec3 object = objectPoint(system, sx, sy);
        const double lx = entrancePlane.x - object.z;
        const double ly = entrancePlane.y - object.z;
        if (std::abs(lx) < 1e-10 || std::abs(ly) < 1e-10)
            return {{std::numeric_limits<double>::quiet_NaN(),0,0}, {}, wavelength};
        return {object, Vec3{-object.x / lx + px * radius / -object.z,
                             -object.y / ly + py * radius / -object.z, 1}.unit(), wavelength};
    }
    return {{px * radius + (launchZ - entrancePlane.x) * sx,
             py * radius + (launchZ - entrancePlane.y) * sy, launchZ},
            Vec3{sx, sy, 1}.unit(), wavelength};
}

Ray PreparedTrace::aim(Field f, double w, double px, double py) const {
    const auto& s = system;
    const auto& c = catalog;
    if (s.stop >= s.surfaces.size() || !std::isfinite(s.pupilDiameter) || s.pupilDiameter <= 0)
        throw std::invalid_argument("Invalid stop or entrance pupil");
    const auto pupil = vignettedPupil(f, px, py);
    px = pupil.x;
    py = pupil.y;
    const auto weight = [&](Ray ray) {
        if (s.pupilApodization == 1)
            ray.power *= std::exp(-2*s.apodizationFactor*(px*px+py*py));
        else if (s.pupilApodization == 2 && s.objectDistance > 0)
            ray.power *= std::pow(std::abs(ray.direction.z), 3);
        return ray;
    };
    if (s.rayAiming == RayAiming::Off) return weight(launch(f, w, px, py));
    const bool importedAiming = s.rayAiming != RayAiming::Legacy;

    double start = s.objectDistance > 0 ? -s.objectDistance : -std::max(30.0, s.pupilDiameter * 2);
    Vec3 direction = Vec3{tan(f.x * deg), tan(f.y * deg), 1}.unit();
    auto aimingRadius = s.rayAiming == RayAiming::Real ? realStopRadius : paraxialStopRadius;
    if (!importedAiming) {
        double stopRadius = s.pupilDiameter / 2;
        if (!physicalStop && std::none_of(s.surfaces.begin(), s.surfaces.begin() + s.stop,
            [](const Surface& surface) {
                return surface.kind == SurfaceKind::Mirror || surface.tilt.norm2() > 0 || surface.decenter.norm2() > 0;
            })) {
            const auto transfer = paraxialTransferToSurface(s, c, w, s.stop);
            const double magnification = std::abs(transfer[0] + (s.objectDistance > 0 ? transfer[1] / s.objectDistance : 0));
            if (magnification < 1e-10)
                throw std::invalid_argument("Stop is at a pupil singularity");
            stopRadius *= magnification;
        }
        aimingRadius = {stopRadius, stopRadius, 0};
    }
    const Vec3 stopTarget = {px * aimingRadius.x, py * aimingRadius.y, 0};
    double ax = stopTarget.x, ay = stopTarget.y;
    const bool localCoordinates=local;
    if (importedAiming) start = launchZ;
    if(localCoordinates && s.objectDistance==0) {
        const auto& frame=frames.surfaces.front();const double r=clear.front();
        const double margin=r*(std::abs(frame.basis[0].z)+std::abs(frame.basis[1].z))+std::abs(sag(s.surfaces.front(),r,0)*frame.basis[2].z);
        start=std::min(start,frame.position.z-margin-1);
    }
    const double stopZ = localCoordinates?0:frames.surfaces.at(s.stop).position.z;
    auto make = [&](double x, double y) {
        Vec3 target{x, y, stopZ};
        Ray ray;
        if (s.objectDistance > 0) {
            ray.origin = objectPoint(s, std::tan(f.x * deg), std::tan(f.y * deg));
            ray.direction = (target - ray.origin).unit();
        } else {
            ray.direction = direction;
            ray.origin = target - direction * ((stopZ - start) / direction.z);
        }
        ray.wavelength = w;
        return ray;
    };
    const auto& stopPose=frames.surfaces.at(s.stop);
    if(localCoordinates){const auto target=stopPose.world(stopTarget);ax=target.x;ay=target.y;}
    auto residual = [&](double x, double y) -> std::optional<Vec3> {
        auto t = trace(make(x, y), false, s.stop, false);
        if (t.status != TraceStatus::Complete)
            return {};
        return stopPose.local(t.exitPoint) - stopTarget;
    };
    if (importedAiming) {
        const Ray initial = launch(f, w, px, py);
        if (finite(initial.direction) && std::abs(initial.direction.z) > 1e-10) {
            const Vec3 projection = initial.origin + initial.direction * ((stopZ - initial.origin.z) / initial.direction.z);
            const auto original = residual(ax, ay);
            const auto candidate = residual(projection.x, projection.y);
            if (candidate && (!original || candidate->norm2() < original->norm2())) {
                ax = projection.x;
                ay = projection.y;
            } else if (!original && !candidate) {
                const double length = std::hypot(initial.direction.x, initial.direction.y);
                const Vec3 meridian = length > 1e-10
                    ? Vec3{initial.direction.x / length, initial.direction.y / length, 0} : Vec3{0,1,0};
                double best = std::numeric_limits<double>::infinity();
                for (const double shift : {-4., -2., -1., -.5, .5, 1., 2., 4.}) {
                    const auto seed = projection + meridian * (shift * s.pupilDiameter/2);
                    const auto error = residual(seed.x, seed.y);
                    if (error && error->norm2() < best) {
                        best = error->norm2();
                        ax = seed.x;
                        ay = seed.y;
                    }
                }
            }
        }
    }
    for (int i = 0; i < 30; ++i) {
        auto e = residual(ax, ay);
        if (!e) break;
        if (std::hypot(e->x, e->y) < 1e-8) return weight(make(ax,ay));
        double h = 1e-4;
        auto ex = residual(ax + h, ay), ey = residual(ax, ay + h);
        if (!ex || !ey)
            break;
        double a = (ex->x - e->x) / h, b = (ey->x - e->x) / h, cc = (ex->y - e->y) / h,
               d = (ey->y - e->y) / h, det = a * d - b * cc;
        if (std::abs(det) < 1e-12)
            break;
        const double dx = (d * e->x - b * e->y) / det, dy = (-cc * e->x + a * e->y) / det;
        bool improved = false;
        for (double scale = 1; scale >= 1. / 128; scale /= 2) {
            auto trial = residual(ax - scale * dx, ay - scale * dy);
            if (trial && std::hypot(trial->x, trial->y) < std::hypot(e->x, e->y)) {
                ax -= scale * dx; ay -= scale * dy; improved = true; break;
            }
        }
        if (!improved) break;
    }
    const auto final = residual(ax, ay);
    // Unaimed rays must never masquerade as samples at the requested pupil point.
    // An invalid ray is counted as lost by analyses, while successful samples remain usable.
    if (!final || std::hypot(final->x, final->y) > 1e-7)
        return {{std::numeric_limits<double>::quiet_NaN(), 0, 0}, {}, w};
    return weight(make(ax, ay));
}
double apertureDiameter(const SequentialSystem& sys, const Catalog& c, ApertureType type, double value) {
    if (!std::isfinite(value) || value <= 0) throw std::invalid_argument("Апертура должна быть положительной");
    if (type == ApertureType::EntranceDiameter) return value;
    auto s = resolvedSystem(sys, c);
    const double w = s.wavelengths.at(s.primary).um;
    const auto p = paraxial(s, c, w);
    if (type == ApertureType::FNumber) return std::abs(p.efl) / value;
    if (type == ApertureType::ObjectNA) {
        if (s.objectDistance <= 0 || value >= 1)
            throw std::invalid_argument("NA объекта: нужен конечный объект в воздухе и 0 < NA < 1");
        return 2 * s.objectDistance * tan(asin(value));
    }
    if (type != ApertureType::ImageNA) throw std::invalid_argument("Неизвестный тип апертуры");
    double n = 1;
    for (const auto& surface : s.surfaces)
        if (surface.enabled && surface.kind == SurfaceKind::Refract) n = c.get(surface.material).index(w);
    if (value >= n) throw std::invalid_argument("NA изображения должна быть меньше показателя выходной среды");
    const double power = std::abs(p.matrix[2] + (s.objectDistance > 0 ? p.matrix[3] / s.objectDistance : 0));
    if (power < 1e-12) throw std::invalid_argument("NA не определена для коллимированного выходного пучка");
    return 2 * n * tan(asin(value / n)) / power;
}
namespace {
struct ParaxialTransfer { double A = 1, B = 0, C = 0, D = 1, n = 1; };

ParaxialTransfer centeredTransfer(const SequentialSystem& s, const Catalog& cat, double w, size_t end) {
    ParaxialTransfer transfer;
    auto& [A, B, C, D, n] = transfer;
    const bool automaticAxis = autoReflectAxis(s);
    int direction = 1;
    bool rolled = false;
    for (size_t i = 0; i < end; ++i) {
        const auto& surface = s.surfaces[i];
        if (surface.enabled && (surface.tilt.norm2() > 0 || surface.decenter.norm2() > 0))
            throw std::invalid_argument("Для наклонённых и смещённых поверхностей используйте дифференциальный первый порядок");
        const auto& coordinates = surface.coordinates;
        if (coordinates.mode != CoordinateMode::None) {
            if (coordinates.mode != CoordinateMode::Relative || coordinates.shift.norm2() != 0 ||
                coordinates.tilt.x != 0 || coordinates.tilt.y != 0 || !std::isfinite(coordinates.tilt.z))
                throw std::invalid_argument("Для локальных и неосесимметричных поверхностей используйте дифференциальный первый порядок");
            rolled |= coordinates.tilt.z != 0;
        }
        if (surface.enabled && !surface.coordinateOnly && (surface.profile != SurfaceProfile::Standard ||
            (rolled && surface.aperture.shape != ApertureShape::Circle)))
            throw std::invalid_argument("Для локальных и неосесимметричных поверхностей используйте дифференциальный первый порядок");
        if (!surface.coordinateOnly && surface.enabled) {
            const double before = n;
            const int incomingDirection = direction;
            if (surface.kind == SurfaceKind::Mirror) {
                direction = -direction;
                n = -n;
            } else if (surface.kind == SurfaceKind::Refract) {
                n = direction * cat.get(surface.material).index(w);
            }
            const double power = surface.idealFocalLength != 0 ? std::abs(n) / surface.idealFocalLength
                : surface.radius == 0 ? 0 : (n - before) / (surface.radius * (automaticAxis ? incomingDirection : 1));
            C -= power * A;
            D -= power * B;
        }
        if (i + 1 < s.surfaces.size()) {
            const double gap = automaticAxis && direction < 0 ? -std::abs(surface.thickness) : surface.thickness;
            A += (gap / n) * C;
            B += (gap / n) * D;
        }
    }
    return transfer;
}
}

std::array<double, 4> paraxialTransferToSurface(const SequentialSystem& s, const Catalog& cat, double w, size_t surface) {
    if (surface >= s.surfaces.size()) throw std::out_of_range("Параксиальная плоскость не существует");
    if (!s.solves.empty()) return paraxialTransferToSurface(resolvedSystem(s, cat), cat, w, surface);
    const auto [A, B, C, D, n] = centeredTransfer(s, cat, w, surface);
    return {A, B, C, D};
}

Paraxial paraxial(const SequentialSystem& s, const Catalog& cat, double w) {
    if (!s.solves.empty()) return paraxial(resolvedSystem(s, cat), cat, w);
    if(hasCoordinates(s) || hasAnamorphicSurfaces(s))throw std::invalid_argument("Для локальных/неосесимметричных систем используйте дифференциальный первый порядок");
    const auto [A, B, C, D, n] = centeredTransfer(s, cat, w, s.surfaces.size());
    if (std::abs(C) < 1e-14)
        throw std::invalid_argument("Афокальная система: фокусное расстояние не определено");
    const double efl = -std::abs(n) / C;
    double working = 0;
    if (s.objectDistance > 0) {
        const PreparedTrace geometry(s, cat, false);
        const auto marginal = geometry.trace(geometry.aim({}, w, 0, 1), false, SIZE_MAX, false);
        const double numericalAperture = marginal.index * std::hypot(marginal.exitDirection.x, marginal.exitDirection.y);
        if (marginal.status == TraceStatus::Complete && numericalAperture > 1e-12)
            working = 1 / (2 * numericalAperture);
    }
    return {efl, -n * A / C, std::abs(efl) / s.pupilDiameter, working, {A, B, C, D}};
}
double autofocus(SequentialSystem& s, const Catalog& c) {
    if (s.afocalImageSpace) throw std::invalid_argument("Автофокус требует конечной плоскости изображения");
    if (s.virtualImage) throw std::invalid_argument("Автофокус виртуального изображения ещё не поддерживается");
    if(hasCoordinates(s))throw std::invalid_argument("Автофокус локальных систем ещё не поддержан; оптимизируйте последний промежуток по RMS");
    if (s.surfaces.empty() || s.fields.empty() || s.primary >= s.wavelengths.size())
        throw std::invalid_argument("Autofocus requires surfaces, fields and a primary wavelength");
    if (!s.solves.empty()) {
        if (imageThicknessLinked(s))
            throw std::invalid_argument("Автофокус требует независимой толщины до изображения: удалите её связи");
        auto candidate = s;
        auto physical = resolvedSystem(s, c);
        const double z = autofocus(physical, c);
        candidate.surfaces.back().thickness = physical.surfaces.back().thickness;
        candidate.defocus = 0;
        applySolves(candidate, c);
        s = std::move(candidate);
        return z;
    }
    std::vector<Vec3> a, b;
    double base = s.vertices().back();
    auto field = s.fields.front();
    for (int iy = -6; iy <= 6; ++iy)
        for (int ix = -6; ix <= 6; ++ix) {
            double x = ix / 6.0, y = iy / 6.0;
            if (x * x + y * y > 1)
                continue;
            auto t = trace(s, c, pupilRay(s, c, field, s.wavelengths[s.primary].um, x, y), false);
            if (t.status != TraceStatus::Complete || std::abs(t.exitDirection.z) < 1e-10)
                continue;
            Vec3 slope = t.exitDirection / t.exitDirection.z;
            a.push_back(t.exitPoint + slope * (base - t.exitPoint.z));
            b.push_back(slope);
        }
    if (a.size() < 5)
        throw std::runtime_error("Insufficient rays for autofocus");
    Vec3 ca, cb;
    for (size_t i = 0; i < a.size(); ++i) {
        ca = ca + a[i];
        cb = cb + b[i];
    }
    ca = ca / a.size();
    cb = cb / b.size();
    double num = 0, den = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        Vec3 aa = a[i] - ca, bb = b[i] - cb;
        num += aa.x * bb.x + aa.y * bb.y;
        den += bb.x * bb.x + bb.y * bb.y;
    }
    if (den < 1e-15)
        throw std::runtime_error("Collimated rays cannot be focused");
    double distance = -num / den;
    const bool reflected = std::count_if(s.surfaces.begin(), s.surfaces.end(),
        [](const Surface& surface) { return surface.enabled && surface.kind == SurfaceKind::Mirror; }) % 2 != 0;
    if ((reflected ? distance > 0 : distance < 0) || !std::isfinite(distance))
        throw std::runtime_error("Виртуальный фокус вне расчётного пространства изображения");
    s.surfaces.back().thickness = distance;
    s.defocus = 0;
    return base + distance;
}
} // namespace optics

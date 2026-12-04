#include "optics/model.hpp"
#include <algorithm>
#include <limits>

namespace optics {
double autofocusAllFields(SequentialSystem& system, const Catalog& catalog, int grid) {
    if (system.afocalImageSpace) throw std::invalid_argument("Автофокус требует конечной плоскости изображения");
    if (system.virtualImage) throw std::invalid_argument("Автофокус виртуального изображения ещё не поддерживается");
    if(hasCoordinates(system))throw std::invalid_argument("Общий автофокус локальных систем ещё не поддержан");
    if (grid < 3 || grid > 65 || system.fieldType == FieldType::RealImageHeight)
        throw std::invalid_argument("Общий автофокус: сетка 3…65; реальная высота изображения не поддержана");
    if (imageThicknessLinked(system))
        throw std::invalid_argument("Автофокус требует независимой толщины до изображения");
    auto s = resolvedSystem(system, catalog);
    const auto errors = s.validate(catalog);
    if (!errors.empty()) throw std::invalid_argument(errors.front());
    const double base = s.vertices().back();
    const double waveScale = std::max_element(s.wavelengths.begin(), s.wavelengths.end(),
        [](const Wavelength& a, const Wavelength& b) { return a.weight < b.weight; })->weight;
    const double fieldScale = std::max_element(s.fields.begin(), s.fields.end(),
        [](const Field& a, const Field& b) { return a.weight < b.weight; })->weight;
    double numerator = 0, denominator = 0, fieldWeight = 0;
    for (const auto& field : s.fields) {
        struct Sample { Vec3 a, b; double weight; };
        std::vector<Sample> samples;
        Vec3 ca, cb; double power = 0;
        for (const auto wave : s.wavelengths) {
            const double relativeWeight = wave.weight / waveScale;
            for (int y = 0; y < grid; ++y) for (int x = 0; x < grid; ++x) {
                const double px = 2.*x/(grid-1)-1, py = 2.*y/(grid-1)-1;
                if (px*px+py*py > 1+1e-12) continue;
                const auto ray = trace(s,catalog,pupilRay(s,catalog,field,wave.um,px,py),false);
                if (ray.status != TraceStatus::Complete || std::abs(ray.exitDirection.z) < 1e-10) continue;
                const Vec3 b = ray.exitDirection/ray.exitDirection.z;
                const Vec3 a = ray.exitPoint + b*(base-ray.exitPoint.z);
                const double w = relativeWeight*ray.power;
                samples.push_back({a,b,w}); ca=ca+a*w; cb=cb+b*w; power+=w;
            }
        }
        if (samples.size()<5 || !(power>0)) throw std::runtime_error("Недостаточно лучей для общего автофокуса");
        ca=ca/power; cb=cb/power;
        const double relativeFieldWeight = field.weight / fieldScale;
        for (const auto& point : samples) {
            const Vec3 a=point.a-ca, b=point.b-cb;
            const double w=relativeFieldWeight*(point.weight/power);
            numerator+=w*(a.x*b.x+a.y*b.y);
            denominator+=w*(b.x*b.x+b.y*b.y);
        }
        fieldWeight+=relativeFieldWeight;
    }
    if (!(denominator/fieldWeight>1e-15)) throw std::runtime_error("Коллимированные лучи не имеют конечного фокуса");
    const double distance=-numerator/denominator;
    const bool reflected = std::count_if(s.surfaces.begin(),s.surfaces.end(),[](const auto& a){return a.enabled && a.kind==SurfaceKind::Mirror;}) % 2;
    if (!std::isfinite(distance) || (reflected ? distance>0 : distance<0)) throw std::runtime_error("Общий фокус вне допустимой плоскости изображения");
    auto candidate=system;
    candidate.surfaces.back().thickness=distance; candidate.defocus=0;
    applySolves(candidate,catalog);
    const auto invalid=candidate.validate(catalog);
    if(!invalid.empty())throw std::invalid_argument(invalid.front());
    system=std::move(candidate);
    return base+distance;
}
} // namespace optics

namespace optics {
double focusByCriterion(SequentialSystem& system,const Catalog& catalog,int criterion,bool allFields) {
    if(criterion<0 || criterion>2)throw std::invalid_argument("Неизвестный критерий фокусировки");
    if(criterion==0)return allFields?autofocusAllFields(system,catalog,system.pupilGrid):autofocus(system,catalog);
    if(system.afocalImageSpace)throw std::invalid_argument("Афокальная система: конечный фокус отсутствует; используйте угловой анализ");
    if(system.surfaces.empty() || system.primary>=system.wavelengths.size() || system.fields.empty())throw std::invalid_argument("Нет поверхностей, полей или первичной волны");
    if(imageThicknessLinked(system))throw std::invalid_argument("Последний промежуток связан; сначала отключите его решатель");
    auto s=resolvedSystem(system,catalog);
    const auto p=paraxial(s,catalog,s.wavelengths[s.primary].um);
    double n=1;
    for(const auto& a:s.surfaces)if(a.enabled && !a.coordinateOnly){if(a.kind==SurfaceKind::Mirror)n=-n;else if(a.kind==SurfaceKind::Refract)n=std::copysign(catalog.get(a.material).index(s.wavelengths[s.primary].um),n);}
    double distance=p.bfl;
    if(s.objectDistance>0){const auto& m=p.matrix;const double power=m[2]+m[3]/s.objectDistance;if(std::abs(power)<1e-14)throw std::invalid_argument("Конечный фокус отсутствует");distance=-n*(m[0]+m[1]/s.objectDistance)/power;}
    const bool reflected=n<0;
    if(!std::isfinite(distance) || (reflected?distance>0:distance<0))throw std::invalid_argument("Фокус виртуального изображения вне поддержанного диапазона");
    if(criterion==2){
        auto objective=[&](double value){
            auto trial=s;trial.surfaces.back().thickness=value;trial.defocus=0;
            double sum=0,weight=0;
            const size_t fields=allFields?s.fields.size():1;
            for(size_t f=0;f<fields;++f)for(size_t w=0;w<(allFields?s.wavelengths.size():1);++w){
                trial.primary=allFields?w:s.primary;
                const auto wave=wavefront(trial,catalog,s.fields[f],std::min(s.pupilGrid,25));
                if(wave.samples.size()<5 || !std::isfinite(wave.rms))throw std::invalid_argument("Недостаточно лучей для волнового автофокуса");
                const double factor=s.fields[f].weight*s.wavelengths[trial.primary].weight;
                sum+=factor*wave.rms*wave.rms;weight+=factor;
            }
            return sum/weight;
        };
        double center=distance,centerScore=objective(center),span=std::max(1.,std::abs(distance)*.05);
        auto safeScore=[&](double value){try{return objective(value);}catch(const std::exception&){return std::numeric_limits<double>::infinity();}};
        double lo=0,hi=0;bool bracketed=false;
        for(int expansion=0;expansion<16;++expansion){
            lo=reflected?center-span:std::max(1e-7,center-span);
            hi=reflected?std::min(-1e-7,center+span):center+span;
            const double left=safeScore(lo),right=safeScore(hi);
            if(left>=centerScore && right>=centerScore){bracketed=true;break;}
            if(left<right){center=lo;centerScore=left;}else{center=hi;centerScore=right;}
            span*=2;
        }
        if(!bracketed)throw std::runtime_error("Не удалось ограничить минимум волновой аберрации; схема не изменена");
        constexpr double ratio=.6180339887498948482;
        double a=hi-ratio*(hi-lo),b=lo+ratio*(hi-lo),fa=safeScore(a),fb=safeScore(b);
        for(int i=0;i<64;++i){if(fa<fb){hi=b;b=a;fb=fa;a=hi-ratio*(hi-lo);fa=safeScore(a);}else{lo=a;a=b;fa=fb;b=lo+ratio*(hi-lo);fb=safeScore(b);}}
        distance=std::min(fa,fb)<centerScore?(fa<fb?a:b):center;
    }
    auto candidate=system;candidate.surfaces.back().thickness=distance;candidate.defocus=0;applySolves(candidate,catalog);
    const auto errors=candidate.validate(catalog);if(!errors.empty())throw std::invalid_argument(errors.front());
    system=std::move(candidate);return system.imageZ(catalog);
}
}

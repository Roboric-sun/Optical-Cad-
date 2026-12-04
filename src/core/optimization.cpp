#include "optimization_internal.hpp"
#include <algorithm>
#include <limits>
#include <map>
#include <numeric>
#include <set>

namespace optics {
static bool angularMerit(MeritKind kind) {
    return kind == MeritKind::AngularRMS || kind == MeritKind::AngularMagnificationX ||
           kind == MeritKind::AngularMagnificationY;
}

void detail::validateMeritDomain(const SequentialSystem& system, const OptimizationPlan& plan, bool changingGeometry) {
    if (system.afocalImageSpace) {
        if (changingGeometry && (plan.refocus || std::any_of(plan.variables.begin(), plan.variables.end(), [&](const auto& v) {
                return v.parameter == VariableParameter::Defocus ||
                       (v.parameter == VariableParameter::Thickness && v.surface + 1 == system.surfaces.size());
            })))
            throw std::invalid_argument("В афокальном расчёте плоскость изображения не является переменной");
        for (const auto& operand : plan.operands)
            if (!angularMerit(operand.kind) && operand.kind != MeritKind::Throughput &&
                operand.kind != MeritKind::TotalTrack && operand.kind != MeritKind::EdgeThickness &&
                operand.kind != MeritKind::WavefrontRMS)
                throw std::invalid_argument("Для афокального пучка выберите угловой критерий функции качества");
    } else if (std::any_of(plan.operands.begin(), plan.operands.end(),
                           [](const MeritOperand& operand) { return angularMerit(operand.kind); })) {
        throw std::invalid_argument("Угловой критерий требует афокального пространства");
    }
}
int asphericOrder(VariableParameter p) {
    if (p >= VariableParameter::A4 && p <= VariableParameter::A10) return 4 + 2 * (int(p) - int(VariableParameter::A4));
    if (p >= VariableParameter::A12 && p <= VariableParameter::A22) return 12 + 2 * (int(p) - int(VariableParameter::A12));
    if (p >= VariableParameter::A3 && p <= VariableParameter::A21) return 3 + 2 * (int(p) - int(VariableParameter::A3));
    return 0;
}
double variableValue(const SequentialSystem& s, const OptimizationVariable& v) {
    if (v.parameter == VariableParameter::Defocus)
        return s.defocus;
    const auto& surface = s.surfaces.at(v.surface);
    const int order = asphericOrder(v.parameter);
    if (order) return order % 2 ? surface.oddAsphere[(order-3)/2] : surface.asphere[(order-4)/2];
    switch (v.parameter) {
    case VariableParameter::Radius: return surface.radius;
    case VariableParameter::Thickness: return surface.thickness;
    case VariableParameter::Conic: return surface.conic;
    default: throw std::invalid_argument("Unknown optimization parameter");
    }
}
void detail::setVariable(SequentialSystem& s, const OptimizationVariable& v, double value) {
    if (v.parameter == VariableParameter::Defocus) {
        s.defocus = value;
        return;
    }
    auto& surface = s.surfaces.at(v.surface);
    const int order = asphericOrder(v.parameter);
    if (order) {
        if (order % 2) surface.oddAsphere[(order-3)/2] = value;
        else surface.asphere[(order-4)/2] = value;
        return;
    }
    switch (v.parameter) {
    case VariableParameter::Radius: surface.radius = value; break;
    case VariableParameter::Thickness: surface.thickness = value; break;
    case VariableParameter::Conic: surface.conic = value; break;
    default: throw std::invalid_argument("Unknown optimization parameter");
    }
}
std::vector<std::string> OptimizationPlan::validate(const SequentialSystem& s, bool changingGeometry) const {
    std::vector<std::string> errors;
    try {
        detail::validateMeritDomain(s, *this, changingGeometry);
    } catch (const std::invalid_argument& e) {
        errors.push_back(e.what());
    }
    if (variables.empty() || variables.size() > 64 || operands.empty() || operands.size() > 64)
        errors.push_back("Нужно 1…64 переменных и 1…64 критериев");
    if (iterations < 1 || iterations > 100 || pupilGrid < 3 || pupilGrid > 33 ||
        !std::isfinite(minimumThroughput) || minimumThroughput < 0 || minimumThroughput > 1)
        errors.push_back("Некорректные параметры оптимизации");
    if (int(algorithm) < 0 || int(algorithm) > 1 || starts < 1 || starts > 8)
        errors.push_back("Некорректный алгоритм или число стартов (1…8)");
    if (refocus && allFieldsFocus && s.fieldType == FieldType::RealImageHeight)
        errors.push_back("Общий автофокус не поддерживает поля реальной высоты, зависящие от плоскости изображения");
    std::set<std::pair<int, size_t>> seen;
    for (auto& v : variables) {
        const bool defocus = v.parameter == VariableParameter::Defocus;
        if (int(v.parameter) < 0 || int(v.parameter) > int(VariableParameter::A21) ||
            (!defocus && v.surface >= s.surfaces.size()) || !std::isfinite(v.lower) ||
            !std::isfinite(v.upper) || !std::isfinite(v.step) || v.lower >= v.upper ||
            !std::isfinite(v.upper - v.lower) || v.step <= 0 || v.step > v.upper - v.lower)
            errors.push_back("Некорректная переменная или её границы");
        if(!defocus && v.surface<s.surfaces.size() && s.surfaces[v.surface].profile!=SurfaceProfile::Standard &&
           (asphericOrder(v.parameter)!=0 || (v.parameter==VariableParameter::Conic && s.surfaces[v.surface].profile==SurfaceProfile::Toroidal)))
            errors.push_back("Этот параметр не поддерживается выбранным профилем");
        if (v.parameter == VariableParameter::Thickness && v.lower < 0)
            errors.push_back("Толщина не может быть отрицательной");
        if ((v.parameter == VariableParameter::Radius && isSolved(s, SolveParameter::Radius, v.surface)) ||
            (v.parameter == VariableParameter::Thickness && isSolved(s, SolveParameter::Thickness, v.surface)))
            errors.push_back("Связанный параметр нельзя назначить независимой переменной оптимизации");
        if (!seen.insert({int(v.parameter), defocus ? 0 : v.surface}).second)
            errors.push_back("Переменная задана дважды");
        if (refocus && (defocus || (v.parameter == VariableParameter::Thickness &&
                                   v.surface + 1 == s.surfaces.size())))
            errors.push_back("Автофокус управляет последней толщиной и дефокусом: уберите их из переменных");
    }
    if (refocus && imageThicknessLinked(s))
        errors.push_back("Автофокус конфликтует со связями толщины до изображения");
    double weights = 0;
    for (auto& o : operands) {
        if (int(o.kind) < 0 || int(o.kind) > int(MeritKind::AngularMagnificationY) || o.field < -1 ||
            (o.field >= 0 && size_t(o.field) >= s.fields.size()) || !std::isfinite(o.target) ||
            !std::isfinite(o.scale) || o.scale <= 0 || !std::isfinite(o.weight) || o.weight <= 0 ||
            !std::isfinite(o.frequency) || !std::isfinite(o.height) || o.surface > 499)
            errors.push_back("Некорректный критерий, поле, масштаб или вес");
        if ((o.kind == MeritKind::MTFX || o.kind == MeritKind::MTFY) &&
            (!std::isfinite(o.frequency) || o.frequency < 0 || pupilGrid < 33))
            errors.push_back("MTF требует частоты ≥ 0 и сетки зрачка 33");
        if (o.kind == MeritKind::EdgeThickness &&
            (s.surfaces.size()<2 || o.surface >= s.surfaces.size()-1 || !std::isfinite(o.height) || o.height < 0))
            errors.push_back("Толщина края требует пару поверхностей и высоту ≥ 0");
        if((hasCoordinates(s)||usesAdvancedSurfaces(s)) && o.kind!=MeritKind::SpotRMS && o.kind!=MeritKind::CentroidX &&
           o.kind!=MeritKind::CentroidY && o.kind!=MeritKind::Throughput && !angularMerit(o.kind))
            errors.push_back("В локальных системах доступны геометрическое пятно, центры и пропускание");
        weights += o.weight;
    }
    if (!std::isfinite(weights))
        errors.push_back("Сумма весов слишком велика");
    return errors;
}
OptimizationPlan defaultOptimization(const SequentialSystem& s, const Catalog& c) {
    OptimizationPlan p;
    for (size_t i = 0; i < s.surfaces.size(); ++i) {
        double r = s.surfaces[i].radius;
        if (!s.surfaces[i].enabled || r == 0 || s.surfaces[i].kind != SurfaceKind::Refract || isSolved(s, SolveParameter::Radius, i))
            continue;
        p.variables.push_back({VariableParameter::Radius, i, std::min(.7 * r, 1.3 * r),
                               std::max(.7 * r, 1.3 * r), std::abs(r) * .05});
        if (p.variables.size() == 63)
            break;
    }
    if (s.afocalImageSpace) {
        for (size_t i = 0; i + 1 < s.surfaces.size() && p.variables.size() < 64; ++i) {
            const auto& surface = s.surfaces[i];
            const double gap = surface.thickness;
            if (!surface.enabled || surface.coordinateOnly || gap <= 0 || isSolved(s, SolveParameter::Thickness, i)) continue;
            p.variables.push_back({VariableParameter::Thickness, i, .8 * gap, 1.2 * gap, .02 * gap});
        }
        p.operands.push_back({MeritKind::AngularRMS, -1, 0, 1, 1});
        if (!s.fields.empty()) {
            try {
                const auto m = angularScale(s, c, s.fields.front()).matrix;
                p.operands.push_back({MeritKind::AngularMagnificationX, 0, m[0], .01 * std::max(1., std::abs(m[0])), 1});
                p.operands.push_back({MeritKind::AngularMagnificationY, 0, m[3], .01 * std::max(1., std::abs(m[3])), 1});
            } catch (const std::exception&) {}
        }
        return p;
    }
    p.variables.push_back({VariableParameter::Defocus, 0, s.defocus - 10, s.defocus + 10, .5});
    p.operands.push_back({MeritKind::SpotRMS, -1, 0, .01, 1});
    try {
        if(usesAdvancedSurfaces(s))throw std::invalid_argument("Геометрическая цель для новых профилей/масок");
        auto efl = paraxial(s, c, s.wavelengths.at(s.primary).um).efl;
        p.operands.push_back({MeritKind::EFL, -1, efl, std::max(1., std::abs(efl) * .01), 1});
    } catch (const std::exception&) {
        // A geometric RMS objective also works for systems without a paraxial model.
    }
    return p;
}
MeritEvaluation evaluateMerit(const SequentialSystem& s, const Catalog& c,
                             const OptimizationPlan& p) {
    auto errors = p.validate(s, false);
    if (!errors.empty()) throw std::invalid_argument(errors.front());
    if (!s.solves.empty()) return evaluateMerit(resolvedSystem(s, c), c, p);
    if (errors.empty())
        errors = s.validate(c);
    if (!errors.empty())
        throw std::invalid_argument(errors.front());
    std::vector<Spot> spots;
    std::vector<double> throughput;
    const bool needSpots = p.minimumThroughput > 0 ||
        std::any_of(p.operands.begin(), p.operands.end(), [](auto o) {
            return o.kind == MeritKind::SpotRMS || o.kind == MeritKind::CentroidX ||
                   o.kind == MeritKind::CentroidY || o.kind == MeritKind::Throughput || o.kind == MeritKind::AngularRMS;
        });
    if (needSpots) {
        double waveWeights = 0;
        std::map<double, std::pair<double, size_t>> groups;
        for (auto w : s.wavelengths) {
            waveWeights += w.weight;
            groups[w.um].first += w.weight;
            ++groups[w.um].second;
        }
        for (auto f : s.fields) {
            auto sp = s.afocalImageSpace ? angularSpot(s, c, f, p.pupilGrid) : spot(s, c, f, p.pupilGrid);
            const double incident = double(sp.launched) / s.wavelengths.size() * (waveWeights / sp.wavelengthWeightScale);
            double transmitted = 0, surviving = 0;
            for (auto sample : sp.samples)
                transmitted += sample.power;
            // Count survival using the input spectral weights, independent of coatings/Fresnel.
            for (const auto& [um, group] : groups)
                surviving += (group.first / sp.wavelengthWeightScale) / group.second *
                    std::count_if(sp.samples.begin(), sp.samples.end(),
                                  [um](auto a) { return a.wavelength == um; });
            if (incident <= 0 || surviving / incident + 1e-12 < p.minimumThroughput)
                throw std::runtime_error("Слишком много виньетированных лучей для оптимизации");
            throughput.push_back(transmitted / incident);
            spots.push_back(std::move(sp));
        }
    }
    MeritEvaluation out;
    double weights = 0;
    for (const auto& o : p.operands) weights += o.weight;
    std::map<size_t, Diffraction> diffractionCache;
    std::map<size_t, AngularScale> angularCache;
    std::optional<AnalysisCurve> distortionCache;
    std::map<std::pair<size_t,size_t>,double> waveCache;
    for (const auto& o : p.operands) {
        auto value = [&](size_t f, size_t wave) {
            switch (o.kind) {
            case MeritKind::AngularRMS: {
                const auto& sp = spots.at(f);
                if (sp.traceFailed() || !std::isfinite(sp.rms))
                    throw std::runtime_error("Недостоверное пятно в функции качества, поле " + std::to_string(f + 1));
                return sp.rms * arcminutesPerRadian;
            }
            case MeritKind::AngularMagnificationX:
            case MeritKind::AngularMagnificationY:
                if (!angularCache.contains(f)) angularCache[f] = angularScale(s, c, s.fields[f]);
                return angularCache.at(f).matrix[o.kind == MeritKind::AngularMagnificationX ? 0 : 3];
            case MeritKind::SpotRMS:
            case MeritKind::CentroidX:
            case MeritKind::CentroidY: {
                const auto& sp = spots.at(f);
                if (sp.traceFailed() || !std::isfinite(sp.rms))
                    throw std::runtime_error("Недостоверное пятно в функции качества, поле " + std::to_string(f + 1));
                return o.kind == MeritKind::SpotRMS ? sp.rms :
                       o.kind == MeritKind::CentroidX ? sp.centroid.x : sp.centroid.y;
            }
            case MeritKind::Throughput: return throughput.at(f);
            case MeritKind::EFL: return paraxial(s, c, s.wavelengths[s.primary].um).efl;
            case MeritKind::BFL: return paraxial(s, c, s.wavelengths[s.primary].um).bfl;
            case MeritKind::ImageDistance: return s.imageZ();
            case MeritKind::TotalTrack: return s.vertices().back();
            case MeritKind::EdgeThickness: {
                const auto& a=s.surfaces[o.surface]; const auto& b=s.surfaces[o.surface+1];
                if(a.decenter.norm2()!=0 || b.decenter.norm2()!=0 || a.tilt.norm2()!=0 || b.tilt.norm2()!=0)
                    throw std::invalid_argument("Толщина края определена только для соосных поверхностей");
                if(o.height>std::min(a.semiDiameter,b.semiDiameter))
                    throw std::invalid_argument("Высота края превышает заданный полудиаметр");
                return a.thickness+sag(b,0,o.height)-sag(a,0,o.height);
            }
            case MeritKind::WavefrontRMS: {
                const auto key=std::make_pair(f,wave);
                if(!waveCache.contains(key)) {
                    const auto field=angularField(s,c,s.fields[f]);
                    auto monochromatic=s; monochromatic.primary=wave;monochromatic.fieldType=FieldType::Angle;
                    waveCache[key]=wavefront(monochromatic,c,field,p.pupilGrid).rms;
                }
                return waveCache.at(key);
            }
            case MeritKind::Distortion:
                if(!distortionCache)distortionCache=distortion(s,c);
                return distortionCache->y.at(0).at(f);
            case MeritKind::MTFX:
            case MeritKind::MTFY: {
                if(!diffractionCache.contains(f))
                    diffractionCache[f]=polychromaticDiffraction(s,c,s.fields[f],64,p.pupilGrid);
                const auto& d=diffractionCache.at(f);
                const auto& mtf=o.kind==MeritKind::MTFX ? d.mtfX : d.mtfY;
                if(o.frequency>d.frequency.back())
                    throw std::invalid_argument("Частота MTF вне рассчитанного диапазона; экстраполяция не выполняется");
                auto high=std::lower_bound(d.frequency.begin(),d.frequency.end(),o.frequency);
                const auto index=size_t(high-d.frequency.begin());
                if(index==0)return mtf.front();
                const double t=(o.frequency-d.frequency[index-1])/(d.frequency[index]-d.frequency[index-1]);
                return mtf[index-1]*(1-t)+mtf[index]*t;
            }
            }
            throw std::invalid_argument("Unknown merit operand");
        };
        const bool global = o.kind == MeritKind::EFL || o.kind == MeritKind::BFL ||
                            o.kind == MeritKind::ImageDistance || o.kind == MeritKind::TotalTrack ||
                            o.kind == MeritKind::EdgeThickness;
        double fieldWeights=0, waveWeights=0;
        for(size_t f=0;f<s.fields.size();++f)
            if(global || o.field<0 || f==size_t(o.field)) {
                fieldWeights+=global || o.field>=0 ? 1 : s.fields[f].weight;
                if(global)break;
            }
        for(const auto& w:s.wavelengths)waveWeights+=w.weight;
        double mean=0, contribution=0;
        for(size_t f=0;f<s.fields.size();++f) {
            if(!global && o.field>=0 && f!=size_t(o.field))continue;
            const double fw=(global || o.field>=0 ? 1 : s.fields[f].weight)/fieldWeights;
            const size_t waves=o.kind==MeritKind::WavefrontRMS ? s.wavelengths.size() : 1;
            for(size_t w=0;w<waves;++w) {
                const double sampleWeight=fw*(o.kind==MeritKind::WavefrontRMS ? s.wavelengths[w].weight/waveWeights : 1);
                const double v=value(f,w), residual=(v-o.target)/o.scale;
                const double weighted=std::sqrt(o.weight/weights)*std::sqrt(sampleWeight)*residual;
                if(!std::isfinite(v) || !std::isfinite(weighted))
                    throw std::runtime_error("Функция качества не имеет конечного значения");
                out.residuals.push_back(weighted);
                mean+=sampleWeight*v;
                contribution+=o.weight*sampleWeight*residual*residual;
            }
            if(global)break;
        }
        if(!std::isfinite(mean) || !std::isfinite(contribution))throw std::runtime_error("Переполнение функции качества");
        out.values.push_back(mean); out.contributions.push_back(contribution);
    }
    out.score=0;
    for(double r:out.residuals)out.score=std::hypot(out.score,r);
    if(!std::isfinite(out.score))throw std::runtime_error("Некорректная функция качества");
    return out;
}
OptimizationResult detail::coordinateOptimize(SequentialSystem& s, const Catalog& c, const OptimizationPlan& p,
                            std::function<bool(size_t, size_t, double)> progress) {
    auto errors = p.validate(s);
    if (errors.empty()) errors = s.validate(c);
    if (!errors.empty()) throw std::invalid_argument(errors.front());
    for (auto v : p.variables) {
        double value = variableValue(s, v);
        if (value < v.lower || value > v.upper)
            throw std::invalid_argument("Начальное значение переменной выходит за границы");
    }
    auto best = s;
    applySolves(best, c);
    if (p.refocus) detail::refocus(best, c, p);
    OptimizationResult out;
    out.before = evaluateMerit(best, c, p).score;
    out.after = out.before;
    out.evaluations = 1;
    out.history.push_back(out.after);
    const size_t maximum = 1 + 2 * p.variables.size() * p.iterations;
    auto cancelled = [&] {
        if (progress && !progress(out.evaluations, maximum, out.after)) {
            out.cancelled = true;
            return true;
        }
        return false;
    };
    if (cancelled()) return out;
    double fraction = 1;
    for (size_t pass = 0; pass < p.iterations; ++pass) {
        bool improved = false;
        for (auto v : p.variables) {
            const auto original = best;
            for (double sign : {-1., 1.}) {
                if (cancelled()) return out;
                double next = std::clamp(variableValue(original, v) + sign * v.step * fraction,
                                         v.lower, v.upper);
                if (next == variableValue(original, v)) continue;
                auto trial = original;
                detail::setVariable(trial, v, next);
                ++out.evaluations;
                try {
                    applySolves(trial, c);
                    if (p.refocus) detail::refocus(trial, c, p);
                    double score = evaluateMerit(trial, c, p).score;
                    if (score < out.after) {
                        best = std::move(trial);
                        out.after = score;
                        improved = true;
                    }
                } catch (const std::exception&) {
                    // Invalid geometry and blocked pupils are rejected, never committed.
                }
            }
        }
        out.history.push_back(out.after);
        if (!improved) fraction *= .5;
        if (fraction < 1e-5) break;
    }
    if (cancelled()) return out;
    out.termination = "Координатный поиск завершён";
    s = std::move(best);
    return out;
}
} // namespace optics

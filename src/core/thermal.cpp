#include "optics/thermal.hpp"
#include "optimization_internal.hpp"
#include <limits>
#include <map>
#include <numeric>
#include <set>

namespace optics {
namespace {
struct ThermalGlass {
    std::array<double, 3> dispersionB, dispersionC;
    ThermalGlassProperties properties;
};

// SCHOTT N-BK7 datasheet and TIE-19. Check dispersion to avoid assigning these
// coefficients to custom glasses that happen to use the same project name.
constexpr ThermalGlass bk7{
    {1.03961212, 0.231792344, 1.01046945},
    {0.00600069867, 0.0200179144, 103.560653},
    {{1.86e-6, 1.31e-8, -1.37e-11, 4.34e-7, 6.27e-10, .170, 20}, 7.1}};
constexpr ThermalGlass nf2{
    {1.39757037, 0.159201403, 1.2686543},
    {0.00995906143, 0.0546931752, 119.248346},
    {{4.62e-7, 1.17e-8, -2.35e-11, 7.47e-7, 9.81e-10, .263, 20}, 7.8}};
}

std::optional<ThermalGlassProperties> materialThermalProperties(const Material& material) {
    if (material.data.ignoreExpansion) return std::nullopt;
    if (material.data.thermal || material.data.expansionPpm) {
        if (material.data.thermal && material.data.thermal->hasCoefficients() && material.data.expansionPpm)
            return ThermalGlassProperties{*material.data.thermal, *material.data.expansionPpm};
        return std::nullopt;
    }
    const auto* glass = material.name == "N-BK7" ? &bk7 : material.name == "N-F2" ? &nf2 : nullptr;
    if (glass && !material.dispersion && !material.schottFormula && material.b == glass->dispersionB &&
        material.c == glass->dispersionC && material.indexOffset == 0) return glass->properties;
    return std::nullopt;
}

namespace {
void checkEnvironment(ThermalCondition condition) {
    if (!std::isfinite(condition.temperatureC) ||
        condition.temperatureC < thermalMinimumC || condition.temperatureC > thermalMaximumC)
        throw std::invalid_argument("Температура для расчёта расширения должна быть −30…+70 °C");
    if (!std::isfinite(condition.pressureKPa) || condition.pressureKPa < 0 ||
        condition.pressureKPa > thermalMaximumPressureKPa)
        throw std::invalid_argument("Давление сухого воздуха должно быть 0…120 кПа");
}

double absoluteIndex(const Material& material, const ThermalIndexData& glass, double wave, double temperature) {
    const double n = material.index(wave);
    const double dT = temperature - glass.referenceC;
    double derivative = glass.d0 + dT * (glass.d1 + dT * glass.d2);
    if (glass.e0 != 0 || glass.e1 != 0) {
        const double denominator = wave * wave - std::copysign(glass.lambdaTk * glass.lambdaTk, glass.lambdaTk);
        if (!std::isfinite(denominator) || std::abs(denominator) < 1e-12)
            throw std::invalid_argument("Полюс температурной дисперсии: " + material.name);
        derivative += (glass.e0 + dT * glass.e1) / denominator;
    }
    const double airAtReference = dryAirIndex(wave, {glass.referenceC, thermalReferenceKPa});
    return n * airAtReference + (n * n - 1) / (2 * n) * dT * derivative;
}
}

double dryAirIndex(double wavelength, ThermalCondition condition) {
    checkEnvironment(condition);
    if (!std::isfinite(wavelength) || wavelength < .365 || wavelength > 1.014)
        throw std::invalid_argument("Термооптика поддерживает длины волн 0,365…1,014 мкм");
    // SCHOTT TIE-19, eq. 8–9, with wavelengths in µm and pressure in kPa.
    const double sigma = 1 / (wavelength * wavelength);
    const double standard = 1e-8 * (6432.8 + 2949810 / (146 - sigma) + 25540 / (41 - sigma));
    return 1 + standard * (condition.pressureKPa / thermalReferenceKPa) /
               (1 + .0034785 * (condition.temperatureC - 15));
}

namespace {
void checkAirGap(double airGapPpm) {
    if (!std::isfinite(airGapPpm) || std::abs(airGapPpm) > maximumAirGapPpm)
        throw std::invalid_argument("ТКЛР оправы должен быть в пределах ±200 ppm/K");
}

std::pair<double, double> screenMotionBounds(const SequentialSystem& system, const ThermalStudy& study, bool fit) {
    if (system.surfaces.empty()) throw std::invalid_argument("Нет поверхности перед экраном");
    const double gap = system.surfaces.back().thickness + system.defocus;
    if (!std::isfinite(gap) || gap < 0)
        throw std::invalid_argument("Плоскость изображения должна находиться за последней поверхностью");
    double lower = fit ? study.minimumMotionUmPerK : study.sensorMotionUmPerK;
    double upper = fit ? study.maximumMotionUmPerK : study.sensorMotionUmPerK;
    for (const auto& state : study.states) {
        const double dt = state.environment.temperatureC - thermalReferenceC;
        const double expanded = gap * (1 + study.airGapPpm * 1e-6 * dt);
        if (dt > 0) lower = std::max(lower, -1000 * (expanded / dt));
        if (dt < 0) upper = std::min(upper, -1000 * (expanded / dt));
        if (lower > upper)
            throw std::invalid_argument("Экран пересекает последнюю поверхность в конфигурации «" + state.name + "»");
    }
    return {lower, upper};
}

using ThermalTrace = std::function<void(size_t, size_t, const SequentialSystem&, const Catalog&)>;

std::vector<ThermalFocusSample> focusResolvedAtConditions(const SequentialSystem& nominal, const Catalog& catalog,
    std::span<const ThermalCondition> conditions, double airGapPpm, const ThermalTrace& trace = {}) {
    const auto errors = nominal.validate(catalog);
    if (!errors.empty()) throw std::invalid_argument(errors.front());
    if (hasCoordinates(nominal) || hasAnamorphicSurfaces(nominal) || nominal.signedMirrorSpacing ||
        nominal.virtualImage || nominal.afocalImageSpace ||
        nominal.objectDistance != 0)
        throw std::invalid_argument("Терморасчёт фокуса доступен для центрированных систем с объектом на бесконечности");

    std::map<std::string, ThermalGlassProperties> data;
    std::vector<std::string> gaps;
    std::string current = "AIR";
    for (const auto& surface : nominal.surfaces) {
        if (surface.enabled && (surface.kind == SurfaceKind::Mirror || surface.idealFocalLength != 0))
            throw std::invalid_argument("Терморасчёт фокуса поддерживает преломляющие поверхности и диафрагмы");
        const auto next = !surface.enabled || surface.kind == SurfaceKind::Stop ? current : surface.material;
        if (next != current && current != "AIR" && next != "AIR")
            throw std::invalid_argument("Для склеенных элементов нужна модель совместного расширения");
        if (next != "AIR" && !data.contains(next)) {
            const auto properties = materialThermalProperties(catalog.get(next));
            if (!properties)
                throw std::invalid_argument("Нет полных температурных данных TD и ED для материала " + next);
            if (!std::isfinite(properties->index.referenceC) ||
                properties->index.referenceC < thermalMinimumC || properties->index.referenceC > thermalMaximumC)
                throw std::invalid_argument("Опорная температура материала вне диапазона расчёта: " + next);
            data.emplace(next, *properties);
        }
        gaps.push_back(next);
        current = next;
    }
    if (current != "AIR")
        throw std::invalid_argument("Терморасчёт фокуса требует последнего промежутка в воздухе");

    Catalog spectral;
    spectral.materials = {catalog.get("AIR")};
    for (const auto& entry : data) spectral.materials.push_back(catalog.get(entry.first));
    const size_t bulkEnd = spectral.materials.size();
    if (trace) {
        // Film thickness and film-only dispersion remain at catalog values.
        // A material also used in bulk shares the existing bulk index correction.
        std::set<std::string> filmOnly;
        for (const auto& surface : nominal.surfaces)
            for (const auto& layer : surface.coating.layers)
                if (surface.enabled && layer.material != "AIR" && !data.contains(layer.material))
                    filmOnly.insert(layer.material);
        for (const auto& name : filmOnly) spectral.materials.push_back(catalog.get(name));
    }
    std::vector<ThermalFocusSample> result;
    result.reserve(conditions.size() * nominal.wavelengths.size());
    for (size_t state = 0; state < conditions.size(); ++state) {
        const auto& condition = conditions[state];
        const double temp = condition.temperatureC;
        auto geometry = nominal;
        const double delta = temp - thermalReferenceC, mount = 1 + airGapPpm * 1e-6 * delta;
        const auto thermalScale = [&](const std::string& name) {
            if (name == "AIR") return mount;
            const double factor = 1 + data.at(name).expansionPpm * 1e-6 * delta;
            if (!std::isfinite(factor) || factor <= 0)
                throw std::invalid_argument("Недопустимое тепловое расширение: " + name);
            return factor;
        };
        geometry.defocus *= mount;
        std::string previous = "AIR";
        for (size_t i = 0; i < geometry.surfaces.size(); ++i) {
            auto& surface = geometry.surfaces[i];
            const auto& next = gaps[i];
            const auto& glass = next == "AIR" ? previous : next;
            const double scale = surface.kind == SurfaceKind::Stop ? mount : thermalScale(glass);
            surface.radius *= scale;
            surface.thickness *= thermalScale(next);
            if (trace) {
                surface.semiDiameter *= scale;
                surface.clearRadius *= scale;
                surface.aperture.halfX *= scale;
                surface.aperture.halfY *= scale;
                surface.aperture.obscuration *= scale;
                surface.obscurationInner *= scale;
                surface.obscurationOuter *= scale;
                if (i == geometry.stop && usesPhysicalStop(nominal)) geometry.pupilDiameter *= scale;
                for (size_t j = 0; j < surface.asphere.size(); ++j) {
                    surface.asphere[j] /= std::pow(scale, 3 + 2 * j);
                    surface.oddAsphere[j] /= std::pow(scale, 2 + 2 * j);
                }
            }
            previous = next;
        }
        for (size_t w = 0; w < geometry.wavelengths.size(); ++w) {
            const auto wave = geometry.wavelengths[w];
            const double air = dryAirIndex(wave.um, condition);
            std::vector<ThermalMaterialIndex> indices;
            for (size_t i = 1; i < bulkEnd; ++i) {
                auto& material = spectral.materials[i];
                const auto& original = catalog.get(material.name);
                const double absolute = absoluteIndex(original, data.at(material.name).index, wave.um, temp);
                const double relative = absolute / air;
                material.indexOffset = original.indexOffset + (relative - original.index(wave.um));
                indices.push_back({material.name, absolute, relative});
            }
            const auto first = paraxial(geometry, spectral, wave.um);
            if (!std::isfinite(first.efl) || !std::isfinite(first.bfl))
                throw std::invalid_argument("У системы нет конечного параксиального фокуса");
            result.push_back({temp, wave.um, air, first.efl, first.bfl,
                first.bfl - geometry.surfaces.back().thickness - geometry.defocus, std::move(indices)});
            if (trace && state != 0) trace(state - 1, w, geometry, spectral);
        }
    }
    return result;
}
}

std::vector<ThermalFocusSample> thermalFocus(const SequentialSystem& prescribed, const Catalog& catalog,
    std::span<const double> temperatures, double pressure, double airGapPpm) {
    if (temperatures.empty() || temperatures.size() > maximumThermalStates)
        throw std::invalid_argument("Укажите от 1 до 51 температур");
    checkAirGap(airGapPpm);
    std::vector<ThermalCondition> conditions;
    for (double temperature : temperatures) {
        const ThermalCondition condition{temperature, pressure};
        checkEnvironment(condition);
        conditions.push_back(condition);
    }
    return focusResolvedAtConditions(resolvedSystem(prescribed, catalog), catalog, conditions, airGapPpm);
}

ThermalStudy ThermalStudy::demo() {
    ThermalStudy study;
    study.states = {{"Холод", {0, thermalReferenceKPa}}, {"Опорная", {}},
                    {"Нагрев", {40, thermalReferenceKPa}}};
    return study;
}

void ThermalStudy::validate() const {
    if (states.empty() || states.size() > maximumThermalStates)
        throw std::invalid_argument("Нужно от 1 до 51 температурных конфигураций");
    checkAirGap(airGapPpm);
    const auto validMotion = [](double value) {
        return std::isfinite(value) && std::abs(value) <= maximumSensorMotionUmPerK;
    };
    if (!validMotion(sensorMotionUmPerK) || !validMotion(minimumMotionUmPerK) ||
        !validMotion(maximumMotionUmPerK) || minimumMotionUmPerK > maximumMotionUmPerK)
        throw std::invalid_argument("Перемещение и границы должны быть в пределах ±200 мкм/К. Нижняя граница должна быть не выше верхней.");
    double weightSum = 0;
    for (const auto& state : states) {
        if (state.name.empty() || state.name.size() > 128)
            throw std::invalid_argument("У каждой температурной конфигурации должно быть короткое имя");
        checkEnvironment(state.environment);
        if (!std::isfinite(state.weight) || state.weight <= 0)
            throw std::invalid_argument("Вес температурной конфигурации должен быть больше нуля");
        weightSum += state.weight;
    }
    if (!std::isfinite(weightSum)) throw std::invalid_argument("Сумма температурных весов переполняется");
}

ThermalStudyReport thermalStudyReport(const SequentialSystem& system, const Catalog& catalog,
                                      const ThermalStudy& study, bool fit) {
    study.validate();
    std::vector<ThermalCondition> conditions{{}};
    double stateWeights = 0;
    for (const auto& state : study.states) {
        conditions.push_back(state.environment);
        stateWeights += state.weight;
    }
    const auto geometry = resolvedSystem(system, catalog);
    const auto focus = focusResolvedAtConditions(geometry, catalog, conditions, study.airGapPpm);
    const auto [lower, upper] = screenMotionBounds(geometry, study, fit);
    const size_t waveCount = system.wavelengths.size();
    double wavelengthWeights = 0;
    for (const auto wave : system.wavelengths) wavelengthWeights += wave.weight;

    struct Drift {
        size_t state;
        double wavelength, nominal, actual;
        long double weight;
        double deltaT;
    };
    std::vector<Drift> drift;
    drift.reserve(focus.size() - waveCount);
    long double covariance = 0, temperatureSquare = 0;
    for (size_t i = 0; i < study.states.size(); ++i) {
        const auto& state = study.states[i];
        const double deltaT = state.environment.temperatureC - thermalReferenceC;
        for (size_t w = 0; w < waveCount; ++w) {
            const long double weight = (static_cast<long double>(state.weight) / stateWeights) *
                (static_cast<long double>(system.wavelengths[w].weight) / wavelengthWeights);
            const auto& sample = focus[(i + 1) * waveCount + w];
            const double reference = focus[w].imageOffsetMm * 1000, actual = sample.imageOffsetMm * 1000;
            if (!std::isfinite(reference) || !std::isfinite(actual))
                throw std::invalid_argument("Температурное смещение фокуса вышло за численный диапазон");
            drift.push_back({i, sample.wavelengthUm, reference, actual, weight, deltaT});
            covariance += weight * deltaT * (actual - reference);
            temperatureSquare += weight * deltaT * deltaT;
        }
    }
    ThermalStudyReport report{};
    report.beforeMotionUmPerK = report.afterMotionUmPerK = study.sensorMotionUmPerK;
    if (fit) {
        if (temperatureSquare <= 0)
            throw std::invalid_argument("Для подбора добавьте конфигурацию с температурой, отличной от 20 °C");
        const long double optimum = covariance / temperatureSquare;
        report.afterMotionUmPerK = double(std::clamp(optimum,
            static_cast<long double>(lower), static_cast<long double>(upper)));
        report.limited = optimum < lower || optimum > upper;
    }
    long double beforeSquare = 0, afterSquare = 0;
    for (const auto& row : drift) {
        const double before = row.actual - report.beforeMotionUmPerK * row.deltaT;
        const double after = row.actual - report.afterMotionUmPerK * row.deltaT;
        const long double beforeError = before - row.nominal, afterError = after - row.nominal;
        beforeSquare += row.weight * beforeError * beforeError;
        afterSquare += row.weight * afterError * afterError;
        report.beforeMaxUm = std::max(report.beforeMaxUm, double(std::abs(beforeError)));
        report.afterMaxUm = std::max(report.afterMaxUm, double(std::abs(afterError)));
        report.samples.push_back({row.state, row.wavelength, row.nominal, before, after});
    }
    report.beforeRmsUm = double(std::sqrt(beforeSquare));
    report.afterRmsUm = double(std::sqrt(afterSquare));
    if (!std::isfinite(report.beforeRmsUm) || !std::isfinite(report.afterRmsUm) ||
        !std::isfinite(report.beforeMaxUm) || !std::isfinite(report.afterMaxUm) ||
        !std::isfinite(report.afterMotionUmPerK))
        throw std::invalid_argument("Температурное смещение фокуса вышло за численный диапазон");
    return report;
}

bool thermalGeometryVariable(VariableParameter parameter) {
    return parameter == VariableParameter::Radius || parameter == VariableParameter::Thickness ||
           parameter == VariableParameter::Defocus;
}

ThermalGeometryPlan defaultThermalGeometryPlan(const SequentialSystem& system, const Catalog& catalog,
                                               const ThermalStudy& study) {
    const auto nominal = thermalFocus(system, catalog, std::array{thermalReferenceC}, thermalReferenceKPa,
                                      study.airGapPpm);
    return {defaultOptimization(system, catalog).variables,
        std::max(.1, .01 * std::abs(nominal.at(system.primary).eflMm))};
}

namespace {
struct GeometryEvaluation {
    ThermalGeometryMetrics metrics;
    std::vector<double> offsetsUm;
    std::vector<double> fieldRmsUm, fieldSurvival;
};

// Combine each chromatic centroid and variance before measuring the full spot.
struct ThermalSpot {
    Vec3 mean;
    double power = 0, moment = 0, survival = 1;

    void add(const Spot& spot, double spectralWeight) {
        const double samplePower = std::accumulate(spot.samples.begin(), spot.samples.end(), 0.,
            [](double sum, const SpotSample& ray) { return sum + ray.power; });
        if (spot.traceFailed() || !std::isfinite(spot.rms) || !std::isfinite(samplePower) || samplePower <= 0)
            throw std::invalid_argument("Не удалось построить температурное пятно");
        survival = std::min(survival, double(spot.samples.size()) / spot.launched);
        const double flux = samplePower * spectralWeight;
        if (flux == 0) return;
        const Vec3 delta = spot.centroid - mean;
        const double weight = flux / (power + flux);
        moment += flux * (spot.rms * spot.rms + (1 - weight) * delta.norm2());
        mean = mean + delta * weight;
        power += flux;
    }
};

GeometryEvaluation evaluateThermalGeometry(const SequentialSystem& system,
    std::span<const ThermalCondition> conditions, const Catalog& catalog, const ThermalStudy& study,
    const ThermalGeometryPlan& plan, bool fit, double targetEfl, const std::vector<Field>& angles,
    const std::function<bool()>& cancelled) {
    GeometryEvaluation result;
    const auto [lower, upper] = screenMotionBounds(system, study, fit);
    std::vector<ThermalSpot> spots;
    ThermalTrace trace;
    if (plan.objective == ThermalGeometryObjective::SpotRms) {
        const auto strongest = std::max_element(system.wavelengths.begin(), system.wavelengths.end(),
            [](auto a, auto b) { return a.weight < b.weight; });
        const double maxWeight = strongest == system.wavelengths.end() ? 1 : strongest->weight;
        spots.resize(study.states.size() * angles.size());
        trace = [&, maxWeight](size_t state, size_t wave, const SequentialSystem& geometry, const Catalog& spectral) {
            auto mono = geometry;
            mono.fields = angles;
            mono.fieldType = FieldType::Angle;
            mono.wavelengths = {{geometry.wavelengths[wave].um, 1}};
            mono.primary = 0;
            mono.pupilGrid = plan.pupilGrid;
            const double dt = study.states[state].environment.temperatureC - thermalReferenceC;
            mono.defocus += study.sensorMotionUmPerK * dt / 1000;
            const auto monochromatic = fieldSpots(mono, spectral, cancelled);
            if (monochromatic.empty()) throw detail::SearchCancelled{};
            for (size_t f = 0; f < angles.size(); ++f) {
                auto& spot = spots[state * angles.size() + f];
                spot.add(monochromatic[f], geometry.wavelengths[wave].weight / maxWeight);
                if (spot.survival < plan.minimumSurvival)
                    throw std::invalid_argument("Слишком мало лучей достигает экрана в конфигурации «" +
                        study.states[state].name + "», поле " + std::to_string(f + 1));
            }
        };
    }
    const auto rows = focusResolvedAtConditions(system, catalog, conditions, study.airGapPpm, trace);
    const size_t waves = system.wavelengths.size();
    auto& metrics = result.metrics;
    metrics.nominalEflMm = rows.at(system.primary).eflMm;
    const double target = std::isfinite(targetEfl) ? targetEfl : metrics.nominalEflMm;
    if (std::abs(metrics.nominalEflMm - target) > plan.eflToleranceMm)
        throw std::invalid_argument("Опорное ЭФР вышло за заданный допуск");
    double sumStates = 0, sumWaves = 0;
    for (const auto& state : study.states) sumStates += state.weight;
    for (const auto& wave : system.wavelengths) sumWaves += wave.weight;
    auto weight = [&](size_t state, size_t wave) {
        return (static_cast<long double>(study.states[state].weight) / sumStates) *
               (static_cast<long double>(system.wavelengths[wave].weight) / sumWaves);
    };
    long double covariance = 0, temperatureSquare = 0;
    for (size_t i = 0; i < study.states.size(); ++i) {
        const auto efl = rows[(i + 1) * waves + system.primary].eflMm;
        if (std::abs(efl - target) > plan.eflToleranceMm)
            throw std::invalid_argument("ЭФР вышло за допуск в конфигурации «" + study.states[i].name + "»");
        metrics.primaryEflByStateMm.push_back(efl);
        const double dt = study.states[i].environment.temperatureC - thermalReferenceC;
        if (fit) {
            for (size_t w = 0; w < waves; ++w)
                covariance += weight(i, w) * dt * (1000 * rows[(i + 1) * waves + w].imageOffsetMm);
            temperatureSquare += (static_cast<long double>(study.states[i].weight) / sumStates) * dt * dt;
        }
    }
    metrics.sensorMotionUmPerK = std::clamp(study.sensorMotionUmPerK, lower, upper);
    if (fit && temperatureSquare > 0)
        metrics.sensorMotionUmPerK = double(std::clamp(covariance / temperatureSquare,
            static_cast<long double>(lower), static_cast<long double>(upper)));
    long double square = 0;
    for (size_t i = 0; i < study.states.size(); ++i) {
        const double dt = study.states[i].environment.temperatureC - thermalReferenceC;
        for (size_t w = 0; w < waves; ++w) {
            const double offset = 1000 * rows[(i + 1) * waves + w].imageOffsetMm -
                                  metrics.sensorMotionUmPerK * dt;
            square += weight(i, w) * offset * offset;
            metrics.maxFocusUm = std::max(metrics.maxFocusUm, std::abs(offset));
            result.offsetsUm.push_back(offset);
        }
    }
    metrics.rmsFocusUm = double(std::sqrt(square));
    if (!std::isfinite(metrics.rmsFocusUm))
        throw std::invalid_argument("Ошибка фокуса вышла за численный диапазон");
    if (!spots.empty()) {
        double sumFields = 0;
        for (const auto& field : angles) sumFields += field.weight;
        if (!std::isfinite(sumFields) || sumFields <= 0)
            throw std::invalid_argument("Некорректная сумма весов полей");
        long double squareSpot = 0;
        for (size_t i = 0; i < spots.size(); ++i) {
            const auto& spot = spots[i];
            const double rms = 1000 * std::sqrt(spot.moment / spot.power);
            if (!std::isfinite(rms)) throw std::invalid_argument("Размер пятна вышел за численный диапазон");
            result.fieldRmsUm.push_back(rms);
            result.fieldSurvival.push_back(spot.survival);
            const double fieldWeight = angles[i % angles.size()].weight / sumFields;
            const double stateWeight = study.states[i / angles.size()].weight / sumStates;
            squareSpot += static_cast<long double>(rms) * rms * fieldWeight * stateWeight;
        }
        metrics.rmsSpotUm = double(std::sqrt(squareSpot));
    }
    return result;
}
}

ThermalGeometryResult optimizeThermalGeometry(SequentialSystem& system, const Catalog& catalog,
    ThermalStudy& study, const ThermalGeometryPlan& plan,
    std::function<bool(size_t, size_t, double)> progress) {
    study.validate();
    const bool spots = plan.objective == ThermalGeometryObjective::SpotRms;
    if (spots && (plan.pupilGrid < 3 || plan.pupilGrid > 65 ||
        !std::isfinite(plan.minimumSurvival) || plan.minimumSurvival < 0 || plan.minimumSurvival > 1))
        throw std::invalid_argument("Для пятна нужна сетка 3…65 и доля прошедших лучей от 0 до 1");
    if (!std::isfinite(plan.eflToleranceMm) || plan.eflToleranceMm <= 0)
        throw std::invalid_argument("Допуск ЭФР должен быть больше нуля");
    if (plan.fitSensorMotion &&
        (study.sensorMotionUmPerK < study.minimumMotionUmPerK || study.sensorMotionUmPerK > study.maximumMotionUmPerK))
        throw std::invalid_argument("Исходное перемещение экрана вне границ подбора");
    OptimizationPlan rangesOnly;
    rangesOnly.variables = plan.variables;
    rangesOnly.iterations = plan.iterations;
    rangesOnly.operands = {MeritOperand{}};
    const auto validation = rangesOnly.validate(system);
    if (!validation.empty()) throw std::invalid_argument(validation.front());
    for (const auto& v : plan.variables) {
        if (!thermalGeometryVariable(v.parameter))
            throw std::invalid_argument("Термооптимизация поддерживает радиус, толщину и дефокус");
        if (v.parameter == VariableParameter::Radius &&
            (system.surfaces[v.surface].kind != SurfaceKind::Refract || (v.lower <= 0 && v.upper >= 0)))
            throw std::invalid_argument("Радиус преломляющей поверхности должен сохранять знак");
    }
    const auto resolved = resolvedSystem(system, catalog);
    const auto aperture = clearSemiDiameters(resolved);
    std::vector<ThermalCondition> conditions{{}};
    for (const auto& state : study.states) conditions.push_back(state.environment);
    std::vector<Field> angles;
    if (spots)
        for (const auto& field : resolved.fields) angles.push_back(angularField(resolved, catalog, field));
    size_t progressDone = 0, progressTotal = 0;
    double progressScore = 0;
    const auto onProgress = [&](size_t done, size_t total, double score) {
        progressDone = done;
        progressTotal = total;
        progressScore = score;
        return !progress || progress(done, total, score);
    };
    const auto cancelled = [&] { return progress && !progress(progressDone, progressTotal, progressScore); };
    ThermalGeometryResult result;
    GeometryEvaluation before;
    try {
        before = evaluateThermalGeometry(resolved, conditions, catalog, study,
            plan, false, std::numeric_limits<double>::quiet_NaN(), angles, cancelled);
    } catch (const detail::SearchCancelled&) {
        result.search.cancelled = true;
        result.search.termination = "Остановлено пользователем";
        return result;
    }
    const double target = before.metrics.nominalEflMm;

    auto build = [&](const std::vector<double>& values) {
        auto trial = system;
        for (size_t i = 0; i < plan.variables.size(); ++i)
            detail::setVariable(trial, plan.variables[i], values[i]);
        return trial;
    };
    std::vector<detail::SearchRange> ranges;
    std::vector<double> start;
    for (const auto& variable : plan.variables) {
        ranges.push_back({variable.lower, variable.upper, variable.step});
        start.push_back(variableValue(resolved, variable));
    }
    const bool variableMotion = spots && plan.fitSensorMotion && study.minimumMotionUmPerK < study.maximumMotionUmPerK &&
        std::any_of(study.states.begin(), study.states.end(), [](const auto& state) {
            return state.environment.temperatureC != thermalReferenceC;
        });
    if (variableMotion) {
        const double width = study.maximumMotionUmPerK - study.minimumMotionUmPerK;
        ranges.push_back({study.minimumMotionUmPerK, study.maximumMotionUmPerK, width / 8});
        start.push_back(study.sensorMotionUmPerK);
    }
    auto evaluate = [&](const SequentialSystem& trial, const std::vector<double>& values, bool watch) {
        const auto geometry = resolvedSystem(trial, catalog);
        const auto clear = clearSemiDiameters(geometry);
        for (size_t i = 0; i < clear.size(); ++i)
            if (resolved.surfaces[i].clipSemiDiameter && clear[i] + 1e-8 < aperture[i])
                throw std::invalid_argument("Изменение геометрии уменьшает исходный просвет");
        auto candidate = study;
        if (variableMotion) candidate.sensorMotionUmPerK = values.back();
        return evaluateThermalGeometry(geometry, conditions, catalog, candidate, plan, plan.fitSensorMotion && !spots,
            target, angles, watch ? std::function<bool()>(cancelled) : std::function<bool()>([] { return false; }));
    };
    const auto score = [](const GeometryEvaluation& value) {
        return value.metrics.rmsSpotUm.value_or(value.metrics.rmsFocusUm);
    };
    auto found = detail::boundedCoordinateSearch(std::move(start), ranges, plan.iterations,
        [&](const auto& values) { return score(evaluate(build(values), values, true)); }, onProgress);
    result.search = std::move(found.result);
    result.before = result.after = before.metrics;
    if (result.search.cancelled) return result;
    auto best = build(found.x);
    const auto after = evaluate(best, found.x, false);
    applySolves(best, catalog);
    result.after = after.metrics;
    if (result.search.before != score(before))
        result.search.history.insert(result.search.history.begin(), score(before));
    result.search.before = score(before);
    const size_t waves = system.wavelengths.size();
    for (size_t i = 0; i < before.offsetsUm.size(); ++i)
        result.samples.push_back({i / waves, system.wavelengths[i % waves].um,
                                  before.offsetsUm[i], after.offsetsUm[i]});
    for (size_t i = 0; i < before.fieldRmsUm.size(); ++i)
        result.fieldSamples.push_back({i / angles.size(), i % angles.size(), before.fieldRmsUm[i],
            after.fieldRmsUm[i], before.fieldSurvival[i], after.fieldSurvival[i]});
    system = std::move(best);
    study.sensorMotionUmPerK = after.metrics.sensorMotionUmPerK;
    return result;
}
}

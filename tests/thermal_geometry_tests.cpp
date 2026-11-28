#include "optics/thermal.hpp"
#include <stdexcept>

using namespace optics;

size_t thermalGeometryChecks() {
    size_t count = 0;
    const auto check = [&](bool passed, const char* name) {
        ++count;
        if (!passed) throw std::runtime_error(name);
    };
    const auto close = [&](double actual, double expected, double tolerance, const char* name) {
        check(std::isfinite(actual) && std::abs(actual - expected) < tolerance, name);
    };
    const Catalog catalog;
    const auto nominal = SequentialSystem::demo();
    ThermalStudy study;
    study.states = {{"Cold", {-10, 104}, 2}, {"Hot", {55, 95}, 3}};
    study.airGapPpm = 23;
    double numerator = 0, denominator = 0;
    for (const auto& state : study.states) {
        const auto focus = thermalFocus(nominal, catalog, std::array{state.environment.temperatureC},
                                         state.environment.pressureKPa, study.airGapPpm);
        const double factor = 1 + study.airGapPpm * 1e-6 * (state.environment.temperatureC - 20);
        for (size_t w = 0; w < focus.size(); ++w) {
            const double weight = state.weight * nominal.wavelengths[w].weight;
            numerator += weight * factor * focus[w].imageOffsetMm;
            denominator += weight * factor * factor;
        }
    }
    ThermalGeometryPlan focusPlan;
    focusPlan.variables = {{VariableParameter::Defocus, 0, -2, 2, .1}};
    focusPlan.eflToleranceMm = .5;
    focusPlan.iterations = 64;
    focusPlan.fitSensorMotion = false;
    auto refocused = nominal;
    const auto focusOnly = optimizeThermalGeometry(refocused, catalog, study, focusPlan);
    close(refocused.defocus, numerator / denominator, 2e-7, "Defocus matches independent thermal weighted fit");
    check(focusOnly.after.rmsFocusUm < focusOnly.before.rmsFocusUm,
          "Thermal focus objective improves in a defocus-only study");
    close(study.sensorMotionUmPerK, 0, 1e-15, "Fixed sensor motion is preserved");

    auto settings = ThermalStudy::demo();
    auto optimized = nominal;
    ThermalGeometryPlan joint{{{VariableParameter::Radius, 0, 40, 60, 1},
                               {VariableParameter::Thickness, 0, 4, 7, .1}}, .5, 30, true};
    const auto result = optimizeThermalGeometry(optimized, catalog, settings, joint);
    check(optimized.surfaces[0].radius != nominal.surfaces[0].radius &&
          optimized.surfaces[0].thickness != nominal.surfaces[0].thickness &&
          optimized.defocus == nominal.defocus, "Joint search changes only the allowed geometry");
    check(result.after.rmsFocusUm < .9 * result.before.rmsFocusUm && result.search.evaluations > 2,
          "Shared geometry improves weighted focus error across the temperature states");
    check(result.after.sensorMotionUmPerK == settings.sensorMotionUmPerK &&
          std::abs(settings.sensorMotionUmPerK) > .001, "Sensor coefficient is fitted with the geometry");
    check(std::abs(result.after.nominalEflMm - result.before.nominalEflMm) <= joint.eflToleranceMm,
          "Reference EFL is within the allowed interval");
    const auto originalClear = clearSemiDiameters(nominal), finalClear = clearSemiDiameters(optimized);
    for (size_t i = 0; i < finalClear.size(); ++i)
        check(finalClear[i] + 1e-8 >= originalClear[i], "Optimization does not shrink original nominal aperture");
    double squared = 0, weights = 0;
    for (size_t i = 0; i < settings.states.size(); ++i) {
        const auto& state = settings.states[i];
        const auto focus = thermalFocus(optimized, catalog, std::array{state.environment.temperatureC},
                                         state.environment.pressureKPa, settings.airGapPpm);
        check(std::abs(focus[optimized.primary].eflMm - result.before.nominalEflMm) <= joint.eflToleranceMm,
              "EFL constraint holds in every requested state");
        for (size_t w = 0; w < focus.size(); ++w) {
            const double offset = 1000 * focus[w].imageOffsetMm -
                settings.sensorMotionUmPerK * (state.environment.temperatureC - 20);
            close(result.samples[i * focus.size() + w].afterFocusUm, offset, 1e-9,
                  "Report explicitly includes sensor motion and wavelength-specific offset");
            const double weight = state.weight * optimized.wavelengths[w].weight;
            squared += weight * offset * offset;
            weights += weight;
        }
    }
    close(result.after.rmsFocusUm, std::sqrt(squared / weights), 1e-10, "Retest optimized prescription independently");
    for (size_t i = 1; i < result.search.history.size(); ++i)
        check(result.search.history[i] <= result.search.history[i-1] + 1e-12, "Thermal objective decreases monotonically");

    auto cancelled = nominal;
    auto cancelStudy = ThermalStudy::demo();
    int calls = 0;
    const auto outcome = optimizeThermalGeometry(cancelled, catalog, cancelStudy, joint,
        [&](size_t, size_t, double) { return ++calls < 5; });
    check(outcome.search.cancelled && cancelled.surfaces[0].radius == nominal.surfaces[0].radius &&
          cancelled.surfaces[0].thickness == nominal.surfaces[0].thickness && cancelStudy.sensorMotionUmPerK == 0,
          "Cancellation prevents partial geometry and compensator changes");
    auto impossible = joint;
    impossible.eflToleranceMm = 1e-12;
    bool rejected = false;
    try { optimizeThermalGeometry(cancelled, catalog, cancelStudy, impossible); }
    catch (const std::invalid_argument&) { rejected = true; }
    check(rejected && cancelled.surfaces[0].radius == nominal.surfaces[0].radius,
          "Baseline outside the EFL envelope is rejected transactionally");
    return count;
}

#include "optics/thermal.hpp"
#include <numeric>
#include <stdexcept>

using namespace optics;

size_t thermalStudyChecks() {
    size_t count = 0;
    auto check = [&](bool passed, const char* name) {
        ++count;
        if (!passed) throw std::runtime_error(name);
    };
    auto close = [&](double value, double reference, double tolerance, const char* name) {
        check(std::isfinite(value) && std::abs(value - reference) <= tolerance, name);
    };
    const Catalog catalog;
    auto system = SequentialSystem::demo();
    system.wavelengths[0].weight = .4;
    system.wavelengths[1].weight = 2.1;
    ThermalStudy study;
    study.states = {{"Cold", {-10, 105}, 2}, {"Pressure change only", {20, 90}, 1},
                    {"Hot", {60, 85}, 3}};
    study.airGapPpm = 23;
    study.sensorMotionUmPerK = .25;
    const auto baseline = thermalFocus(system, catalog, std::array{20.}, thermalReferenceKPa, study.airGapPpm);
    const auto report = thermalStudyReport(system, catalog, study, true);
    check(report.samples.size() == study.states.size() * system.wavelengths.size(),
          "Thermal states include all wavelengths");
    double xy = 0, xx = 0, weightSum = 0, beforeSquare = 0, afterSquare = 0;
    double beforeMax = 0, afterMax = 0;
    for (size_t i = 0; i < study.states.size(); ++i) {
        const auto& state = study.states[i];
        const double temp = state.environment.temperatureC;
        const auto actual = thermalFocus(system, catalog, std::array{temp},
                                         state.environment.pressureKPa, study.airGapPpm);
        for (size_t w = 0; w < system.wavelengths.size(); ++w) {
            const double weight = state.weight * system.wavelengths[w].weight;
            const double deltaT = temp - 20;
            const double target = (actual[w].imageOffsetMm - baseline[w].imageOffsetMm) * 1000;
            xy += weight * deltaT * target;
            xx += weight * deltaT * deltaT;
            weightSum += weight;
            const auto& row = report.samples[i * system.wavelengths.size() + w];
            close(row.referenceOffsetUm, baseline[w].imageOffsetMm * 1000, 1e-10,
                  "Thermal fit uses a separate reference offset at each wavelength");
            close(row.beforeOffsetUm, actual[w].imageOffsetMm * 1000 -
                  study.sensorMotionUmPerK * deltaT, 1e-10, "Existing sensor motion is included");
            close(row.afterOffsetUm - row.beforeOffsetUm,
                  (study.sensorMotionUmPerK - report.afterMotionUmPerK) * deltaT,
                  1e-10, "Additional motion has the correct sign and is relative to 20 C");
            const double before = row.beforeOffsetUm - row.referenceOffsetUm;
            const double after = row.afterOffsetUm - row.referenceOffsetUm;
            beforeSquare += weight * before * before;
            afterSquare += weight * after * after;
            beforeMax = std::max(beforeMax, std::abs(before));
            afterMax = std::max(afterMax, std::abs(after));
        }
    }
    close(report.afterMotionUmPerK, xy / xx, 1e-12, "Independent weighted least-squares slope");
    close(report.beforeRmsUm, std::sqrt(beforeSquare / weightSum), 1e-12, "Before weighted drift RMS");
    close(report.afterRmsUm, std::sqrt(afterSquare / weightSum), 1e-12, "After weighted drift RMS");
    close(report.beforeMaxUm, beforeMax, 1e-12, "Before maximum drift");
    close(report.afterMaxUm, afterMax, 1e-12, "After maximum drift");
    check(report.afterRmsUm < report.beforeRmsUm && !report.limited, "Feasible fit improves drift");
    check(std::abs(report.samples[3].afterOffsetUm - report.samples[3].referenceOffsetUm) > .1,
          "A pressure-induced drift at 20 C is visible and cannot be compensated by temperature");

    study.minimumMotionUmPerK = study.maximumMotionUmPerK = 0;
    const auto limited = thermalStudyReport(system, catalog, study, true);
    check(limited.limited && limited.afterMotionUmPerK == 0, "Fixed bound is enforced");
    study.states = {{"Pressure change only", {20, 90}}};
    const auto unchanged = thermalStudyReport(system, catalog, study, false);
    close(unchanged.beforeRmsUm, unchanged.afterRmsUm, 1e-12, "Report-only preserves compensation");
    bool rejected = false;
    try { thermalStudyReport(system, catalog, study, true); }
    catch (const std::invalid_argument&) { rejected = true; }
    check(rejected, "A temperature sweep is required to identify the compensator");
    return count;
}

#pragma once
#include "model.hpp"

namespace optics {
inline constexpr double thermalReferenceC = 20;
inline constexpr double thermalReferenceKPa = 101.325;
inline constexpr double thermalMinimumC = -30, thermalMaximumC = 70;
inline constexpr double thermalMaximumPressureKPa = 120;
inline constexpr double maximumAirGapPpm = 200, maximumSensorMotionUmPerK = 200;
inline constexpr size_t maximumThermalStates = 51;

struct ThermalCondition {
    double temperatureC = thermalReferenceC, pressureKPa = thermalReferenceKPa;
};
struct ThermalGlassProperties {
    ThermalIndexData index;
    double expansionPpm;
};
std::optional<ThermalGlassProperties> materialThermalProperties(const Material&);
struct ThermalMaterialIndex {
    std::string material;
    double absolute, relative;
};
struct ThermalFocusSample {
    double temperatureC, wavelengthUm, airIndex;
    double eflMm, bflMm, imageOffsetMm; // positive offset means focus lies beyond image plane
    std::vector<ThermalMaterialIndex> glassIndices;
};

struct ThermalState {
    std::string name;
    ThermalCondition environment;
    double weight = 1;
};
struct ThermalStudy {
    std::vector<ThermalState> states;
    double airGapPpm = 0;
    double sensorMotionUmPerK = 0; // additional motion relative to the expanded prescription
    double minimumMotionUmPerK = -20, maximumMotionUmPerK = 20;
    void validate() const;
    static ThermalStudy demo();
};
struct ThermalStudySample {
    size_t state;
    double wavelengthUm;
    double referenceOffsetUm, beforeOffsetUm, afterOffsetUm;
};
struct ThermalStudyReport {
    std::vector<ThermalStudySample> samples;
    double beforeMotionUmPerK, afterMotionUmPerK;
    double beforeRmsUm, afterRmsUm, beforeMaxUm, afterMaxUm;
    bool limited;
};
enum class ThermalGeometryObjective { ParaxialFocus, SpotRms };
struct ThermalGeometryPlan {
    std::vector<OptimizationVariable> variables;
    double eflToleranceMm = 0; // absolute allowed change from starting nominal primary EFL
    size_t iterations = 30;
    bool fitSensorMotion = true;
    ThermalGeometryObjective objective = ThermalGeometryObjective::ParaxialFocus;
    int pupilGrid = 9;
    double minimumSurvival = .85;
};
struct ThermalGeometryMetrics {
    double nominalEflMm = 0, rmsFocusUm = 0, maxFocusUm = 0, sensorMotionUmPerK = 0;
    std::vector<double> primaryEflByStateMm;
    std::optional<double> rmsSpotUm;
};
struct ThermalGeometrySample {
    size_t state;
    double wavelengthUm, beforeFocusUm, afterFocusUm;
};
struct ThermalGeometryFieldSample {
    size_t state, field;
    double beforeRmsUm, afterRmsUm, beforeSurvival, afterSurvival;
};
struct ThermalGeometryResult {
    OptimizationResult search;
    ThermalGeometryMetrics before, after;
    std::vector<ThermalGeometrySample> samples;
    std::vector<ThermalGeometryFieldSample> fieldSamples;
};
bool thermalGeometryVariable(VariableParameter);
ThermalGeometryPlan defaultThermalGeometryPlan(const SequentialSystem&, const Catalog&, const ThermalStudy&);
// Optimize the physical nominal prescription; all states scale that same geometry.
// Cancellation and errors leave both inputs unchanged.
ThermalGeometryResult optimizeThermalGeometry(SequentialSystem&, const Catalog&, ThermalStudy&,
    const ThermalGeometryPlan&, std::function<bool(size_t, size_t, double)> progress = {});

double dryAirIndex(double wavelengthUm, ThermalCondition);
// Centered refractors in dry air at uniform temperature. Geometry is specified
// at the reference conditions. airGapPpm is the axial expansion of the mounts.
std::vector<ThermalFocusSample> thermalFocus(const SequentialSystem&, const Catalog&,
    std::span<const double> temperaturesC, double pressureKPa, double airGapPpm);
// Drift is measured against each wavelength's focus offset at the reference conditions.
// Fitting selects the bounded least-squares sensor motion without modifying the prescription.
ThermalStudyReport thermalStudyReport(const SequentialSystem&, const Catalog&,
                                     const ThermalStudy&, bool fit);
}

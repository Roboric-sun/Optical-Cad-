#pragma once
#include "optics/model.hpp"

namespace optics {
// Geometry belongs to one resolved prescription; keep it local to the analysis.
struct PreparedTrace {
    const SequentialSystem& system;
    const Catalog& catalog;
    SequentialFrames frames;
    std::vector<double> clear;
    bool local, physicalStop, trackPolarization;
    double launchZ = -30;
    Vec3 entrancePlane, paraxialStopRadius, realStopRadius;
    PreparedTrace(const SequentialSystem&, const Catalog&, bool apertures = true);
    Ray launch(Field angular, double wavelength, double px, double py) const;
    RayTrace trace(Ray, bool image = true, size_t through = SIZE_MAX, bool aperture = true) const;
    Ray aim(Field angular, double wavelength, double px, double py) const;
};
} // namespace optics

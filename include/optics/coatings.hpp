#pragma once
#include "math.hpp"
#include <complex>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace optics {
inline constexpr size_t maximumFilmLayers = 32;

struct FilmLayer {
    std::string material;
    double thicknessNm = 0, extinction = 0; // passive n + iκ
};
struct LinearPolarizer {
    double angleDegrees = 0, leakage = 0; // local X toward Y, perpendicular power transmission
};
struct OpticalLayer {
    std::complex<double> index;
    double thicknessNm;
};
struct JonesDiagonal {
    std::complex<double> s, p; // power-normalized electric field amplitudes
};
struct FilmResponse {
    JonesDiagonal reflected, transmitted;
};
// Angle supplied as cosine in the incident medium, with transparent outer media.
FilmResponse filmResponse(double incidentIndex, double exitIndex, double cosine,
                          double wavelengthUm, std::span<const OpticalLayer> layers = {});

struct Polarization {
    Vec3 axis; // reference s axis, with p = direction × s
    Vec3 stokes; // normalized Q, U, V, with U + iV proportional to E_s conj(E_p)
};
bool validStokes(Vec3 stokes);
Vec3 transverseAxis(Vec3 direction, Vec3 preferred);
Vec3 incidenceAxis(Vec3 direction, Vec3 normal, Vec3 fallback);
struct PolarizedPower {
    double fraction;
    Polarization state;
};
PolarizedPower applyJones(const std::optional<Polarization>&, Vec3 incidentDirection,
                          Vec3 incidentAxis, JonesDiagonal);
PolarizedPower applyPolarizer(const LinearPolarizer&, const std::optional<Polarization>&,
                              Vec3 incidentDirection, Vec3 localX, Vec3 localY);
}

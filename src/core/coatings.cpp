#include "optics/model.hpp"
#include <array>

namespace optics {
namespace {
using Complex = std::complex<double>;

struct Medium {
    Complex index, longitudinal;
    double opticalLength; // 2π d/λ
};

std::pair<Complex, Complex> coefficients(std::span<const Medium> media, bool p) {
    auto admittance = [p](const Medium& m) {
        return p ? m.longitudinal / (m.index * m.index) : m.longitudinal;
    };
    const double front = admittance(media.front()).real();
    const Complex back = admittance(media.back());
    Complex field = 1, conjugateField = back, propagation = 1;
    for (size_t j = media.size() - 2; j > 0; --j) {
        const auto& medium = media[j];
        const Complex q = medium.longitudinal, phase = medium.opticalLength * q;
        const Complex z = std::exp(Complex(0, 1) * phase);
        const Complex cosine = (1.0 + z * z) / 2.0;
        // Each matrix is scaled by exp(i phase), so no term grows in an
        // absorbing layer. The series also gives the exact limit at q=0.
        const Complex sineOverQ = std::abs(phase) < 1e-4 ?
            Complex(0, -1) * z * medium.opticalLength * (1.0 - phase * phase / 6.0) :
            (1.0 - z * z) / (2.0 * q);
        const Complex factor = p ? medium.index * medium.index : 1.0;
        const Complex nextField = cosine * field + sineOverQ * factor * conjugateField;
        const Complex nextConjugate = sineOverQ * q * q / factor * field + cosine * conjugateField;
        const double scale = std::max(std::abs(nextField), std::abs(nextConjugate));
        if (!std::isfinite(scale) || scale == 0)
            throw std::runtime_error("Не удалось вычислить оптическую матрицу слоя");
        field = nextField / scale;
        conjugateField = nextConjugate / scale;
        propagation *= z / scale;
    }
    const Complex denominator = front * field + conjugateField;
    Complex reflected = (front * field - conjugateField) / denominator;
    Complex transmitted = 2.0 * std::sqrt(front * std::max(0., back.real())) * propagation / denominator;
    const double energy = std::norm(reflected) + std::norm(transmitted);
    if (!std::isfinite(energy) || energy > 1.00001)
        throw std::runtime_error("Не удалось вычислить баланс энергии покрытия");
    if (energy > 1) {
        reflected /= std::sqrt(energy);
        transmitted /= std::sqrt(energy);
    }
    return {reflected, transmitted};
}
}

FilmResponse filmResponse(double n0, double ns, double cosine, double wavelength,
                          std::span<const OpticalLayer> layers) {
    if (!std::isfinite(n0) || !std::isfinite(ns) || n0 <= 0 || ns <= 0 ||
        !std::isfinite(cosine) || cosine < 0 || cosine > 1 + 1e-12 ||
        !std::isfinite(wavelength) || wavelength <= 0 || layers.size() > maximumFilmLayers)
        throw std::invalid_argument("Недопустимые параметры покрытия");
    cosine = std::clamp(cosine, 1e-10, 1.);
    const double tangentSquared = n0 * n0 * (1 - cosine * cosine);
    std::array<Medium, maximumFilmLayers + 2> media;
    media[0] = {n0, n0 * cosine, 0};
    for (size_t i = 0; i < layers.size(); ++i) {
        const auto& layer = layers[i];
        if (!std::isfinite(layer.index.real()) || layer.index.real() <= 0 ||
            !std::isfinite(layer.index.imag()) || layer.index.imag() < 0 ||
            !std::isfinite(layer.thicknessNm) || layer.thicknessNm <= 0)
            throw std::invalid_argument("Недопустимый оптический слой");
        const auto q = std::sqrt(layer.index * layer.index - tangentSquared);
        media[i + 1] = {layer.index, q, 2 * pi * layer.thicknessNm / (1000 * wavelength)};
    }
    const double exitSquared = ns == n0 ? ns * ns * cosine * cosine : ns * ns - tangentSquared;
    media[layers.size() + 1] = {ns, std::sqrt(Complex(exitSquared, 0)), 0};
    const std::span stack(media.data(), layers.size() + 2);
    auto [rs, ts] = coefficients(stack, false);
    auto [rp, tp] = coefficients(stack, true);
    return {{rs, rp}, {ts, tp}};
}

bool validStokes(Vec3 stokes) {
    return finite(stokes) && stokes.norm2() <= 1 + 1e-12;
}

Vec3 transverseAxis(Vec3 direction, Vec3 preferred) {
    const Vec3 projected = preferred - direction * direction.dot(preferred);
    if (projected.norm2() > 1e-16) return projected.unit();
    const Vec3 other = std::abs(direction.y) < .9 ? Vec3{0, 1, 0} : Vec3{1, 0, 0};
    return (other - direction * direction.dot(other)).unit();
}

Vec3 incidenceAxis(Vec3 direction, Vec3 normal, Vec3 fallback) {
    const Vec3 axis = direction.cross(normal);
    return axis.norm2() > 1e-16 ? axis.unit() : transverseAxis(direction, fallback);
}

PolarizedPower applyJones(const std::optional<Polarization>& input, Vec3 direction,
                          Vec3 axis, JonesDiagonal jones) {
    Vec3 stokes;
    if (input) {
        const Vec3 s = transverseAxis(direction, input->axis);
        const double c = s.dot(axis), sAngle = direction.cross(s).dot(axis);
        const double cosine = c * c - sAngle * sAngle, sine = 2 * c * sAngle;
        const Vec3 q = input->stokes;
        stokes = {q.x * cosine + q.y * sine, -q.x * sine + q.y * cosine, q.z};
    }
    const double sPower = std::norm(jones.s) * (1 + std::clamp(stokes.x, -1., 1.)) / 2;
    const double pPower = std::norm(jones.p) * (1 - std::clamp(stokes.x, -1., 1.)) / 2;
    const double power = sPower + pPower;
    const Complex cross = jones.s * std::conj(jones.p) * Complex(stokes.y, stokes.z);
    return {power, {axis, power > 0 ? Vec3{(sPower - pPower) / power,
                                           cross.real() / power, cross.imag() / power} : Vec3{}}};
}

PolarizedPower applyPolarizer(const LinearPolarizer& polarizer,
                              const std::optional<Polarization>& input,
                              Vec3 direction, Vec3 x, Vec3 y) {
    const double angle = polarizer.angleDegrees * deg;
    const Vec3 axis = transverseAxis(direction, x * std::cos(angle) + y * std::sin(angle));
    return applyJones(input, direction, axis, {1, std::sqrt(polarizer.leakage)});
}

void validateCoating(const Coating& coating, const Catalog& catalog, std::span<const double> wavelengths) {
    if (coating.layers.size() > maximumFilmLayers)
        throw std::invalid_argument("Допускается до 32 слоёв покрытия");
    for (const auto& layer : coating.layers) {
        if (!std::isfinite(layer.thicknessNm) || layer.thicknessNm <= 0 || layer.thicknessNm > 1e8 ||
            !std::isfinite(layer.extinction) || layer.extinction < 0 || layer.extinction > 100)
            throw std::invalid_argument("Толщина слоя должна быть 0…100000000 нм, κ — 0…100");
        const auto& material = catalog.get(layer.material);
        for (double wave : wavelengths) material.index(wave);
    }
    if (coating.polarizer) {
        const auto [angle, leakage] = *coating.polarizer;
        if (!std::isfinite(angle) || std::abs(angle) > 360 ||
            !std::isfinite(leakage) || leakage < 0 || leakage > 1)
            throw std::invalid_argument("Допустимые параметры поляризатора: угол ±360°, пропускание 0…1");
    }
}

FilmResponse coatingResponse(const Coating& coating, const Catalog& catalog, double n0, double ns,
                             double cosine, double wavelength, bool reverse) {
    if (coating.layers.size() > maximumFilmLayers)
        throw std::invalid_argument("Допускается до 32 слоёв покрытия");
    std::array<OpticalLayer, maximumFilmLayers> layers;
    for (size_t i = 0; i < coating.layers.size(); ++i) {
        const auto& layer = coating.layers[reverse ? coating.layers.size() - i - 1 : i];
        layers[i] = {{catalog.get(layer.material).index(wavelength), layer.extinction}, layer.thicknessNm};
    }
    return filmResponse(n0, ns, cosine, wavelength, std::span(layers.data(), coating.layers.size()));
}
}

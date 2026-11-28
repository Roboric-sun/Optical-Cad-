#include "optics/model.hpp"
#include <limits>
#include <locale>
#include <sstream>

namespace optics {
namespace {
size_t coefficientCount(int formula) {
    constexpr std::array<size_t, 14> counts{0, 6, 6, 6, 5, 3, 8, 4, 4, 5, 8, 10, 8, 9};
    if (formula < 1 || size_t(formula) >= counts.size())
        throw std::invalid_argument("Неподдерживаемая формула дисперсии AGF " + std::to_string(formula));
    return counts[formula];
}

double catalogIndex(const CatalogDispersion& dispersion, double w) {
    const auto& c = dispersion.coefficients;
    const int formula = dispersion.formula;
    if (formula < 3 || c.size() != coefficientCount(formula))
        throw std::invalid_argument("Неверное число коэффициентов дисперсии AGF");
    const double q = w * w;
    const auto fraction = [](double numerator, double denominator) {
        if (numerator == 0) return 0.;
        if (std::abs(denominator) < 1e-12) throw std::invalid_argument("Полюс дисперсии AGF");
        return numerator / denominator;
    };
    if (formula == 3) {
        const double l = fraction(1, q - .028);
        return c[0] + l * (c[1] + l * c[2]) + q * (c[3] + q * (c[4] + q * c[5]));
    }
    if (formula == 5) return c[0] + c[1] / w + c[2] / std::pow(w, 3.5);
    double n2 = 0;
    switch (formula) {
    case 4:
        n2 = 1 + c[0] + fraction(c[1] * q, q - c[2] * c[2]) + fraction(c[3], q - c[4] * c[4]);
        break;
    case 6:
    case 11:
        n2 = 1;
        for (size_t i = 0; i < c.size(); i += 2) n2 += fraction(c[i] * q, q - c[i + 1]);
        break;
    case 7:
    case 8:
        n2 = c[0] + fraction(c[1] * (formula == 8 ? q : 1), q - c[2]) - c[3] * q;
        break;
    case 9:
        n2 = c[0] + fraction(c[1] * q, q - c[2]) + fraction(c[3] * q, q - c[4]);
        break;
    case 10:
    case 12:
    case 13: {
        n2 = c[0] + c[1] * q;
        const size_t firstInverse = formula == 13 ? 3 : 2;
        const size_t endInverse = formula == 12 ? 6 : c.size();
        double power = 1 / q;
        for (size_t i = firstInverse; i < endInverse; ++i) {
            n2 += c[i] * power;
            power /= q;
        }
        if (formula == 12) n2 += q * q * (c[6] + q * c[7]);
        if (formula == 13) n2 += q * q * c[2];
        break;
    }
    }
    return std::sqrt(n2);
}
}

double Material::index(double w) const {
    auto shifted=[&](double n){n+=indexOffset;if(!std::isfinite(n)||n<=0)throw std::invalid_argument("Invalid index offset");return n;};
    if (!std::isfinite(w) || w < 0.2 || w > 5)
        throw std::invalid_argument("Wavelength must be 0.2–5 µm");
    if (w < minWavelength || w > maxWavelength)
        throw std::invalid_argument("Wavelength outside catalog range: " + name);
    if (name == "AIR")
        return shifted(1);
    if (dispersion) return shifted(catalogIndex(*dispersion, w));
    if (schottFormula) {
        const double q = w * w;
        double n2 = schott[0] + schott[1] * q, power = 1 / q;
        for (size_t i = 2; i < schott.size(); ++i) { n2 += schott[i] * power; power /= q; }
        if (!std::isfinite(n2) || n2 <= 0) throw std::invalid_argument("Invalid Schott index");
        return shifted(sqrt(n2));
    }
    if (b[0] != 0 || b[1] != 0 || b[2] != 0) {
        double n2 = 1, w2 = w * w;
        for (size_t i = 0; i < 3; ++i) {
            if (std::abs(w2 - c[i]) < 1e-12)
                throw std::invalid_argument("Sellmeier pole");
            n2 += b[i] * w2 / (w2 - c[i]);
        }
        if (n2 <= 0 || !std::isfinite(n2))
            throw std::invalid_argument("Invalid Sellmeier index");
        return shifted(sqrt(n2));
    }
    if (nd <= 0 || !std::isfinite(nd) || vd < 0 || !std::isfinite(vd))
        throw std::invalid_argument("Invalid material");
    if (vd == 0)
        return shifted(nd);
    const double f = 0.4861327, d = 0.5875618, cw = 0.6562725;
    const double B = (nd - 1) / vd / (1 / (f * f) - 1 / (cw * cw));
    return shifted(nd + B * (1 / (w * w) - 1 / (d * d)));
}
double Material::absorptionPerMm(double wavelength) const {
    const auto& curve = data.transmission;
    if (curve.empty()) return 0;
    if (!std::isfinite(wavelength) || wavelength < curve.front().wavelengthUm ||
        wavelength > curve.back().wavelengthUm)
        throw std::invalid_argument("Длина волны вне таблицы внутреннего пропускания: " + name);
    const auto upper = std::lower_bound(curve.begin(), curve.end(), wavelength,
        [](const InternalTransmission& row, double lambda) { return row.wavelengthUm < lambda; });
    auto absorption = [](const InternalTransmission& row) {
        return row.transmission == 0 ? std::numeric_limits<double>::infinity()
                                    : -std::log(row.transmission) / row.thicknessMm;
    };
    const double b = absorption(*upper);
    if (upper->wavelengthUm == wavelength) return b;
    const auto& lower = *std::prev(upper);
    const double a = absorption(lower), base = std::min(a, b);
    if (std::isinf(base)) return base;
    const double t = (wavelength - lower.wavelengthUm) / (upper->wavelengthUm - lower.wavelengthUm);
    // Interpolate transmission normalized to 1 mm, with stable scaling for
    // opaque endpoints. Convert back to an absorption coefficient for ray paths.
    return std::max(0., base - std::log(std::lerp(std::exp(base - a), std::exp(base - b), t)));
}
Catalog::Catalog() {
    materials = {Material{},
                 {"FUSED_SILICA",
                  {0.6961663, 0.4079426, 0.8974794},
                  {0.00467914825849, 0.01351206307396, 97.9340025379},
                  1.45846,
                  67.82,
                  0.21,
                  3.71}};
#include "schott_data.inc"
}
const Material& Catalog::get(const std::string& name) const {
    for (auto& m : materials)
        if (m.name == name)
            return m;
    throw std::invalid_argument("Unknown glass: " + name);
}
void Catalog::add(Material m) {
    if (m.name.empty() || m.name == "AIR")
        throw std::invalid_argument("Reserved or empty material name");
    if (!std::isfinite(m.nd) || m.nd <= 0 || !std::isfinite(m.vd) || m.vd < 0)
        throw std::invalid_argument("Invalid nd / Vd");
    if (!std::isfinite(m.minWavelength) || !std::isfinite(m.maxWavelength) ||
        m.minWavelength < .2 || m.maxWavelength > 5 || m.minWavelength > m.maxWavelength)
        throw std::invalid_argument("Invalid material wavelength range");
    for (double x : m.b)
        if (!std::isfinite(x))
            throw std::invalid_argument("Invalid Sellmeier coefficient");
    for (double x : m.c)
        if (!std::isfinite(x))
            throw std::invalid_argument("Invalid Sellmeier coefficient");
    for (double x : m.schott)
        if (!std::isfinite(x)) throw std::invalid_argument("Invalid Schott coefficient");
    if (m.dispersion) {
        if (m.schottFormula || m.b != std::array<double, 3>{} || m.c != std::array<double, 3>{})
            throw std::invalid_argument("Для материала задано несколько формул дисперсии");
        for (double x : m.dispersion->coefficients)
            if (!std::isfinite(x)) throw std::invalid_argument("Некорректный коэффициент дисперсии AGF");
    }
    const auto& data = m.data;
    if (data.origin.source.size() > 1024 ||
        (!data.origin.sha256.empty() && (data.origin.sha256.size() != 64 ||
         data.origin.sha256.find_first_not_of("0123456789abcdef") != std::string::npos)))
        throw std::invalid_argument("Некорректный источник или контрольная сумма каталога");
    if (data.thermal) {
        const auto& t = *data.thermal;
        for (double value : {t.d0, t.d1, t.d2, t.e0, t.e1, t.lambdaTk, t.referenceC})
            if (!std::isfinite(value)) throw std::invalid_argument("Некорректные коэффициенты TD: " + m.name);
    }
    if (data.expansionPpm && !std::isfinite(*data.expansionPpm))
        throw std::invalid_argument("Некорректный ТКЛР: " + m.name);
    if (data.transmission.size() > maximumTransmissionPoints)
        throw std::invalid_argument("Не более 100 точек внутреннего пропускания");
    double previous = 0;
    for (const auto& row : data.transmission) {
        if (!std::isfinite(row.wavelengthUm) || row.wavelengthUm <= previous ||
            !std::isfinite(row.transmission) || row.transmission < 0 || row.transmission > 1 ||
            !std::isfinite(row.thicknessMm) || row.thicknessMm <= 0 ||
            (row.transmission > 0 && !std::isfinite(std::log(row.transmission) / row.thicknessMm)))
            throw std::invalid_argument("Некорректная точка внутреннего пропускания: " + m.name);
        previous = row.wavelengthUm;
    }
    for (double w : {m.minWavelength, (m.minWavelength + m.maxWavelength) / 2, m.maxWavelength})
        m.index(w);
    for (auto& v : materials)
        if (v.name == m.name) {
            v = m;
            return;
        }
    if (materials.size() >= maximumCatalogMaterials)
        throw std::invalid_argument("В каталоге допускается не более 10000 материалов");
    materials.push_back(m);
}
void Catalog::importAGF(const std::string& text, const MaterialOrigin& origin) {
    Catalog staged = *this;
    std::istringstream in(text);
    std::string line;
    Material m;
    int formula = 0;
    bool pending = false, coefficients = false;
    size_t count = 0;
    auto finish = [&] {
        if (!pending)
            return;
        if (!coefficients)
            throw std::invalid_argument("Missing AGF CD record");
        m.data.origin = origin;
        staged.add(m);
        ++count;
        pending = false;
    };
    while (std::getline(in, line)) {
        std::istringstream row(line);
        row.imbue(std::locale::classic());
        std::string tag;
        row >> tag;
        if (tag == "NM") {
            finish();
            m = Material{};
            double unused;
            if (!(row >> m.name >> formula >> unused >> m.nd >> m.vd))
                throw std::invalid_argument("Invalid AGF NM record");
            pending = true;
            coefficients = false;
        } else if (tag == "CD" && pending) {
            if (formula == 1) {
                m.schottFormula = true;
                for (auto& coefficient : m.schott)
                    if (!(row >> coefficient)) throw std::invalid_argument("Invalid Schott CD record");
            } else if (formula == 2) {
                if (!(row >> m.b[0] >> m.c[0] >> m.b[1] >> m.c[1] >> m.b[2] >> m.c[2]))
                    throw std::invalid_argument("Invalid AGF CD record");
            } else {
                CatalogDispersion dispersion{formula, std::vector<double>(coefficientCount(formula))};
                for (auto& coefficient : dispersion.coefficients)
                    if (!(row >> coefficient)) throw std::invalid_argument("Некорректная строка AGF CD: " + m.name);
                m.dispersion = std::move(dispersion);
            }
            coefficients = true;
        } else if (tag == "LD" && pending) {
            if (!(row >> m.minWavelength >> m.maxWavelength))
                throw std::invalid_argument("Invalid AGF LD record");
        } else if (tag == "TD" && pending) {
            ThermalIndexData thermal;
            if (!(row >> thermal.d0 >> thermal.d1 >> thermal.d2 >> thermal.e0 >> thermal.e1 >>
                  thermal.lambdaTk >> thermal.referenceC))
                throw std::invalid_argument("Некорректная строка AGF TD: " + m.name);
            m.data.thermal = thermal;
        } else if (tag == "ED" && pending) {
            double expansion, highTemperatureExpansion, density, partialDispersion;
            if (!(row >> expansion >> highTemperatureExpansion >> density >> partialDispersion))
                throw std::invalid_argument("Некорректная строка AGF ED: " + m.name);
            double ignore = 0;
            if (row >> std::ws && !row.eof() && (!(row >> ignore) || (ignore != 0 && ignore != 1)))
                throw std::invalid_argument("Некорректный признак расширения AGF ED: " + m.name);
            m.data.expansionPpm = expansion;
            m.data.ignoreExpansion = ignore != 0;
        } else if (tag == "IT" && pending) {
            InternalTransmission point;
            if (!(row >> point.wavelengthUm >> point.transmission >> point.thicknessMm))
                throw std::invalid_argument("Некорректная строка AGF IT: " + m.name);
            auto& curve = m.data.transmission;
            if (!curve.empty() && curve.back().wavelengthUm == point.wavelengthUm) {
                if (curve.back().transmission != point.transmission || curve.back().thicknessMm != point.thicknessMm)
                    throw std::invalid_argument("Противоречивые точки AGF IT на одной длине волны: " + m.name);
                continue;
            }
            if (curve.size() == maximumTransmissionPoints)
                throw std::invalid_argument("Не более 100 точек AGF IT: " + m.name);
            curve.push_back(point);
        }
    }
    finish();
    if (!count)
        throw std::invalid_argument("No complete supported AGF material records");
    *this = staged;
}
} // namespace optics

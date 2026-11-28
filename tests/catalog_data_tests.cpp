#include "optics/thermal.hpp"
#include <stdexcept>

using namespace optics;

size_t catalogDataChecks() {
    size_t count = 0;
    const auto check = [&](bool passed, const char* why) {
        ++count;
        if (!passed) throw std::runtime_error(why);
    };
    const auto close = [&](double actual, double expected, double tolerance, const char* why) {
        check(std::isfinite(actual) && std::abs(actual - expected) < tolerance, why);
    };
    Catalog catalog;
    catalog.importAGF(
        "NM MAKER_GLASS 1 0 1.5 60\n"
        "CD 2.25 0 0 0 0 0\n"
        "LD .4 .8\n"
        "ED 12 17 2.5 0 0\n"
        "TD 2e-6 0 0 4e-7 0 -.1 25\n"
        "IT .19 .7 10\nIT .45 .8 10\nIT .55 .8 10\nIT .55 .8 10\nIT .65 .49 20\nIT .7 0 10\n",
        {"Maker 2026.agf", std::string(64, 'a')});
    const auto& material = catalog.get("MAKER_GLASS");
    check(material.data.origin.source == "Maker 2026.agf" && material.data.thermal->referenceC == 25 &&
          material.data.expansionPpm == 12 && material.data.transmission.size() == 5 &&
          material.data.transmission.front().wavelengthUm == .19,
          "AGF provenance, thermal and transmission metadata");
    close(std::exp(-material.absorptionPerMm(.55) * 20), .64, 1e-14, "Beer attenuation at measured wavelength");
    const double midpoint = (std::pow(.8, .1) + std::pow(.49, .05)) / 2;
    close(std::exp(-material.absorptionPerMm(.6)), midpoint, 1e-14, "Interpolation uses a common sample thickness");
    check(std::isinf(material.absorptionPerMm(.7)) &&
          std::isfinite(material.absorptionPerMm(.68)), "An opaque sample does not black out its adjacent interval");
    bool rejected = false;
    try { material.absorptionPerMm(.72); }
    catch (const std::invalid_argument& e) { rejected = std::string(e.what()).find(material.name) != std::string::npos; }
    check(rejected, "Transmission is unavailable outside the published table");

    auto system = SequentialSystem::demo();
    system.wavelengths = {{.55, 1}};
    system.primary = 0;
    system.fields = {{0, 0, 1}};
    system.surfaces[0].material = material.name;
    const auto result = thermalFocus(system, catalog, std::array{25., 45.}, thermalReferenceKPa, 23);
    const double n = 1.5, refAir = dryAirIndex(.55, {25, thermalReferenceKPa});
    const double change = (n * n - 1) / (2 * n) * 20 * (2e-6 + 4e-7 / (.55 * .55 + .1 * .1));
    close(result.front().glassIndices.front().relative, n, 1e-12, "AGF reference temperature honored");
    close(result.back().glassIndices.front().absolute, n * refAir + change, 1e-12,
          "Imported thermal index with a negative lambdaTk agrees with independent equation");

    system.surfaces[0].radius = system.surfaces[1].radius = 0;
    system.surfaces[0].thickness = 20;
    const auto ray = trace(system, catalog, {{0, 0, -1}, {0, 0, 1}, .55});
    check(ray.status == TraceStatus::Complete, "Sequential ray traverses a glass plate");
    close(ray.power, .96 * .64 * .96, 1e-13, "Bulk and Fresnel losses are combined once");
    close(ray.bulkAbsorbedPower, .96 * .36, 1e-13, "Sequential tracks bulk loss separately");
    system.surfaces[1].material = material.name;
    system.surfaces[1].thickness = 10;
    const auto exit = trace(system, catalog, {{0, 0, -1}, {0, 0, 1}, .55});
    close(exit.power, .96 * .64 * .8, 1e-13, "Material path from last surface to image attenuates");

    auto matched = material;
    matched.name = "MATCHED";
    matched.nd = 1;
    matched.schott[0] = 1;
    catalog.add(matched);
    Scene scene;
    SceneObject plate;
    plate.kind = ObjectKind::Box;
    plate.material = matched.name;
    plate.size = {200, 200, 20};
    SceneObject detector;
    detector.kind = ObjectKind::Detector;
    detector.size = {200, 200, 1};
    detector.pose.position.z = 15;
    scene.objects = {plate, detector};
    scene.sources.emplace_back();
    scene.sources[0].pose.position.z = -15;
    scene.sources[0].coneAngle = .0001;
    scene.sources[0].wavelength = .55;
    scene.rayCount = 1000;
    scene.displayRays = 0;
    auto traced = traceScene(scene, catalog);
    close(traced.detectedPower, .64, 1e-10, "Nonsequential attenuation uses the entire path through a box");
    close(traced.absorbedPower, .36, 1e-10, "Nonsequential power balance");
    close(traced.bulkAbsorbedPower, traced.absorbedPower, 1e-14, "Nonsequential accounts for bulk power");
    scene.sources[0].pose.position.z = 0;
    traced = traceScene(scene, catalog);
    close(traced.detectedPower, .8, 1e-10, "Rays starting inside glass are attenuated");
    scene.sources[0].wavelength = .7;
    traced = traceScene(scene, catalog);
    check(traced.detected == 0 && traced.absorbed == scene.rayCount &&
          std::abs(traced.bulkAbsorbedPower - 1) < 1e-10, "Opaque glass completely absorbs an internal source");

    const size_t oldSize = catalog.materials.size();
    rejected = false;
    try {
        catalog.importAGF("NM VALID_FIRST 1 0 1.5 60\nCD 2.25 0 0 0 0 0\n"
                          "NM INVALID 1 0 1.5 60\nCD 2.25 0 0 0 0 0\nIT .55 1.1 10\n");
    } catch (const std::invalid_argument&) { rejected = true; }
    check(rejected && catalog.materials.size() == oldSize, "One invalid record rolls back the entire import");
    rejected = false;
    try {
        catalog.importAGF("NM DUPLICATE 1 0 1.5 60\nCD 2.25 0 0 0 0 0\nIT .55 .8 10\nIT .55 .9 10\n");
    } catch (const std::invalid_argument&) { rejected = true; }
    check(rejected, "Conflicting IT samples at the same wavelength are not merged");
    catalog.importAGF("NM NO_THERMO 1 0 1.5 60\nCD 2.25 0 0 0 0 0\nED 12 0 2.5 0 0\nTD 0 0 0 0 0 0 20\n");
    check(!materialThermalProperties(catalog.get("NO_THERMO")), "A placeholder TD row does not imply a zero thermal coefficient");
    return count;
}

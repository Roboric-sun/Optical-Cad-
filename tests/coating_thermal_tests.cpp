#include "optics/thermal.hpp"
#include <stdexcept>

using namespace optics;
size_t coatingThermalChecks() {
    size_t count = 0;
    auto check = [&](bool condition, const char* name) {
        ++count;
        if (!condition) throw std::runtime_error(name);
    };
    auto close = [&](double actual, double reference, double tolerance, const char* name) {
        check(std::isfinite(actual) && std::abs(actual - reference) <= tolerance, name);
    };
    constexpr double wave = .55, glassIndex = 1.5;
    const auto normal = filmResponse(1, glassIndex, 1, wave);
    close(std::norm(normal.reflected.s), .04, 1e-13, "Bare interface R");
    close(std::norm(normal.transmitted.p), .96, 1e-13, "Bare interface T");
    const auto brewster = filmResponse(1, glassIndex, std::cos(std::atan(glassIndex)), wave);
    close(std::norm(brewster.reflected.p), 0, 1e-13, "Brewster reflection p");
    check(std::norm(brewster.reflected.s) > .1, "Brewster reflection s");

    const auto tir = filmResponse(glassIndex, 1, .6, wave);
    close(std::norm(tir.transmitted.s), 0, 1e-13, "TIR no transmitted energy");
    close(std::norm(tir.reflected.s), 1, 1e-13, "TIR conserves energy");
    const auto ellipse = applyJones(Polarization{{1, 0, 0}, {0, 1, 0}}, {0, 0, 1}, {1, 0, 0}, tir.reflected);
    check(std::abs(ellipse.state.stokes.z) > .1, "TIR phase changes linear polarization");
    const auto polarizer = applyPolarizer({45, 0}, Polarization{{1, 0, 0}, {1, 0, 0}},
                                          {0, 0, 1}, {1, 0, 0}, {0, 1, 0});
    close(polarizer.fraction, .5, 1e-13, "Malus law");

    const double arIndex = std::sqrt(glassIndex);
    const std::array<OpticalLayer, 1> ar{{{arIndex, wave * 1000 / (4 * arIndex)}}};
    for (const auto& media : {std::pair{1., glassIndex}, std::pair{glassIndex, 1.}}) {
        const auto response = filmResponse(media.first, media.second, 1, wave, ar);
        close(std::norm(response.reflected.s), 0, 1e-13, "Quarter-wave AR reflection, both directions");
        close(std::norm(response.transmitted.p), 1, 1e-13, "Quarter-wave AR transmission, both directions");
    }
    std::array<OpticalLayer, 3> stack{{{{1.3, .04}, 72}, {2.1, 109}, {{1.44, .005}, 193}}};
    const double angle = 37 * deg;
    auto coating = filmResponse(1, glassIndex, std::cos(angle), wave, stack);
    std::reverse(stack.begin(), stack.end());
    const auto backwards = filmResponse(glassIndex, 1,
        std::sqrt(1 - std::pow(std::sin(angle) / glassIndex, 2)), wave, stack);
    for (const auto& result : {coating, backwards}) {
        for (double energy : {std::norm(result.reflected.s) + std::norm(result.transmitted.s),
                              std::norm(result.reflected.p) + std::norm(result.transmitted.p)})
            check(energy > 0 && energy < .99, "Absorbing multilayer has physical energy balance");
    }
    close(std::norm(coating.transmitted.s), std::norm(backwards.transmitted.s), 1e-12, "Reciprocal stack s");
    close(std::norm(coating.transmitted.p), std::norm(backwards.transmitted.p), 1e-12, "Reciprocal stack p");
    const std::array<OpticalLayer, 1> opaque{{{{1.5, 2}, 1e8}}};
    const auto thick = filmResponse(1, glassIndex, 1, wave, opaque);
    close(std::norm(thick.transmitted.s), 0, 1e-13, "Opaque layer does not overflow");
    close(std::norm(thick.reflected.s), 4.25 / 10.25, 1e-13, "Opaque layer reflection from front only");
    const std::array<OpticalLayer, 1> lowIndex{{{1., 270}}};
    const double critical = std::sqrt(1 - 1 / (glassIndex * glassIndex));
    const auto atCritical = filmResponse(glassIndex, glassIndex, critical, wave, lowIndex);
    const auto nearCritical = filmResponse(glassIndex, glassIndex, critical + 1e-10, wave, lowIndex);
    close(std::norm(atCritical.transmitted.p), std::norm(nearCritical.transmitted.p), 1e-8,
          "A layer at its critical angle has continuous transmission");

    Catalog catalog;
    Material arMaterial;
    arMaterial.name = "AR TEST";
    arMaterial.nd = arIndex;
    catalog.add(arMaterial);
    Material glass;
    glass.name = "SUBSTRATE";
    glass.nd = glassIndex;
    catalog.add(glass);
    auto sequential = SequentialSystem::demo();
    sequential.surfaces.resize(1);
    auto& surface = sequential.surfaces.front();
    surface.radius = 0;
    surface.material = glass.name;
    surface.coating.layers = {{arMaterial.name, ar[0].thicknessNm, 0}};
    surface.coating.polarizer = LinearPolarizer{0, 0};
    auto ray = trace(sequential, catalog, {{0, 0, -1}, {0, 0, 1}, wave});
    check(ray.status == TraceStatus::Complete && ray.exitPolarization, "Polarized ray reaches screen");
    close(ray.power, .5, 2e-13, "Sequential stack and polarizer power");
    close(ray.exitPolarization->stokes.x, 1, 2e-13, "Sequential output polarization");
    sequential.inputStokes = Vec3{-1, 0, 0};
    ray = trace(sequential, catalog, {{0, 0, -1}, {0, 0, 1}, wave});
    close(ray.power, 0, 2e-13, "Crossed input is blocked");
    sequential.inputStokes.reset();
    surface.coating = {};
    sequential.surfaces.resize(2);
    sequential.surfaces[1].kind = SurfaceKind::Stop;
    sequential.surfaces[1].coating.polarizer = LinearPolarizer{90, 0};
    const double cosB = std::cos(std::atan(glassIndex));
    ray = trace(sequential, catalog, {{0, 0, -1}, {std::sqrt(1 - cosB * cosB), 0, cosB}, wave});
    close(ray.power, .5 * std::norm(brewster.transmitted.s), 2e-13,
          "Unpolarized source tracks bare interfaces before its first coated surface");

    Scene scene;
    SceneObject slab;
    slab.kind = ObjectKind::Box;
    slab.size = {200, 200, 2};
    slab.material = glass.name;
    slab.coating.layers = {{arMaterial.name, ar[0].thicknessNm, 0}};
    SceneObject detector;
    detector.kind = ObjectKind::Detector;
    detector.size = {200, 200, 1};
    detector.pose.position.z = 5;
    scene.objects = {slab, detector};
    scene.sources.emplace_back();
    scene.sources.front().pose.position.z = -5;
    scene.sources.front().coneAngle = .0001;
    scene.sources.front().wavelength = wave;
    scene.sources.front().inputStokes = Vec3{.6, 0, 0};
    scene.rayCount = 2000;
    scene.displayRays = 0;
    auto traced = traceScene(scene, catalog);
    close(traced.detectedPower, 1, 1e-10, "AR NS transmission entering and exiting coated object");
    scene.objects.front().coating.layers.front().extinction = .08;
    traced = traceScene(scene, catalog);
    close(traced.detectedPower + traced.escapedPower + traced.truncatedPower + traced.absorbedPower,
          1, 1e-10, "Polarized Monte Carlo conserves launched watts");
    check(traced.absorbedPower > .1, "Absorbing NS layer reduces detected power");

    const auto nominal = SequentialSystem::demo();
    const std::array temperatures{20., 40.};
    const auto focus = thermalFocus(nominal, catalog, temperatures, thermalReferenceKPa, 23);
    check(focus.size() == 6, "Thermal analysis includes the entire spectrum");
    for (size_t i = 0; i < nominal.wavelengths.size(); ++i) {
        const auto para = paraxial(nominal, catalog, nominal.wavelengths[i].um);
        close(focus[i].eflMm, para.efl, 1e-11, "Thermal reference equals original EFL");
        close(focus[i].bflMm, para.bfl, 1e-11, "Thermal reference equals original BFL");
        const auto& index = focus[i].glassIndices.at(0);
        close(index.absolute / focus[i].airIndex, index.relative, 1e-13, "Absolute and relative indices consistent");
        check(std::abs(focus[i + 3].eflMm - para.efl) > 1e-4, "Thermal change is measurable");
    }
    close(dryAirIndex(.5875618, {40, 0}), 1, 1e-15, "Vacuum index");
    // An independent lensmaker calculation using the datasheet's rounded
    // average dn_rel/dT at the e line, 3.0 ppm/K for +20 to +40 °C.
    auto monochromatic = nominal;
    monochromatic.wavelengths = {{.5461, 1}};
    monochromatic.primary = 0;
    const auto measured = thermalFocus(monochromatic, catalog, temperatures, thermalReferenceKPa, 23);
    const double n = catalog.get("N-BK7").index(.5461) + 20 * 3.0e-6;
    const double scale = 1 + 20 * 7.1e-6, r = 50 * scale, t = 5 * scale;
    const double power = (n - 1) * (2 / r - (n - 1) * t / (n * r * r));
    close(measured.back().eflMm, 1 / power, 1.3e-4, "SCHOTT tabular dn/dT vs thermal lensmaker EFL");
    const auto vacuum = thermalFocus(monochromatic, catalog, temperatures, 0, 23);
    check(vacuum.front().eflMm < measured.front().eflMm, "Pressure correctly shifts focus");
    auto flint = monochromatic;
    flint.surfaces.front().material = "N-F2";
    const auto flintData = thermalFocus(flint, catalog, temperatures, thermalReferenceKPa, 0);
    close((flintData[1].glassIndices.at(0).relative - flintData[0].glassIndices.at(0).relative) / 20,
          3.5e-6, .06e-6, "N-F2 agrees with the datasheet e-line thermal coefficient");
    auto unknown = nominal;
    unknown.surfaces.front().material = "F2";
    bool rejected = false;
    try { thermalFocus(unknown, catalog, temperatures, thermalReferenceKPa, 0); }
    catch (const std::invalid_argument& e) { rejected = std::string(e.what()).find("F2") != std::string::npos; }
    check(rejected, "Unknown thermo-optic material is reported, even at nominal temperature");
    rejected = false;
    try { thermalFocus(nominal, catalog, std::array{71.}, thermalReferenceKPa, 0); }
    catch (const std::invalid_argument&) { rejected = true; }
    check(rejected, "Outside thermo-optic range is rejected");
    return count;
}

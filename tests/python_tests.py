"""Integration through a real batch subprocess and the shipped Python client."""
import hashlib
import json
import math
from pathlib import Path
import subprocess
import sys
import tempfile
sys.path.insert(0, str(Path(sys.argv[2]) / "scripts"))
from opticalcad import Project, OpticalCADError
binary, root = sys.argv[1], Path(sys.argv[2])
with tempfile.TemporaryDirectory() as tmp:
    tmp = Path(tmp)
    p = Project.load(root / "examples/singlet.optcad", executable=binary)
    zemax = Project.import_zemax(root / "examples/zemax/singlet.zmx", executable=binary)
    assert len(zemax.system["surfaces"]) == 2
    report = zemax.analyze(pupil_grid=9)
    assert report["efl_mm"] > 0 and report["experimental"] and report["analysis_warning"]
    masked = tmp / "rectangular.zmx"
    masked.write_text((root / "examples/zemax/singlet.zmx").read_text().replace("FLAP 0 12.5 0", "SQAP 10 10"))
    rectangular = Project.import_zemax(masked, executable=binary)
    wave = rectangular.wavefront(pupil_grid=9)
    assert wave["experimental"] and math.isfinite(wave["rms_mm"])
    encoded_zmx = tmp / "кириллица.ZMX"
    encoded_zmx.write_text((root / "examples/zemax/singlet.zmx").read_text().replace("Front", "Передняя"), encoding="utf-16")
    assert Project.import_zemax(encoded_zmx, executable=binary).system["surfaces"][0]["name"] == "Передняя"
    encoded_zmx.write_text("MODE NSC\n", encoding="utf-8")
    try:
        Project.import_zemax(encoded_zmx, executable=binary)
    except OpticalCADError:
        pass
    else:
        raise AssertionError("Unsupported Zemax mode accepted")
    first = p.analyze(pupil_grid=9)
    assert first["efl_mm"] > 0 and first["fields"][0]["survived"] > 0
    p.report(tmp / "first.json", pupil_grid=9)
    p.report(tmp / "second.json", pupil_grid=9)
    assert (tmp / "first.json").read_bytes() == (tmp / "second.json").read_bytes()
    old_radius = p.system["surfaces"][0]["radius"]
    p.system["surfaces"][0]["radius"] = old_radius * 1.1
    p.autofocus()
    assert p.analyze()["efl_mm"] != first["efl_mm"]
    p.save(tmp / "changed.optcad")
    assert Project.load(tmp / "changed.optcad", executable=binary).system["surfaces"][0]["radius"] == old_radius * 1.1
    p.export_geopter(tmp / "geopter.json")
    imported = Project.import_geopter(tmp / "geopter.json", executable=binary)
    assert imported.data == p.data
    p.system["pupilDiameter"] = -1
    before = (tmp / "changed.optcad").read_bytes()
    try:
        p.save(tmp / "changed.optcad")
        raise AssertionError("Invalid save should fail")
    except OpticalCADError:
        pass
    assert (tmp / "changed.optcad").read_bytes() == before
    for data in ("{", json.dumps({"operation":"unknown"}), json.dumps({"operation":"validate","project":{}})):
        process = subprocess.run([binary], input=data, text=True, capture_output=True)
        assert process.returncode == 1 and not json.loads(process.stdout)["ok"]
    good = Project.load(root / "examples/singlet.optcad", executable=binary)
    good.system["pupilDiameter"] = .5
    good.autofocus()
    d = good.diffraction(size=32)
    assert len(d["psf"]) == 1024 and abs(sum(d["psf"]) - 1) < 1e-10
    wf = good.wavefront(pupil_grid=9)
    assert len(wf["samples"]) == 49 and wf["rms_mm"] >= 0
    for coordinates in ([], [["wrong", 0]], [[3, 0]]):
        try:
            good._request("trace_rays", pupils=coordinates)
            raise AssertionError("Invalid pupil coordinates should fail")
        except OpticalCADError:
            pass
    scene = good.trace_scene()
    assert abs(scene["launched_w"]-sum(scene[k] for k in ("detected_w","absorbed_w","escaped_w","truncated_w"))) < 1e-9
    dls=Project.load(root / "examples/dls_focus.optcad",executable=binary)
    optimized=dls.optimize()
    assert optimized["algorithm"]==1 and len(optimized["starts"])==3 and optimized["after"]<optimized["before"]
    assert all(b<=a for a,b in zip(optimized["history"],optimized["history"][1:]))
    dls.save(tmp / "dls.optcad")
    assert Project.load(tmp / "dls.optcad",executable=binary).data==dls.data
    common=Project.load(root / "examples/singlet.optcad",executable=binary)
    assert common.autofocus(all_fields=True,pupil_grid=9)>0
    for name in ("folded_mirror", "coordinate_group", "afocal_telescope"):
        model=Project.load(root / f"examples/{name}.optcad",executable=binary)
        report=model.analyze(pupil_grid=9)
        assert report["fields"][0]["survived"]>0
        matrix=model.first_order()
        assert len(matrix["matrix"])==4
        if name=="afocal_telescope":assert matrix["afocal"] and abs(matrix["matrix"][2][2]+2)<1e-5
        model.save(tmp / f"{name}.optcad")
        assert Project.load(tmp / f"{name}.optcad",executable=binary).data==model.data
    for name in ("cylindrical_lens","toroidal_lens","obscured_aperture"):
        model=Project.load(root/f"examples/{name}.optcad",executable=binary)
        assert model.data["version"]==10 and model.analyze(pupil_grid=9)["fields"][0]["survived"]>0
        assert len(model.first_order()["matrix"])==4
        model.save(tmp/f"{name}.optcad")
        assert Project.load(tmp/f"{name}.optcad",executable=binary).data==model.data
print("Python integration: new surface profiles and apertures, local coordinates, first order, DLS, common focus, load, edit, autofocus, reports, diffraction, scene, export/import and failures passed")

# Configurations, statistical tolerances, and independently saved manufactured optics.
with tempfile.TemporaryDirectory() as location:
    location=Path(location)
    design=Project.load(root/"examples/conjugates_tolerances.optcad",executable=binary)
    before=design.analyze_configurations()
    assert len(before["states"])==3 and all(s["analysis"]["fields"][0]["survived"] for s in before["states"])
    joint=design.optimize_configurations()
    assert joint["after"]<=joint["before"] and joint["algorithm"]=="bounded coordinate"
    design.data["tolerance"]["samples"]=8
    design.data["tolerance"]["compensationIterations"]=4
    report=design.tolerances()
    assert report["after"]["total"]==8 and report["after"]["lower95"]<=report["after"]["fraction"]<=report["after"]["upper95"]
    assert report==design.tolerances()
    specimen=design.tolerance_sample(report["samples"][0],state=1)
    specimen.save(location/"specimen.optcad")
    assert Project.load(location/"specimen.optcad",executable=binary).data==specimen.data
    assert "toleranceRealization" in specimen.data["workspace"] and "configurations" not in specimen.data
    free=Project.load(root/"examples/xy_freeform.optcad",executable=binary)
    assert free.analyze(pupil_grid=9)["fields"][0]["survived"] and len(free.first_order()["matrix"])==4
    free.save(location/"free.optcad")
    assert Project.load(location/"free.optcad",executable=binary).data==free.data
print("Configuration, tolerance and XY freeform Python integration passed")

with tempfile.TemporaryDirectory() as location:
    path = Path(location) / "coated.optcad"
    model = Project.load(root / "examples/singlet.optcad", executable=binary)
    reference = model.analyze(pupil_grid=9)["efl_mm"]
    thermal = model.thermal_focus([20, 40], air_gap_ppm_k=23)["samples"]
    assert len(thermal) == 2 * len(model.system["wavelengths"])
    d_line = model.system["primary"]
    assert abs(thermal[d_line]["efl_mm"] - reference) < 1e-10
    assert abs(thermal[d_line]["efl_mm"] - thermal[len(thermal)//2 + d_line]["efl_mm"]) > 1e-4
    model.data["version"] = 15
    model.system["surfaces"][0]["coating"] = {
        "layers": [{"material": "FUSED_SILICA", "thicknessNm": 96.5, "extinction": .04}],
        "polarizer": {"angleDegrees": 0, "leakage": 0.01},
    }
    model.system["inputStokes"] = [0.6, 0, 0]
    model.data["nonsequential"]["objects"][0]["coating"] = {
        "layers": [{"material": "FUSED_SILICA", "thicknessNm": 112, "extinction": .015}],
    }
    model.data["nonsequential"]["sources"][0]["inputStokes"] = [0, 0.5, 0]
    model.save(path)
    loaded = Project.load(path, executable=binary)
    assert loaded.data == model.data
    response = loaded.film_response(0, wavelength_um=.55, incident_index=1, exit_index=1.5,
                                    angle_degrees=45)
    for state in response.values():
        assert abs(state["r"] + state["t"] + state["a"] - 1) < 1e-12 and state["a"] > 0
    ray = loaded._request("trace_rays", pupils=[[0, 0]], field=0)["rays"][0]
    assert ray["complete"] and 0 < ray["power"] < 1 and ray["exit_polarization"]["stokes"][0] > .99
    scene = loaded.trace_scene()
    assert abs(scene["launched_w"] - sum(scene[k] for k in
               ("detected_w", "absorbed_w", "escaped_w", "truncated_w"))) < 1e-9
    loaded.export_geopter(path.with_suffix(".json"))
    assert Project.import_geopter(path.with_suffix(".json"), executable=binary).data == loaded.data
    try:
        loaded.diffraction(size=32)
        raise AssertionError("Scalar PSF accepted a complex multilayer")
    except OpticalCADError:
        pass
    loaded.data["version"] = 14
    try:
        loaded.validate()
        raise AssertionError("A version-14 coating should fail")
    except OpticalCADError:
        pass
print("Coatings, polarization, versioned projects, and thermal focus Python integration passed")

with tempfile.TemporaryDirectory() as location:
    path = Path(location) / "athermal.optcad"
    model = Project.load(root / "examples/singlet.optcad", executable=binary)
    original = json.dumps(model.data, sort_keys=True)
    preview = model.thermal_study()
    assert len(preview["samples"]) == 9 and json.dumps(model.data, sort_keys=True) == original
    try:
        model.set_thermal_study([("Outside glass range", 77, 101, 1)])
        raise AssertionError("An invalid thermal study should fail")
    except OpticalCADError:
        pass
    assert json.dumps(model.data, sort_keys=True) == original
    model.set_thermal_study([("Холод", -20, 105, 2), ("Нагрев", 55, 90, 1)], air_gap_ppm_k=23,
                            minimum_motion_um_per_k=-4, maximum_motion_um_per_k=4)
    prescription = json.dumps(model.system, sort_keys=True)
    fitted = model.fit_thermal_compensation()
    assert len(fitted["samples"]) == 6 and fitted["after_rms_um"] < fitted["before_rms_um"]
    assert fitted["after_motion_um_per_k"] == model.data["thermalStudy"]["sensorMotionUmPerK"]
    assert json.dumps(model.system, sort_keys=True) == prescription
    model.save(path)
    loaded = Project.load(path, executable=binary)
    assert loaded.data == model.data
    assert loaded.thermal_study()["before_rms_um"] == fitted["after_rms_um"]
    loaded.export_geopter(path.with_suffix(".json"))
    assert Project.import_geopter(path.with_suffix(".json"), executable=binary).data == model.data
    altered = json.loads(path.with_suffix(".json").read_text(encoding="utf-8"))
    altered["Assembly"]["1"]["Thickness"] += .01
    path.with_suffix(".json").write_text(json.dumps(altered), encoding="utf-8")
    try:
        Project.import_geopter(path.with_suffix(".json"), executable=binary)
        raise AssertionError("Geopter prescription inconsistent with the extension should fail")
    except OpticalCADError:
        pass
    loaded.data["version"] = 15
    try:
        loaded.validate()
        raise AssertionError("A version-15 project should reject thermal configurations")
    except OpticalCADError:
        pass
print("Saved thermal configurations, bounded compensation and project round-trip passed")

with tempfile.TemporaryDirectory() as location:
    layout = Path(location)
    path = layout / "Каталог производителя.agf"
    catalog = ("CC Catalog verification fixture\n"
               "NM TEST_VOLUME 1 0 1.5 60\nCD 2.25 0 0 0 0 0\nLD .4 .85\n"
               "TD 1e-6 0 0 0 0 .14 25\nED 10 0 2.5 0 0\nIT .4 .8 10\nIT .75 .8 10\n")
    path.write_bytes(catalog.encode("utf-16"))
    p = Project.load(root / "examples/singlet.optcad", executable=binary)
    p.set_thermal_study([("Reference", 20, 101.325, 1), ("Warm", 45, 101.325, 1)])
    p.import_agf(path)
    rows = {m["name"]: m for m in p.data["materials"]}
    assert p.data["version"] == 17 and p.data["thermalStudy"]["states"][1]["temperatureC"] == 45
    metadata = rows["TEST_VOLUME"]["catalogData"]
    assert metadata["source"] == path.name and metadata["sha256"] == hashlib.sha256(path.read_bytes()).hexdigest()
    measured = p.material_transmission("TEST_VOLUME", .55, 20)
    assert measured["has_table"] and abs(measured["transmission"] - .64) < 1e-13
    try:
        p.material_transmission("TEST_VOLUME", .8, 10)
        raise AssertionError("IT must reject a wavelength outside its own range")
    except OpticalCADError as e:
        assert "TEST_VOLUME" in str(e)
    p.system["surfaces"][0]["material"] = "TEST_VOLUME"
    p.scene["objects"][0]["material"] = "TEST_VOLUME"
    fitted = p.fit_thermal_compensation()
    assert fitted["after_rms_um"] < fitted["before_rms_um"]
    trace = p._request("trace_rays", field=0, pupils=[[0, 0]])["rays"][0]
    assert trace["complete"] and trace["bulk_absorbed_power"] > 0
    scene = p.trace_scene()
    assert 0 < scene["bulk_absorbed_w"] <= scene["absorbed_w"]
    assert abs(scene["launched_w"] - sum(scene[k] for k in
               ("detected_w", "absorbed_w", "escaped_w", "truncated_w"))) < 1e-9
    p.save(layout / "glass.optcad")
    assert Project.load(layout / "glass.optcad", executable=binary).data == p.data
    before = json.dumps(p.data, sort_keys=True)
    path.write_text(catalog.replace("IT .75 .8 10", "IT .3 .8 10"), encoding="utf8")
    try:
        p.import_agf(path)
        raise AssertionError("Rejected import should leave the project unchanged")
    except OpticalCADError:
        pass
    assert json.dumps(p.data, sort_keys=True) == before
print("Manufacturer AGF, bulk transmission, thermal fitting and format 17 round-trip passed")

with tempfile.TemporaryDirectory() as location:
    p = Project.load(root / "examples/singlet.optcad", executable=binary)
    variables = [
        {"parameter": "radius", "surface": 0, "lower": 40, "upper": 60, "step": 1},
        {"parameter": "thickness", "surface": 0, "lower": 4, "upper": 7, "step": .1},
    ]
    baseline = json.dumps(p.data, sort_keys=True)
    preview = p.optimize_thermal_geometry(variables=variables, efl_tolerance_mm=.5, apply=False)
    assert json.dumps(p.data, sort_keys=True) == baseline
    assert len(preview["samples"]) == 9 and preview["after"]["rms_focus_um"] < preview["before"]["rms_focus_um"]
    target = preview["before"]["nominal_efl_mm"]
    assert all(abs(efl - target) <= .5 for efl in preview["after"]["primary_efl_by_state_mm"])
    applied = p.optimize_thermal_geometry(variables=variables, efl_tolerance_mm=.5)
    assert applied["after"] == preview["after"]
    assert p.system["surfaces"][0]["radius"] == applied["variables"][0]["after_mm"] != 50
    assert p.system["surfaces"][0]["thickness"] == applied["variables"][1]["after_mm"] != 5
    assert p.data["thermalStudy"]["sensorMotionUmPerK"] == applied["after"]["sensor_motion_um_per_k"]
    assert p.data["version"] == 16
    p.save(Path(location) / "optimized.optcad")
    assert Project.load(Path(location) / "optimized.optcad", executable=binary).data == p.data
    previous = json.dumps(p.data, sort_keys=True)
    try:
        p.optimize_thermal_geometry(variables=variables, efl_tolerance_mm=1e-12)
        raise AssertionError("Baseline outside tolerance should fail")
    except OpticalCADError:
        pass
    assert json.dumps(p.data, sort_keys=True) == previous
print("Shared thermal geometry, EFL bounds, preview and native persistence passed")

with tempfile.TemporaryDirectory() as location:
    p = Project.load(root / "examples/singlet.optcad", executable=binary)
    p.system["defocus"] += 2
    preview = p.optimize_thermal_geometry(
        variables=[{"parameter": "defocus", "lower": -3, "upper": 3, "step": .25}],
        objective="spot_rms", pupil_grid=9, minimum_survival=.85, iterations=16, apply=False)
    assert preview["objective"] == "spot_rms" and len(preview["fields"]) == 9
    assert preview["after"]["rms_spot_um"] < preview["before"]["rms_spot_um"]
    assert all(row["after_survival"] >= .85 for row in preview["fields"])
    assert "thermalStudy" not in p.data

    agf = Path(location) / "extended.agf"
    agf.write_text("NM TEST_EXTENDED3 13 0 1.5 60\nCD 2.25 .002 .03 .001 0 0 0 0 0\nLD .4 .8\n",
                   encoding="ascii")
    p.import_agf(agf)
    assert p.data["version"] == 18
    p.system["surfaces"][0]["material"] = "TEST_EXTENDED3"
    saved = Path(location) / "dispersion.optcad"
    p.save(saved)
    reopened = Project.load(saved, executable=binary)
    assert reopened.data == p.data
    q = p.system["wavelengths"][p.system["primary"]][0] ** 2
    expected = math.sqrt(2.25 + .002*q + .03*q*q + .001/q)
    assert abs(reopened.analyze(pupil_grid=5)["refractive_indices"]["TEST_EXTENDED3"] - expected) < 1e-12
print("Polychromatic thermal objective and extended dispersion round-trip passed")

with tempfile.TemporaryDirectory() as location:
    telescope = Project.load(root / "examples/afocal_telescope.optcad", executable=binary)
    telescope.data["version"] = 19
    telescope.system["afocalImageSpace"] = True
    telescope.system["surfaces"][1]["thickness"] += 2
    telescope.data["optimization"] = {
        "variables": [{"parameter": 1, "surface": 1, "lower": 130, "upper": 160, "step": .25}],
        "operands": [
            {"kind": k, "field": 0, "target": target, "scale": scale, "weight": 1,
             "frequency": 50, "surface": 0, "height": 1}
            for k, target, scale in ((13, 0, 1), (14, -2, .02), (15, -2, .02))
        ],
        "iterations": 35, "pupilGrid": 9, "minimumThroughput": .85,
        "refocus": False, "algorithm": 0, "starts": 1, "allFieldsFocus": False,
    }
    before = telescope.analyze(pupil_grid=9)
    fit = telescope.optimize()
    after = telescope.analyze(pupil_grid=9)
    assert fit["after"] < fit["before"] and after["fields"][0]["rms_arcmin"] < before["fields"][0]["rms_arcmin"]
    assert abs(telescope.angular_scale()["matrix"][1][1] + 2) < .005
    saved = Path(location) / "angular.optcad"
    telescope.save(saved)
    assert Project.load(saved, executable=binary).data == telescope.data
print("Angular optimization, output units, and format 19 round-trip passed")

def rejected(call, message):
    try:
        call()
    except OpticalCADError as error:
        assert message in str(error), str(error)
    else:
        raise AssertionError("Expected calculation or validation to reject the input")

audit = Project.load(root / "examples/singlet.optcad", executable=binary)
audit.system["wavelengths"] = [[.5875618, 1.0]]
audit.system["primary"] = 0
reference = audit.analyze(pupil_grid=9)["fields"][0]
for weight in (1e-305, 1e307):
    audit.system["wavelengths"][0][1] = weight
    result = audit.analyze(pupil_grid=9)["fields"][0]
    assert result["spot_status"] == "ok"
    assert math.isclose(result["rms_mm"], reference["rms_mm"], rel_tol=1e-13)
audit.system["wavelengths"][0][1] = 1

audit.data["version"] = 15
audit.system["surfaces"][0]["coating"] = {
    "layers": [{"material": "FUSED_SILICA", "thicknessNm": 100, "extinction": 0}]
}
audit.set_thermal_study([("Reference", 20, 101.325, 1), ("Warm", 45, 101.325, 1)])
spot = audit.analyze(pupil_grid=9)["fields"][0]
thermal = audit.optimize_thermal_geometry(objective="spot_rms", pupil_grid=9, iterations=1, apply=False)
assert math.isclose(thermal["fields"][0]["before_rms_spot_um"], spot["rms_mm"] * 1000, rel_tol=1e-10)

audit.system["surfaces"][-1]["thickness"] = .1
audit.system["defocus"] = 0
audit.set_thermal_study([("Hot", 60, 101.325, 1)], air_gap_ppm_k=0, sensor_motion_um_per_k=-10,
                        minimum_motion_um_per_k=-10, maximum_motion_um_per_k=-10)
before = json.dumps(audit.data, sort_keys=True)
rejected(audit.fit_thermal_compensation, "Экран пересекает")
assert json.dumps(audit.data, sort_keys=True) == before
audit.set_thermal_study([("Hot", 60, 101.325, 1)], air_gap_ppm_k=0, sensor_motion_um_per_k=0,
                        minimum_motion_um_per_k=-10, maximum_motion_um_per_k=0)
assert -2.5 <= audit.fit_thermal_compensation()["after_motion_um_per_k"] <= 0

incompatible = Project.load(root / "examples/dls_focus.optcad", executable=binary)
incompatible.data["version"] = 19
incompatible.system["afocalImageSpace"] = True
rejected(incompatible.validate, "афокальном")
with tempfile.TemporaryDirectory() as location:
    filename = Path(location) / "invalid.optcad"
    rejected(lambda: incompatible.save(filename), "афокальном")
    assert not filename.exists()

tir = Project.load(root / "examples/singlet.optcad", executable=binary)
tir.data["version"] = 14
tir.system.update(fields=[[0, 0, 1]], pupilDiameter=9.408, rayAiming=1)
tir.system["surfaces"][0].update(radius=12, thickness=10, material="N-SF66")
tir.system["surfaces"][1].update(radius=-8, thickness=15)
field = tir.analyze(pupil_grid=33)["fields"][0]
assert field["spot_status"] == "trace_failed" and .85 <= field["survived"] / field["launched"] < .9
assert field["rms_mm"] is None
tir.data.setdefault("workspace", {})["zemaxImport"] = {"warnings": ["Проверить модель"]}
partial = tir.analyze(pupil_grid=33)
field = partial["fields"][0]
assert partial["experimental"] and partial["import_warnings"] == ["Проверить модель"]
assert field["spot_status"] == "partial" and math.isfinite(field["rms_mm"]) and field["analysis_warning"]
del tir.data["workspace"]["zemaxImport"]
tir.data["optimization"] = {
    "variables": [{"parameter": 7, "surface": 0, "lower": -1, "upper": 1, "step": .1}],
    "operands": [{"kind": 0, "field": 0, "target": 0, "scale": 1, "weight": 1,
                  "frequency": 50, "surface": 0, "height": 1}],
    "iterations": 1, "pupilGrid": 33, "minimumThroughput": .85,
    "refocus": False, "algorithm": 1, "starts": 1, "allFieldsFocus": False,
}
rejected(tir.analyze_configurations, "Недостоверное пятно")
rejected(tir.optimize, "Недостоверное пятно")
print("1.9 audit: spectral scale, coating, screen motion, plan validation and unreliable spot merit passed")

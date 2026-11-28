"""Accept the deployed app from a fresh directory with developer paths removed.

Usage: python verify_installation.py /path/to/install /path/to/report.json
Works on the macOS ZIP and the Windows portable installation directory.
"""
import configparser
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

source, report = (Path(value).resolve() for value in sys.argv[1:3])
with tempfile.TemporaryDirectory(prefix="opticalcad-installation-") as temporary:
    base = Path(temporary)
    if sys.platform == "darwin":
        archives = sorted(source.glob("OpticalCAD-*-macOS-arm64.zip"), key=lambda p: p.stat().st_mtime)
        if not archives:
            raise RuntimeError("Full macOS release ZIP missing")
        subprocess.run(["ditto", "-x", "-k", str(archives[-1]), str(base)], check=True)
        package = next(base.glob("OpticalCAD-*"))
        executable = package / "optical_cad.app/Contents/MacOS/optical_cad"
        batch = executable.with_name("optics_batch")
        subprocess.run([sys.executable, str(Path(__file__).with_name("verify_macos_package.py")),
                        str(package / "optical_cad.app")], check=True)
    else:
        archives = sorted(source.glob("OpticalCAD-*-Windows-x64.zip"), key=lambda p: p.stat().st_mtime)
        if not archives: raise RuntimeError("Full Windows portable ZIP missing")
        shutil.unpack_archive(archives[-1], base)
        package = next(base.glob("OpticalCAD-*"))
        executable = package / "bin/optical_cad.exe"
        batch = package / "bin/optics_batch.exe"
        config = configparser.ConfigParser()
        config.read(executable.with_name("qt.conf"), encoding="utf-8")
        prefix = executable.parent / config.get("Paths", "Prefix", fallback=".")
        plugins = prefix / config.get("Paths", "Plugins", fallback="plugins")
        for name in ("qwindows.dll", "qoffscreen.dll"):
            if not (plugins / "platforms" / name).is_file():
                raise RuntimeError(f"Windows archive missing platform plugin: {name}")
        for name in ("Qt6Core.dll", "Qt6Gui.dll", "Qt6Widgets.dll"):
            if not executable.with_name(name).is_file():
                raise RuntimeError(f"Windows archive missing runtime: {name}")
    environment = {key: value for key, value in os.environ.items()
                   if not key.startswith(("QT_", "DYLD_", "QML", "OPTICALCAD_", "PYTHONPATH"))}
    environment["QT_QPA_PLATFORM"] = "offscreen"
    environment["OPTICALCAD_PYTHON"] = sys.executable
    (base / "home").mkdir()
    environment["XDG_CONFIG_HOME"] = str(base / "home/config")
    environment["XDG_CACHE_HOME"] = str(base / "home/cache")
    if sys.platform == "win32":
        system = Path(os.environ["SystemRoot"])
        environment["PATH"] = str(system / "System32") + os.pathsep + str(system)
        environment["QT_QPA_FONTDIR"] = str(system / "Fonts")
        environment["USERPROFILE"] = str(base / "home")
        environment["APPDATA"] = str(base / "home/appdata")
        environment["LOCALAPPDATA"] = str(base / "home/localappdata")
    else:
        environment["PATH"] = "/usr/bin:/bin"
    gui_report = base / "gui-acceptance.json"
    qt_root = None
    # Only hide the SDK installed by this ephemeral GitHub Actions job.
    # QT_ROOT_DIR is the documented output of jurplel/install-qt-action.
    if os.environ.get("GITHUB_ACTIONS") == "true":
        qt_root = Path(os.environ["QT_ROOT_DIR"]).resolve()
        hidden = qt_root.with_name(qt_root.name + "-acceptance-hidden")
        qt_root.rename(hidden)
    result = {"ok": False, "platform": sys.platform, "qt_sdk_hidden": qt_root is not None}
    try:
        try:
            completed = subprocess.run([str(executable), "--verify-installation", str(gui_report)],
                                       env=environment, cwd=base, capture_output=True, text=True, timeout=150)
            result.update(json.loads(gui_report.read_text(encoding="utf-8")) if gui_report.exists() else {
                "ok": False, "error": "Deployed GUI did not write its report"})
            result.update(returncode=completed.returncode, output=completed.stdout + completed.stderr)
            if completed.returncode or not result.get("ok"):
                raise RuntimeError("Deployed GUI acceptance failed")
            # Keep the development SDK hidden for the batch executable as well.
            sys.path.insert(0, str(package / "scripts"))
            from opticalcad import Project
            examples = sorted((package / "examples").glob("*.optcad"))
            if len(examples) != 21:
                raise RuntimeError(f"Expected 21 examples, found {len(examples)}")
            for path in examples:
                project = Project.load(path, executable=batch)
                if not project.validate():
                    raise RuntimeError(f"Invalid packaged example: {path.name}")
            result["examples_validated"] = len(examples)
            project = Project.load(package / "examples/aspheric_singlet.optcad", executable=batch)
            if abs(sum(project.diffraction(size=32)["psf"]) - 1) >= 1e-10:
                raise RuntimeError("Packaged diffraction is not normalized")
            result["batch_diffraction"] = True
            dls=Project.load(package / "examples/dls_focus.optcad",executable=batch)
            optimized=dls.optimize()
            if optimized["algorithm"]!=1 or len(optimized["starts"])!=3 or not optimized["after"]<optimized["before"]:
                raise RuntimeError("Packaged DLS optimization did not improve the example")
            dls.save(base / "optimized.optcad")
            if Project.load(base / "optimized.optcad",executable=batch).data!=dls.data:
                raise RuntimeError("Optimized format 8 project did not reopen exactly")
            dls.autofocus(all_fields=True,pupil_grid=9)
            result["batch_dls"]=True
            for name in ("folded_mirror","coordinate_group","afocal_telescope"):
                model=Project.load(package / f"examples/{name}.optcad",executable=batch)
                if not model.analyze(pupil_grid=9)["fields"][0]["survived"]:raise RuntimeError("Coordinate example has no rays")
                first=model.first_order()
                if name=="afocal_telescope" and (not first["afocal"] or abs(first["matrix"][2][2]+2)>1e-5):raise RuntimeError("Afocal transfer failed")
                model.save(base/f"{name}.optcad")
                if Project.load(base/f"{name}.optcad",executable=batch).data!=model.data:raise RuntimeError("Coordinate example did not reopen")
            result["batch_coordinates"]=True
            for name in ("cylindrical_lens","toroidal_lens","obscured_aperture"):
                model=Project.load(package/f"examples/{name}.optcad",executable=batch)
                if not model.analyze(pupil_grid=9)["fields"][0]["survived"]:raise RuntimeError("Shape example has no surviving rays")
                if len(model.first_order()["matrix"])!=4:raise RuntimeError("Shape first order unavailable")
                model.save(base/f"{name}.optcad")
                if Project.load(base/f"{name}.optcad",executable=batch).data!=model.data:raise RuntimeError("Format 10 did not reopen exactly")
            result["batch_shapes"]=True
            states=Project.load(package/"examples/conjugates_tolerances.optcad",executable=batch)
            if len(states.analyze_configurations()["states"])!=3:raise RuntimeError("Configuration analyses unavailable")
            states.data["tolerance"]["samples"]=4
            states.data["tolerance"]["compensationIterations"]=4
            tolerance=states.tolerances()
            if tolerance["after"]["total"]!=4:raise RuntimeError("Monte Carlo sample count differs")
            specimen=states.tolerance_sample(tolerance["samples"][0],state=1)
            specimen.save(base/"manufactured.optcad")
            if Project.load(base/"manufactured.optcad",executable=batch).data!=specimen.data:raise RuntimeError("Manufactured specimen did not reopen")
            free=Project.load(package/"examples/xy_freeform.optcad",executable=batch)
            if not free.analyze(pupil_grid=9)["fields"][0]["survived"]:raise RuntimeError("Freeform has no geometric rays")
            result["batch_studies"]=True
            zemax_source = package / "examples/zemax/singlet.zmx"
            zemax = Project.import_zemax(zemax_source, executable=batch)
            if len(zemax.system["surfaces"]) != 2 or zemax.analyze(pupil_grid=9)["efl_mm"] <= 0:
                raise RuntimeError("Packaged Zemax import failed")
            native_zemax = base / "zemax-cli.optcad"
            subprocess.run([str(executable), "--import-zemax", str(zemax_source),
                            "--save-project", str(native_zemax)],
                           env=environment, cwd=base, check=True, timeout=60)
            if Project.load(native_zemax, executable=batch).data != zemax.data:
                raise RuntimeError("Installed CLI Zemax import did not preserve the project")
            if not (package / "docs/ZEMAX_13_RU.md").is_file():
                raise RuntimeError("Zemax import guide missing from package")
            result["batch_zemax"] = True
            thermal = Project.load(package / "examples/singlet.optcad", executable=batch)
            catalog = base / "каталог AGF.agf"
            catalog.write_text(
                "NM ACCEPTANCE_GLASS 1 0 1.5 60\nCD 2.25 0 0 0 0 0\nLD .4 .85\n"
                "TD 1e-6 0 0 0 0 .14 25\nED 10 0 2.5 0 0\nIT .4 .8 10\nIT .75 .8 10\n",
                encoding="utf-16",
            )
            thermal.import_agf(catalog)
            thermal.system["surfaces"][0]["material"] = "ACCEPTANCE_GLASS"
            thermal.set_thermal_study([("Холод", 0, 103, 1), ("Нагрев", 40, 99, 1)])
            transmission = thermal.material_transmission("ACCEPTANCE_GLASS", .55, 20)["transmission"]
            if abs(transmission - .64) > 1e-12:
                raise RuntimeError("Installed batch did not reproduce AGF bulk transmission")
            fitted = thermal.optimize_thermal_geometry(efl_tolerance_mm=.5)
            if fitted["after"]["rms_focus_um"] >= fitted["before"]["rms_focus_um"]:
                raise RuntimeError("Installed thermal geometry optimization did not improve the example")
            source_efl = fitted["before"]["nominal_efl_mm"]
            if any(abs(value - source_efl) > .5 for value in fitted["after"]["primary_efl_by_state_mm"]):
                raise RuntimeError("Installed thermal optimization exceeded the EFL bound")
            optimized_thermal = base / "термооптимизация.optcad"
            thermal.save(optimized_thermal)
            reopened = Project.load(optimized_thermal, executable=batch)
            if reopened.data != thermal.data or reopened.data["version"] != 17:
                raise RuntimeError("Installed batch failed to reopen thermal geometry and catalog data")
            result["batch_thermal_geometry"] = True
        except subprocess.TimeoutExpired as error:
            def decoded(value):
                return value.decode("utf-8", errors="replace") if isinstance(value, bytes) else value or ""
            result.update(ok=False, returncode=-1, error="Deployed GUI timed out after 150 seconds",
                          output=decoded(error.stdout) + decoded(error.stderr))
        except Exception as error:
            result.update(ok=False, error=str(error))
    finally:
        if qt_root is not None:
            hidden.rename(qt_root)
        report.parent.mkdir(parents=True, exist_ok=True)
        report.write_text(json.dumps(result, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    if not result.get("ok"):
        raise RuntimeError(result)
    print(f"Installation accepted on {sys.platform}: GUI editing, undo/redo, save/reopen, Python and descendant cancellation; 21 examples, shapes/apertures, local coordinates, DLS, spectral diffraction, Zemax import and thermal geometry")

"""Optical CAD Python API. Millimetres, micrometres, watts; no third-party modules.

Set OPTICALCAD_BATCH to the optics_batch executable, or pass executable=.
The same C++ project loader and calculations are used by the desktop application.
"""
from __future__ import annotations
import base64
import copy
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

class OpticalCADError(RuntimeError):
    pass

def _executable():
    configured = os.environ.get("OPTICALCAD_BATCH")
    if configured:
        return configured
    root = Path(__file__).resolve().parent.parent
    for candidate in (root / "optical_cad.app/Contents/MacOS/optics_batch",
                      root / "bin/optics_batch.exe", root / "bin/optics_batch",
                      root / "build/optics_batch", root / "build/Release/optics_batch.exe"):
        if candidate.is_file():
            return str(candidate)
    found = shutil.which("optics_batch")
    if found:
        return found
    raise OpticalCADError("Set OPTICALCAD_BATCH to the optics_batch executable")

class Project:
    def __init__(self, data, *, executable=None, timeout=120):
        self.data = copy.deepcopy(data)
        self.executable = str(executable or _executable())
        self.timeout = timeout

    @classmethod
    def load(cls, path, **kwargs):
        result = cls(json.loads(Path(path).read_text(encoding="utf-8")), **kwargs)
        result.validate()
        return result

    @classmethod
    def import_geopter(cls, path, **kwargs):
        project = cls({}, **kwargs)
        project.data = project._request("import_geopter", data=json.loads(Path(path).read_text(encoding="utf-8")))["project"]
        return project

    @classmethod
    def import_zemax(cls, path, **kwargs):
        """Import a centered sequential .ZMX prescription; see docs/ZEMAX_13_RU.md."""
        raw = Path(path).read_bytes()
        if raw.startswith((b"\xff\xfe", b"\xfe\xff")):
            encoding = "utf-16"
        elif len(raw) > 1 and raw[1] == 0:
            encoding = "utf-16-le"
        elif raw[:1] == b"\x00":
            encoding = "utf-16-be"
        else:
            encoding = "utf-8-sig"
        project = cls({}, **kwargs)
        project.data = project._request("import_zemax", data=raw.decode(encoding))["project"]
        return project

    @property
    def system(self):
        return self.data["sequential"]

    @property
    def scene(self):
        return self.data["nonsequential"]

    def _request(self, operation, **options):
        request = {"operation": operation, "project": self.data, "options": options}
        if operation in ("import_geopter", "import_zemax"):
            request["data"] = options["data"]
        process = subprocess.run([self.executable], input=json.dumps(request, allow_nan=False),
                                 text=True, encoding="utf-8", capture_output=True, timeout=self.timeout)
        try:
            response = json.loads(process.stdout)
        except ValueError as error:
            raise OpticalCADError(process.stderr or "Batch process returned invalid JSON") from error
        if process.returncode or not response.get("ok"):
            message = response.get("error", process.stderr)
            if response.get("analysis_warning"):
                message += " · " + response["analysis_warning"]
            raise OpticalCADError(message)
        result = response["result"]
        if "project" in result:
            self.data = result["project"]
        return result

    def validate(self):
        return self._request("validate")["valid"]

    def analyze(self, *, pupil_grid=17):
        return self._request("analyze", pupil_grid=pupil_grid)

    def diffraction(self, *, field=0, size=64, pupil_grid=None):
        return self._request("diffraction", field=field, size=size, pupil_grid=pupil_grid or size // 2 + 1)

    def wavefront(self, *, field=0, pupil_grid=17):
        return self._request("wavefront", field=field, pupil_grid=pupil_grid)

    def autofocus(self, *, all_fields=False, pupil_grid=17):
        return self._request("autofocus", all_fields=all_fields, pupil_grid=pupil_grid)["image_z_mm"]

    def first_order(self, *, step=1e-5):
        return self._request("first_order", step=step)

    def angular_scale(self, *, field=0):
        """Return the primary chief direction and its angular magnification matrix."""
        return self._request("angular_scale", field=field)

    def optimize(self):
        return self._request("optimize")

    def analyze_configurations(self):
        return self._request("analyze_configurations")

    def optimize_configurations(self):
        return self._request("optimize_configurations")

    def tolerances(self):
        return self._request("tolerances")

    def tolerance_sample(self, sample, *, state=0):
        result = self._request("tolerance_sample", deltas=sample["deltas"], corrections=sample["corrections"], state=state)
        return Project(result["sample_project"], executable=self.executable, timeout=self.timeout)

    def trace_scene(self):
        return self._request("trace_scene")

    def film_response(self, element, *, wavelength_um, incident_index, exit_index,
                      angle_degrees=0, scene=False, reverse=False):
        """R/T/A and complex Jones amplitudes of the film stack for each polarization."""
        return self._request("film_response", element=element, wavelength_um=wavelength_um,
                             incident_index=incident_index, exit_index=exit_index,
                             angle_degrees=angle_degrees, scene=scene, reverse=reverse)

    def thermal_focus(self, temperatures_c, *, pressure_kpa=101.325, air_gap_ppm_k=0):
        """Paraxial focus at each wavelength and temperature."""
        return self._request("thermal_focus", temperatures_c=list(temperatures_c),
                             pressure_kpa=pressure_kpa, air_gap_ppm_k=air_gap_ppm_k)

    def import_agf(self, path):
        """Add or replace materials using a manufacturer AGF catalog."""
        path = Path(path)
        with path.open("rb") as source:
            data = source.read(10 * 1024 * 1024 + 1)
        if len(data) > 10 * 1024 * 1024:
            raise OpticalCADError("AGF catalog exceeds 10 MB")
        self._request("import_agf", catalog_base64=base64.b64encode(data).decode("ascii"), source=path.name)

    def material_transmission(self, material, wavelength_um, length_mm):
        """Internal transmission for a physical path length in the material."""
        return self._request("material_transmission", material=material, wavelength_um=wavelength_um,
                             length_mm=length_mm)

    def thermal_study(self, *, configuration=None):
        """Compare the saved temperature/pressure cases against their nominal focus."""
        options = {} if configuration is None else {"configuration": configuration}
        return self._request("thermal_study", **options)

    def set_thermal_study(self, states, *, air_gap_ppm_k=0, sensor_motion_um_per_k=0,
                          minimum_motion_um_per_k=-20, maximum_motion_um_per_k=20):
        """Store cases specified as (name, temperature C, pressure kPa, weight)."""
        candidate = Project(self.data, executable=self.executable, timeout=self.timeout)
        candidate.data["version"] = max(candidate.data["version"], 16)
        candidate.data["thermalStudy"] = {
            "states": [{"name": name, "temperatureC": temperature, "pressureKPa": pressure,
                        "weight": weight} for name, temperature, pressure, weight in states],
            "airGapPpm": air_gap_ppm_k, "sensorMotionUmPerK": sensor_motion_um_per_k,
            "minimumMotionUmPerK": minimum_motion_um_per_k,
            "maximumMotionUmPerK": maximum_motion_um_per_k,
        }
        candidate.validate()
        self.data = candidate.data

    def fit_thermal_compensation(self, *, configuration=None):
        """Fit and save sensor travel in the project. Returns before/after drift."""
        options = {} if configuration is None else {"configuration": configuration}
        return self._request("fit_thermal_compensation", **options)

    def optimize_thermal_geometry(self, *, variables=None, efl_tolerance_mm=None, iterations=None,
                                  fit_sensor_motion=True, apply=True, objective="paraxial_focus",
                                  pupil_grid=None, minimum_survival=None):
        """Optimize paraxial focus or polychromatic spot RMS across thermal states."""
        options = {"fit_sensor_motion": fit_sensor_motion, "apply": apply, "objective": objective}
        if variables is not None:
            options["variables"] = list(variables)
        if efl_tolerance_mm is not None:
            options["efl_tolerance_mm"] = efl_tolerance_mm
        if iterations is not None:
            options["iterations"] = iterations
        if pupil_grid is not None:
            options["pupil_grid"] = pupil_grid
        if minimum_survival is not None:
            options["minimum_survival"] = minimum_survival
        return self._request("optimize_thermal_geometry", **options)

    def save(self, path):
        self.validate()
        _atomic_json(path, self.data)

    def export_geopter(self, path):
        _atomic_json(path, self._request("export_geopter")["data"])

    def report(self, path, *, pupil_grid=17):
        """Write a deterministic JSON calculation report; no wall-clock metadata."""
        result = self.analyze(pupil_grid=pupil_grid)
        _atomic_json(path, result)
        return result

def _atomic_json(path, data):
    path = Path(path)
    temporary = None
    try:
        with tempfile.NamedTemporaryFile(mode="w", encoding="utf-8", dir=path.parent,
                                         prefix=path.name + ".", suffix=".tmp", delete=False) as stream:
            temporary = stream.name
            json.dump(data, stream, ensure_ascii=False, indent=2, allow_nan=False)
            stream.write("\n")
        os.replace(temporary, path)
    finally:
        if temporary and os.path.exists(temporary):
            os.unlink(temporary)

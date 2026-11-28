"""Real Zemax 13 files supplied by the user; independently check every surface."""
import hashlib
import json
import math
from pathlib import Path
import sys
import tempfile

binary, root = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
sys.path.insert(0, str(root / 'scripts'))
from opticalcad import Project

def prescription(path):
    rows = []
    for line in path.read_text(encoding='utf-16').splitlines():
        parts = line.split()
        if not parts:
            continue
        if parts[0] == 'SURF':
            rows.append({'number': int(parts[1]), 'material': 'AIR'})
        elif rows and parts[0] in ('CURV', 'DISZ', 'DIAM', 'GLAS'):
            rows[-1][parts[0]] = parts[1]
            if parts[0] == 'GLAS':
                rows[-1]['material'] = parts[1]
        elif rows and parts[0] == 'STOP':
            rows[-1]['stop'] = True
    return rows

def close(a, b):
    assert math.isclose(a, b, rel_tol=2e-13, abs_tol=1e-11), (a, b)

report = []
with tempfile.TemporaryDirectory(prefix='zemax-files-') as temporary:
    output = Path(sys.argv[3]) if len(sys.argv) > 3 else Path(temporary)
    output.mkdir(parents=True, exist_ok=True)
    for name, numbers in [('Afocal Riflescope.ZMX', list(range(1, 18))),
                          ('Example 1, A singlet eyepiece.ZMX', [2, 3, 4])]:
        source = root / 'tests/data/zemax' / name
        original_hash = hashlib.sha256(source.read_bytes()).hexdigest()
        original = prescription(source)
        p = Project.import_zemax(source, executable=binary)
        s = p.system
        metadata = p.data['workspace']['zemaxImport']
        assert metadata['sourceSurfaceNumbers'] == numbers
        assert len(s['surfaces']) == len(numbers)
        for index, number in enumerate(numbers):
            row, actual = original[number], s['surfaces'][index]
            curvature = float(row['CURV'])
            close(actual['radius'], 1 / curvature if curvature else 0)
            close(actual['semiDiameter'], float(row['DIAM']))
            assert actual['material'] == row['material']
            distance = float(row['DISZ'])
            close(actual['thickness'] + (s['defocus'] if index == len(numbers)-1 else 0), distance)
            if row.get('stop'):
                assert s['stop'] == index
        assert len(s['fields']) == len(s['wavelengths']) == 3
        assert s['primary'] == 1
        if name.startswith('Afocal'):
            assert metadata['afocalImageSpace'] and not metadata['virtualImage']
            close(s['pupilDiameter'], 16.002)
            close(s['objectDistance'], 0)
            close(sum(x['thickness'] for x in s['surfaces']), 380.51135755203)
        else:
            assert metadata['virtualImage'] and metadata['floatByStop']
            close(s['objectDistance'], 24)
            close(s['defocus'], -1000)
            # Independent air/BK7/air matrix before the physical stop.
            catalog = {m['name']: m for m in p.data['materials']}
            glass = catalog['BK7']
            w = .5875618
            n = math.sqrt(1 + sum(b*w*w/(w*w-c) for b,c in zip(glass['b'],glass['c'])))
            A, B, C, D = 1., 0., 0., 1.
            before = 1.
            for index in range(2):
                row = original[index+2]
                after = n if index == 0 else 1.
                power = (after-before)*float(row['CURV'])
                C -= power*A
                D -= power*B
                A += float(row['DISZ'])/after*C
                B += float(row['DISZ'])/after*D
                before = after
            close(s['pupilDiameter'], 5/abs(A+B/24))
        native = output / (source.stem + '.optcad')
        p.save(native)
        reopened = Project.load(native, executable=binary)
        assert reopened.data == p.data
        analysis = reopened.analyze(pupil_grid=5)
        if metadata['afocalImageSpace']:
            assert analysis['image_projection'] == 'afocal' and p.data['version'] == 19
            assert len(analysis['fields']) == len(s['fields'])
            assert all(f['rms_arcmin'] > 0 and 'rms_mm' not in f for f in analysis['fields'])
            assert 3.9 < reopened.angular_scale()['matrix'][0][0] < 4.1
            # Legacy contracts reported no fields; verify the new statistic with direct exit-ray samples.
            mono = Project(p.data, executable=binary)
            mono.system['wavelengths'] = [s['wavelengths'][s['primary']]]
            mono.system['primary'] = 0
            rays = mono._request('trace_rays', field=1, pupil_grid=9, respect_apertures=True)['rays']
            samples = [(math.degrees(math.atan(d[0]/d[2]))*60,
                        math.degrees(math.atan(d[1]/d[2]))*60, ray['power'])
                       for ray in rays if ray['complete'] for d in [ray['exit_direction_local']]]
            power = sum(w for _, _, w in samples)
            cx, cy = sum(x*w for x, _, w in samples)/power, sum(y*w for _, y, w in samples)/power
            rms = math.sqrt(sum(w*((x-cx)**2 + (y-cy)**2) for x,y,w in samples)/power)
            angular = mono.analyze(pupil_grid=9)['fields'][1]
            close(angular['rms_arcmin'], rms)
            close(angular['centroid_arcmin'][0], cx)
            close(angular['centroid_arcmin'][1], cy)
        else:
            assert analysis['image_projection'] == 'virtual'
            assert len(analysis['fields']) == len(s['fields'])
            assert analysis['fields'][0]['spot_status'] == 'ok'
            assert analysis['fields'][0]['rms_mm'] > 0
        assert 0 <= analysis['fields'][0]['opd_rms_mm'] < .01
        wave = reopened.wavefront(pupil_grid=17)
        assert wave['samples'] and 0 <= wave['rms_mm'] < .01
        diffraction = reopened.diffraction(size=32)
        close(sum(diffraction['psf']), 1)
        close(diffraction['mtf_x'][0], 1)
        suffix = 'arcmin' if metadata['afocalImageSpace'] else 'um'
        assert diffraction[f'pixel_{suffix}'] > 0 and len(diffraction['psf']) == 32**2
        # Real rays are traced through the physical elements independently of
        # an afocal or virtual image interpretation. Check each chief ray.
        traced = p._request('trace_rays', field=0, pupils=[[0, 0], [0, 1]])['rays']
        for ray in traced:
            assert len(ray['points_world_mm']) >= len(numbers)+1
            assert all(math.isfinite(value) for value in ray['exit_direction'])
        if metadata['floatByStop']:
            close(traced[1]['exit_point_mm'][1], 2.5)
            for ray in traced:
                assert ray['complete'] and ray['backward_image_projection']
                exit_point, direction = ray['exit_point_mm'], ray['exit_direction']
                travel = (analysis['image_z_mm'] - exit_point[2]) / direction[2]
                assert travel < 0
                for actual, origin, slope in zip(ray['image_mm'], exit_point, direction):
                    close(actual, origin + travel*slope)
        assert hashlib.sha256(source.read_bytes()).hexdigest() == original_hash
        report.append({'source': name, 'sha256': original_hash,
            'surfaces_checked': len(numbers), 'stop_zemax': numbers[s['stop']],
            'pupil_diameter_native_mm': s['pupilDiameter'], 'object_distance_mm': s['objectDistance'],
            'image_z_native_mm': analysis['image_z_mm'], 'efl_mm': analysis.get('efl_mm'),
            'prescription_check': 'passed', 'native_roundtrip': 'passed', 'physical_ray_trace': 'passed',
            'warnings': metadata['warnings'], 'projection': analysis['image_projection'],
            'opd_rms_mm': wave['rms_mm']})
    (output / 'verification.json').write_text(json.dumps(report, ensure_ascii=False, indent=2)+'\n', encoding='utf-8')
print('Two real Zemax 13 files: prescriptions, native roundtrip, angular/virtual spots and scalar wave optics passed')

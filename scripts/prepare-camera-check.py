#!/usr/bin/env python3
"""Prepare one measured screen and explicitly approximate tracking; never opens a camera.

Every position input is required. Camera depth and screen-normal orientation can
be estimates, and are always saved as approximate. The viewer template is generic.
"""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import shlex
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]


def finite(value):
    result = float(value)
    if not math.isfinite(result):
        raise argparse.ArgumentTypeError('a finite number is required')
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--intrinsics', type=Path, required=True)
    parser.add_argument('--surface-id', required=True)
    for name in ('screen-width-mm', 'screen-height-mm', 'camera-above-top-mm',
                 'camera-x-mm', 'camera-depth-mm', 'reference-eye-distance-m'):
        parser.add_argument('--'+name, type=finite, required=True)
    parser.add_argument('--assume-screen-normal', action='store_true', required=True)
    parser.add_argument('--output', type=Path, required=True, help='new private directory; existing paths refused')
    parser.add_argument('--device', default='/dev/video0')
    parser.add_argument('--port', type=int, default=8080)
    args = parser.parse_args()
    if not args.surface_id or args.screen_width_mm <= 0 or args.screen_height_mm <= 0:
        parser.error('nonempty surface ID and positive measured screen dimensions are required')
    if args.camera_above_top_mm < 0 or args.reference_eye_distance_m <= .05:
        parser.error('camera-above-top-mm must be nonnegative; reference eye must be more than .05m in front of screen')
    if not 1 <= args.port <= 65535:
        parser.error('port must be 1..65535')
    width, height = args.screen_width_mm/1000, args.screen_height_mm/1000
    if width == 0 or height == 0:
        parser.error('screen dimensions underflow in metres')
    ratio = height/width
    if not math.isfinite(ratio) or not 8/960 <= ratio <= 8192/960:
        parser.error('screen aspect ratio is unsupported at the chosen 960px output width')
    output_width, output_height = 960, math.floor(960*ratio+.5)
    camera = args.intrinsics.resolve()
    if not camera.is_file():
        parser.error('actual intrinsics file is absent')
    for name in ('portal', 'portal-calibrate'):
        if not os.access(ROOT/'build'/name, os.X_OK):
            parser.error('build binaries with make all first')
    out = args.output.absolute()
    os.umask(0o077)
    try:
        out.mkdir(mode=0o700, parents=True, exist_ok=False)
    except FileExistsError:
        parser.error('output already exists; choose a new directory')
    source_hash = hashlib.sha256(camera.read_bytes()).hexdigest()
    report = {
        'schema_version': 1, 'scope': 'approximate_one_screen_camera_check', 'result': 'preparing',
        'calibration_status': 'approximate', 'personal_scale_measured': False,
        'orientation_assumption': 'unmirrored camera looking toward viewer along screen normal',
        'camera_position_inputs_m': [args.camera_x_mm/1000,
                                     height/2+args.camera_above_top_mm/1000, args.camera_depth_mm/1000],
        'reference_eye_is_design_setting': True, 'source_intrinsics': str(camera),
        'source_intrinsics_sha256': source_hash,
        'inputs': {k: str(v) if isinstance(v, Path) else v for k,v in vars(args).items()},
        'camera_opened': False, 'hardware_or_physical_acceptance': False
    }
    try:
        layout = {
            'schema_version': 1, 'calibration_status': 'approximate',
            'world_anchor': 'initial_'+args.surface_id+'_center_fixed',
            'reference_eye_world_m': [0,0,args.reference_eye_distance_m], 'min_eye_distance_m': .05,
            'max_surface_count': 8,
            'quality': {'policy': 'fixed_per_surface', 'internal_scale': .5,
                        'total_internal_pixel_budget': math.floor(output_width*.5+.5)*math.floor(output_height*.5+.5)},
            'surfaces': [{'id': args.surface_id, 'bottom_left_m': [-width/2,-height/2,0],
                          'bottom_right_m': [width/2,-height/2,0], 'top_left_m': [-width/2,height/2,0],
                          'output_width_px': output_width, 'output_height_px': output_height, 'enabled': True}],
            'adjacency': []
        }
        (out/'screens.json').write_text(json.dumps(layout, indent=2)+'\n')
        calibrate = str(ROOT/'build/portal-calibrate')
        position = report['camera_position_inputs_m']
        commands = [
            [calibrate, 'manual-extrinsics', '--camera', str(camera),
             '--position-x-m', str(position[0]), '--position-y-m', str(position[1]),
             '--position-z-m', str(position[2]), '--assume-screen-normal', '--output', str(out/'extrinsics.yml')],
            [calibrate, 'template', '--kind', 'viewer', '--output', str(out/'viewer.yml')],
            [calibrate, 'combine', '--camera', str(camera), '--extrinsics', str(out/'extrinsics.yml'),
             '--viewer', str(out/'viewer.yml'), '--output', str(out/'tracking.yml')],
            [str(ROOT/'build/portal'), '--config', str(out/'screens.json'), '--check-config']
        ]
        with (out/'prepare.log').open('w') as log:
            for command in commands:
                subprocess.run(command, cwd=ROOT, stdout=log, stderr=subprocess.STDOUT, check=True)
        if hashlib.sha256(camera.read_bytes()).hexdigest() != source_hash:
            raise RuntimeError('source intrinsics changed during preparation')
        # Fresh run output on every launch. All static paths use shell quoting;
        # no camera/model is opened by preparation or automated checks.
        launch = ['bash', str(ROOT/'scripts/run.sh'), '--config', str(out/'screens.json'),
                  '--mode', 'camera', '--device', args.device, '--capture-fps', '30',
                  '--model', str(ROOT/'local/models/face_detection_yunet_2022mar.onnx'),
                  '--model-manifest', str(ROOT/'local/models/yunet.manifest'),
                  '--camera-calibration', str(out/'tracking.yml'), '--scene', 'calibration_grid',
                  '--render-mode', 'preview', '--frames', '0', '--serve', '--port', str(args.port)]
        launch_text = ('#!/usr/bin/env bash\nset -o pipefail\n'
                       'PORTAL_CAMERA_RUN="$(mktemp -d '+shlex.quote(str(out/'run.XXXXXXXX'))+')"\n'
                       'if [ -z "$PORTAL_CAMERA_RUN" ]; then exit 1; fi\n'
                       +shlex.join(launch)+' --record "$PORTAL_CAMERA_RUN/eye.csv" --output "$PORTAL_CAMERA_RUN"'
                       ' 2>&1 | tee "$PORTAL_CAMERA_RUN/app.log"\n'
                       'PORTAL_CAMERA_EXIT="${PIPESTATUS[0]}"\n'
                       'printf \'%s\\n\' "$PORTAL_CAMERA_EXIT" > "$PORTAL_CAMERA_RUN/exit-code.txt"\n'
                       'printf \'終了コード: %s\\n保存先: %s\\n\' "$PORTAL_CAMERA_EXIT" "$PORTAL_CAMERA_RUN"\n'
                       'exit "$PORTAL_CAMERA_EXIT"\n')
        (out/'launch.sh').write_text(launch_text)
        subprocess.run(['bash', '-n', str(out/'launch.sh')], check=True)
        report['result'] = 'prepared'
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        report['result'] = 'fail'
        report['diagnostic'] = str(error)
        print('Preparation failed; inspect '+str(out/'prepare.log'), file=sys.stderr)
    (out/'preparation.json').write_text(json.dumps(report, ensure_ascii=False, indent=2)+'\n')
    if report['result'] != 'prepared':
        return 1
    print('Prepared approximate camera check; no camera opened: '+str(out))
    print('Orientation and camera-depth input are approximate; viewer uses a generic unmeasured face model.')
    print('Launch explicitly with: bash '+shlex.quote(str(out/'launch.sh')))
    print(f'Ubuntu browser: http://127.0.0.1:{args.port}/view/'+args.surface_id)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())

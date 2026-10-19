#!/usr/bin/env python3
"""Read an existing camera eye.csv while the user holds near/far poses; never opens a camera."""
import argparse
from collections import Counter, deque
import csv
import json
import math
import os
from pathlib import Path
import statistics
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]


def active_log(port):
    found = []
    for p in Path('/proc').iterdir():
        if not p.name.isdigit():
            continue
        try:
            if p.stat().st_uid != os.getuid():
                continue
            args = (p/'cmdline').read_bytes().decode().split('\0')
            if Path(args[0]).name != 'portal' or '--record' not in args:
                continue
            if args[args.index('--mode')+1] != 'camera' or int(args[args.index('--port')+1]) != port:
                continue
            log = Path(args[args.index('--record')+1])
            found.append(log if log.is_absolute() else (p/'cwd').resolve()/log)
        except (OSError, ValueError, IndexError, UnicodeError):
            continue
    if len(found) != 1:
        raise ValueError('Expected one running camera process on this port; specify --eye-log PATH if needed')
    return found[0]


def rows(path):
    with path.open() as f:
        complete = (line for line in f if line.endswith('\n'))
        return list(deque((r for r in csv.DictReader(complete) if None not in r and None not in r.values()), maxlen=2000))


def compare(near, far):
    accepted = [[r for r in phase if r['accepted'] == '1' and math.isfinite(float(r['raw_z_m']))]
                for phase in (near, far)]
    report = {'scope': 'one screen with assumed camera along world +Z; depth sign only, not calibration',
              'accepted_counts': [len(r) for r in accepted], 'result': 'inconclusive',
              'near_z_less_than_far_z': None}
    if min(report['accepted_counts']) < 5:
        report['reason'] = 'fewer than five accepted observations in a pose'
        return report
    sessions = {(r['target_generation'], r['calibration_generation']) for phase in accepted for r in phase}
    if len(sessions) != 1:
        report['reason'] = 'target or calibration changed; repeat both poses in the same session'
        return report
    medians = [statistics.median(float(r['raw_z_m']) for r in phase) for phase in accepted]
    report['median_raw_world_z_m'] = medians  # Private output only; omit from the shared console summary.
    if abs(medians[1]-medians[0]) < .01:
        report['reason'] = 'depth change below 1cm; sign is inconclusive'
    else:
        report['near_z_less_than_far_z'] = medians[0] < medians[1]
        report['result'] = 'expected_direction' if medians[0] < medians[1] else 'opposite_direction'
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--eye-log', type=Path)
    parser.add_argument('--port', type=int, default=8081)
    parser.add_argument('--assume-screen-normal', action='store_true', required=True)
    parser.add_argument('--seconds', type=float, default=5)
    parser.add_argument('--settle-seconds', type=float, default=3)
    args = parser.parse_args()
    if not 1 <= args.port <= 65535 or not .01 <= args.seconds <= 30 or not 0 <= args.settle_seconds <= 30:
        parser.error('invalid port or finite duration limits')
    path = args.eye_log or active_log(args.port)
    os.umask(0o077)
    (ROOT/'local').mkdir(exist_ok=True)
    out = Path(tempfile.mkdtemp(prefix='ubuntu-depth-sign-', dir=ROOT/'local'))
    phases = []
    for label in ('少し近い位置', 'そこから少し離れた位置'):
        print(f'顔を正面に保ち、{label}へゆっくり動いて静止してください。'
              f'{args.settle_seconds:g}秒後に{args.seconds:g}秒採取します。', flush=True)
        time.sleep(args.settle_seconds)
        before = rows(path)
        sequence = int(before[-1]['sequence']) if before else -1
        time.sleep(args.seconds)
        phase = [r for r in rows(path) if int(r['sequence']) > sequence]
        phases.append(phase)
        print('採取件数:', len(phase), '理由:', dict(Counter(r['rejection_reason'] or 'accepted' for r in phase)), flush=True)
    report = compare(*phases)
    (out/'result.json').write_text(json.dumps(report, ensure_ascii=False, indent=2)+'\n')
    print(json.dumps({k:v for k,v in report.items() if k != 'median_raw_world_z_m'}, ensure_ascii=False))
    print('私有の診断保存先:', out)
    return 0 if report['result'] == 'expected_direction' else 1


if __name__ == '__main__':
    try:
        raise SystemExit(main())
    except (OSError, ValueError, KeyError) as error:
        raise SystemExit('Depth check failed: '+str(error))

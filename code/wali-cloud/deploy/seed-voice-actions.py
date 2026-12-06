#!/usr/bin/env python3
"""Create calibration-bound drafts. Never execute or publish an action."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import time


def build_drafts(snapshot, device_id, profile='small'):
    if profile not in ('small', 'normal'):
        raise ValueError('Unknown motion profile')
    normal = profile == 'normal'
    nod_amplitude, shake_amplitude, brow_amplitude = (15, 20, 15) if normal else (3, 3, 3)
    speed = 40 if normal else 100
    shake_speed = 40 if normal else 80
    label = '常规试运行' if normal else '小幅试运行'
    channels = {ch['channel']: ch for ch in snapshot['channels']}
    def angle(ch, delta):
        c = channels[ch]
        return max(c['minimum'], min(c['maximum'], c['preset'] + delta))

    def step(targets, interval=speed):
        return {'targets': [{'channel': ch, 'angle': value, 'ms_per_degree': interval}
                            for ch, value in targets], 'hold_ms': 100}

    recipes = []
    if 6 in channels:
        c = channels[6]
        target = angle(6, nod_amplitude)
        if target == c['preset']:
            target = angle(6, -nod_amplitude)
        if target != c['preset']:
            recipes.append(('nod', '点头（' + label + '）', [step([(6, target)]), step([(6, c['preset'])])]))
    if 4 in channels:
        c = channels[4]
        steps = []
        for delta in (-shake_amplitude, shake_amplitude):
            target = angle(4, delta)
            if target != c['preset']:
                steps.extend([step([(4, target)], shake_speed), step([(4, c['preset'])], shake_speed)])
        if steps:
            recipes.append(('shake', '摇头（' + label + '）', steps))
    if 2 in channels and 3 in channels:
        targets = [(ch, angle(ch, delta)) for ch, delta in ((2, -brow_amplitude), (3, brow_amplitude))
                   if angle(ch, delta) != channels[ch]['preset']]
        if targets:
            recipes.append(('happy', '开心（' + ('常规眉毛试运行' if normal else '眉毛试运行') + '）', [step(targets), step([(ch, channels[ch]['preset']) for ch, _ in targets])]))
    result = []
    for key, name, steps in recipes:
        action_id = ('voice_' + key + '_' + device_id)[:64]
        result.append({'action_id': action_id, 'name': name,
                       'description': ('按设备当前校准生成：点头 15 度、摇头左右各 20 度、眉毛 15 度，每度 40ms。' if normal else '按设备当前校准生成的最多 3 度小幅草稿；') + '尚未实物验收，试运行确认后才能发布。',
                       'device_id': device_id, 'calibration_version': snapshot['version'],
                       'steps': steps, 'end_behavior': 'hold_target'})
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--robot', required=True)
    parser.add_argument('--device', required=True)
    parser.add_argument('--save', action='store_true', help='Save drafts; default is read-only preview')
    parser.add_argument('--profile', choices=('small', 'normal'), default='small', help='normal: larger amplitude, 40ms per degree')
    args = parser.parse_args()
    if os.name != 'posix' or os.geteuid() != 0:
        raise SystemExit('Run on the Wali server with sudo. No credentials are accepted here.')
    working = subprocess.check_output(['systemctl', 'show', '-p', 'WorkingDirectory', '--value', 'wali-cloud'], text=True).strip()
    app = Path(working).resolve()
    base = Path('/opt/wali-cloud').resolve()
    if base not in app.parents or app.name != 'app' or not (app / 'main.py').is_file():
        raise SystemExit('Unexpected service directory; nothing changed.')
    venv = app.parent / 'venv'
    python = venv / 'bin/python'
    if not python.is_file():
        raise SystemExit('Active release Python not found; nothing changed.')
    if Path(sys.prefix).resolve() != venv.resolve():
        os.execv(str(python), [str(python), str(Path(__file__).resolve()), *sys.argv[1:]])
    sys.path.insert(0, str(app))
    import main as host
    import control
    with host.db() as c:
        if args.save:
            c.execute('BEGIN IMMEDIATE')
        if not c.execute("SELECT 1 FROM robot_boards WHERE robot_id=? AND device_id=? AND role='main'", (args.robot, args.device)).fetchone():
            raise SystemExit('Mainboard binding does not match; nothing changed.')
        row = c.execute('SELECT payload,updated FROM telemetry WHERE device_id=?', (args.device,)).fetchone()
        if not row or time.time() - row['updated'] > 90:
            raise SystemExit('Fresh telemetry required; nothing changed.')
        data = json.loads(row['payload'])
        if not data.get('calibration'):
            raise SystemExit('Device calibration required; nothing changed.')
        bodies = [control.ActionDraft.model_validate(draft) for draft in build_drafts(data['calibration'], args.device, args.profile)]
        prepared = []
        for body in bodies:
            duration = control.validate_plan(body.model_dump(), data['calibration'])
            plan = {'steps': [s.model_dump() for s in body.steps], 'end_behavior': body.end_behavior, 'max_duration_ms': duration}
            prepared.append((body, plan))
        if len(prepared) != 3:
            raise SystemExit('Three valid motion drafts could not be generated; nothing changed.')
        for body, plan in prepared:
            prior = c.execute('SELECT * FROM action_versions WHERE action_id=? ORDER BY version DESC LIMIT 1', (body.action_id,)).fetchone()
            if prior and prior['device_id'] != args.device:
                raise SystemExit('Action identifier belongs to another device; transaction rolled back.')
            same = prior and prior['calibration_version'] == body.calibration_version and json.loads(prior['plan']) == plan
            version = prior['version'] if same else (prior['version'] + 1 if prior else 1)
            if args.save and not same:
                c.execute("INSERT INTO action_versions VALUES(?,?,?,?,?,?,?,'draft',0,?)", (body.action_id, version, body.name, body.description,
                          args.device, body.calibration_version, json.dumps(plan, ensure_ascii=False), time.time()))
                control.audit(c, 'action.draft', body.action_id, 'motion_seed:' + args.profile + ':' + str(version))
            print(json.dumps({'action_id': body.action_id, 'name': body.name, 'version': version,
                              'state': prior['state'] if same else 'draft',
                              'result': 'unchanged' if same else 'saved' if args.save else 'preview',
                              'max_duration_ms': plan['max_duration_ms']}, ensure_ascii=False))
    print('No motion requested. No actions were published.')


if __name__ == '__main__':
    main()

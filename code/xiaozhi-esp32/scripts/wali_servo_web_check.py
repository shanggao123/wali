"""Check servo page and rejected inputs without issuing valid motion or save commands."""

import argparse
import json
import urllib.error
import urllib.request


def request(base, path, body=None, marker=True):
    headers = {}
    if body is not None:
        headers["Content-Type"] = "application/json"
        if marker:
            headers["X-Wali-Servo"] = "1"
    req = urllib.request.Request(base + path, data=body, headers=headers)
    try:
        with urllib.request.urlopen(req, timeout=5) as response:
            return response.status, response.read()
    except urllib.error.HTTPError as error:
        return error.code, error.read()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--device-ip", required=True)
    args = parser.parse_args()
    base = f"http://{args.device_ip}:8080"
    status, page = request(base, "/servo")
    assert status == 200 and "舵机校准".encode() in page, "servo page missing"
    assert b'groupReference' in page and b'groupMove' in page, "multi-channel controls missing"
    status, data = request(base, "/wali/servo/status")
    assert status == 200
    state = json.loads(data)
    assert len(state["channels"]) == 9
    assert [c["channel"] for c in state["channels"]] == list(range(9))
    for channel in state["channels"]:
        assert 0 <= channel["minimum"] <= channel["neutral"] <= channel["maximum"] <= 180
    cases = [
        (b'{"action":"stop"}', False, 403, "missing browser header"),
        (b'{"action":"stop"} trailing', True, 400, "trailing JSON"),
        (b"x" * 513, True, 400, "oversized body"),
        (b'{"action":"reference","index":0,"confirm":false}', True, 400, "no confirmation"),
        (b'{"action":"reference","index":99,"confirm":true}', True, 400, "unknown channel"),
        (b'{"action":"move","index":0,"angle":90.5}', True, 400, "fractional angle"),
        (b'{"action":"move","index":0,"angle":-1}', True, 400, "negative angle"),
        (b'{"action":"move","index":0,"angle":181}', True, 400, "angle above 180"),
        (b'{"action":"move","index":0,"angle":1e999}', True, 400, "nonfinite angle"),
        (json.dumps({"action": "save", "index": 0, "name": "check", "minimum": 100,
                     "neutral": 90, "maximum": 110, "step_ms": 500}).encode(),
         True, 400, "invalid limits"),
        (json.dumps({"action": "save", "index": 0, "name": "check", "minimum": 88,
                     "neutral": 90, "maximum": 92, "step_ms": 0}).encode(),
         True, 400, "invalid speed"),
        (json.dumps({"action": "save", "index": 0, "name": "x" * 32, "minimum": 88,
                     "neutral": 90, "maximum": 92, "step_ms": 500}).encode(),
         True, 400, "name too long"),
    ]
    cases.extend([
        (b'{"action":"group_reference","confirm":false,"targets":[{"index":0}]}', True, 400, "group confirmation required"),
        (b'{"action":"group_reference","confirm":true,"targets":[]}', True, 400, "empty group"),
        (b'{"action":"group_reference","confirm":true,"targets":[{"index":0},{"index":0}]}', True, 400, "duplicate channel"),
        (b'{"action":"group_move","targets":[{"index":0,"angle":90},{"index":9,"angle":90}]}', True, 400, "invalid group channel"),
        (b'{"action":"group_move","targets":[{"index":0,"angle":90.5}]}', True, 400, "fractional group target"),
        (b'{"action":"group_move","targets":[{"index":0}]}', True, 400, "missing group target"),
    ])
    uncalibrated = next((c for c in state["channels"] if not c["calibrated"]), None)
    if state["ready"] and not state["busy"] and uncalibrated:
        cases.append((json.dumps({"action": "group_reference", "confirm": True,
                                  "targets": [{"index": 0}, {"index": uncalibrated["index"]}]}).encode(),
                      True, 409, "one uncalibrated channel rejects entire group"))
    for body, marker, expected, name in cases:
        status, _ = request(base, "/wali/servo/action", body, marker)
        assert status == expected, f"{name}: expected {expected}, got {status}"
    status, data = request(base, "/wali/servo/status")
    after = json.loads(data)
    assert [c["calibrated"] for c in after["channels"]] == [c["calibrated"] for c in state["channels"]]
    if not state["busy"] and not any(c["active"] for c in state["channels"]):
        assert [(c["angle"], c["active"], c["referenced"]) for c in after["channels"]] == [
            (c["angle"], c["active"], c["referenced"]) for c in state["channels"]], "rejected input changed outputs"
    print(f"PASS: page, nine channels, and {len(cases)} input guards; no valid motion or save issued")
    print(f"LU9685 ready={after['ready']}, busy={after['busy']}, fault={after['fault']}")


if __name__ == "__main__":
    main()

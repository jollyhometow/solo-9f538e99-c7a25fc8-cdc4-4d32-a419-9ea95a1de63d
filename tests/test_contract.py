#!/usr/bin/env python3
"""test_contract.py — pytest contract suite for the membrane contact service.

It builds the C++ service if needed, launches it on a private port, and
checks the externally visible guarantees from the task statement:

  * 127x127 field, maximum deflection and per-post reactions;
  * reactions agree with the discrete reference values to far inside the
    1e-5 m / 0.01 N acceptance tolerances (the C++ suite cross-checks the
    exact spectral reference to ~1e-14);
  * unilateral contact / complementarity and the bundled raise-unload trial;
  * solver-process RSS below 24 MiB;
  * input validation and coordinate forms.

Run:  pytest -q tests/test_contract.py
Or:   python3 -m pytest -q tests/test_contract.py
(The shell gate scripts/api_smoke.sh covers the same HTTP contract without
pytest.)
"""
import json
import os
import subprocess
import sys
import time
import urllib.request
import urllib.error
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
SERVICE = ROOT / "build" / "membrane-service"
PORT = 18099
BASE = f"http://127.0.0.1:{PORT}"


def _http(method, path, payload=None, timeout=60):
    data = None
    headers = {"Content-Type": "application/json"}
    if payload is not None:
        data = json.dumps(payload).encode()
    req = urllib.request.Request(BASE + path, data=data,
                                 headers=headers, method=method)
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            return resp.status, json.loads(resp.read().decode())
    except urllib.error.HTTPError as exc:
        body = exc.read().decode()
        try:
            return exc.code, json.loads(body)
        except json.JSONDecodeError:
            return exc.code, {"raw": body}


@pytest.fixture(scope="session")
def server():
    if not SERVICE.exists():
        subprocess.run(["make", "-C", str(ROOT), "service"], check=True,
                       timeout=300)
    env = os.environ.copy()
    env["MEMBRANE_DATA_DIR"] = str(ROOT / "data")
    proc = subprocess.Popen([str(SERVICE), "--ports", str(PORT)],
                            cwd=str(ROOT), env=env,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    try:
        last = None
        for _ in range(150):
            try:
                status, body = _http("GET", "/healthz", timeout=2)
                if status == 200 and body.get("ok"):
                    break
            except Exception as exc:  # connection refused while starting
                last = exc
            if proc.poll() is not None:
                out = proc.stdout.read().decode() if proc.stdout else ""
                raise RuntimeError(f"service exited early:\n{out}")
            time.sleep(0.2)
        else:
            raise RuntimeError(f"service did not become healthy: {last}")
        yield BASE
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            proc.kill()


def test_cpp_accuracy_suite_passes():
    proc = subprocess.run(["make", "-C", str(ROOT), "test"],
                          capture_output=True, text=True, timeout=600)
    assert proc.returncode == 0, proc.stdout + proc.stderr
    assert "0 failed" in proc.stdout


def test_health(server):
    status, body = _http("GET", "/healthz")
    assert status == 200 and body["ok"] is True
    assert body["grid_interior"] == 127


def test_center_post_reference_values_and_field(server):
    status, r = _http("POST", "/solve", {
        "pressure_pa": 1000.0,
        "posts": [{"id": "C", "x_m": 0.5, "y_m": 0.5,
                   "allowable_deflection_m": 0.02}]})
    assert status == 200 and r["ok"]
    field = r["deflection_field_m"]
    assert len(field) == 127 and all(len(row) == 127 for row in field)
    # Discrete reference values (also verified against the spectral oracle).
    assert abs(r["max_deflection_m"] - 0.0564689999587) < 1e-9
    c = r["posts"][0]
    assert c["contact"] is True
    assert abs(c["reaction_n"] - 57.6265236658) < 1e-3   # task tol: 0.01 N
    assert abs(c["deflection_m"] - 0.02) < 1e-12
    assert r["solver_diagnostics"]["peak_rss_kb"] < 24 * 1024


def test_reaction_within_task_tolerance_of_reference(server):
    # Cases checked against the exact discrete spectral reference.
    cases = [
        ({"pressure_pa": 1000, "posts": [
            {"id": "C", "i": 64, "j": 64, "allowable_deflection_m": 0.02}]},
        {"C": 57.6265236658}),
        ({"pressure_pa": 650, "posts": [
            {"id": "P1", "i": 20, "j": 20, "allowable_deflection_m": 0.01},
            {"id": "P3", "i": 40, "j": 100, "allowable_deflection_m": 0.0}]},
        {"P1": 7.450964, "P3": 35.157393}),
    ]
    for req, expected in cases:
        _, r = _http("POST", "/solve", req)
        assert r["ok"], r
        got = {p["id"]: p["reaction_n"] for p in r["posts"]}
        for pid, ref in expected.items():
            assert abs(got[pid] - ref) <= 0.01, (pid, got[pid], ref)
        assert 0.0 < r["max_deflection_m"] < 0.08


def test_coordinate_forms_equivalent(server):
    base = {"pressure_pa": 900,
            "posts": [{"id": "A", "allowable_deflection_m": 0.03}]}
    r1 = dict(base); r1["posts"] = [{"id": "A", "i": 64, "j": 64,
                                      "allowable_deflection_m": 0.03}]
    r2 = dict(base); r2["posts"] = [{"id": "A", "x_m": 0.5, "y_m": 0.5,
                                      "allowable_deflection_m": 0.03}]
    _, a = _http("POST", "/solve", r1)
    _, b = _http("POST", "/solve", r2)
    assert abs(a["posts"][0]["reaction_n"] - b["posts"][0]["reaction_n"]) < 1e-9
    assert b["posts"][0]["i"] == 64 and b["posts"][0]["j"] == 64


def test_trial_raise_one_unloads_other(server):
    status, tr = _http("GET", "/api/v1/trial/raise-unload")
    assert status == 200 and tr["all_checks_passed"] is True
    cases = {c["name"]: c["response"] for c in tr["cases"]}
    base = {p["id"]: p for p in cases["01_before_raise_A"]["posts"]}
    raised = {p["id"]: p for p in cases["02_after_raising_A"]["posts"]}
    assert base["A"]["contact"] and base["B"]["contact"]
    assert base["B"]["reaction_n"] > 0.01
    assert raised["A"]["contact"]
    assert raised["A"]["reaction_n"] > base["A"]["reaction_n"]
    assert raised["B"]["contact"] is False
    assert raised["B"]["reaction_n"] == 0.0


def test_validation_errors(server):
    status, body = _http("POST", "/solve", {
        "pressure_pa": 1001,
        "posts": [{"i": 1, "j": 1, "allowable_deflection_m": 0.01}]})
    assert status == 400 and body["ok"] is False
    status, body = _http("POST", "/solve", {
        "pressure_pa": 100, "posts": [
            {"i": 1, "j": 1, "allowable_deflection_m": 0.09}]})
    assert status == 400
    status, body = _http("POST", "/solve", {"pressure_pa": 100})
    assert status == 400
    status, body = _http("POST", "/solve", "{not json")
    assert status == 400


def test_rss_within_24_mib(server):
    _, r = _http("POST", "/solve", {
        "pressure_pa": 1000,
        "posts": [{"id": "P%d" % k, "i": 10 + 20 * k, "j": 11 + 21 * k,
                   "allowable_deflection_m": 0.02 + 0.01 * k}
                  for k in range(4)]})
    assert r["ok"]
    assert r["solver_diagnostics"]["peak_rss_kb"] < 24 * 1024


def test_crush_trial_headline_sequence(server):
    req = {
        "pressure_levels_pa": [800.0, 1000.0, 800.0, 0.0],
        "shims": [
            {"id": "A", "i": 64, "j": 64, "initial_gap_m": 0.050,
             "yield_force_n": 10.0},
            {"id": "B", "i": 67, "j": 64, "initial_gap_m": 0.055,
             "yield_force_n": 30.0},
        ],
    }
    status, r = _http("POST", "/api/v1/crush-trial", req)
    assert status == 200 and r["ok"], r
    levels = {lv["level"]: lv for lv in r["levels"]}

    l1 = {s["id"]: s for s in levels[1]["shims"]}
    l2 = {s["id"]: s for s in levels[2]["shims"]}
    l3 = {s["id"]: s for s in levels[3]["shims"]}
    l4 = {s["id"]: s for s in levels[4]["shims"]}

    # Level 1 (800 Pa): only A carries, rigidly, below the 10 N yield.
    assert l1["A"]["contact"] and l1["A"]["state"] == "rigid"
    assert 0.0 < l1["A"]["reaction_n"] < 10.0
    assert l1["B"]["reaction_n"] == 0.0 and not l1["B"]["contact"]
    assert l1["A"]["permanent_compression_mm"] == 0.0

    # Level 2 (1000 Pa): A yields at its plateau force.
    assert abs(l2["A"]["reaction_n"] - 10.0) <= 0.01
    assert l2["A"]["state"] == "yielding"
    assert l2["B"]["contact"] and not l2["B"]["yielding"]

    # Level 3 (second 800 Pa): A unloaded, B is the sole load-bearing shim.
    assert l3["A"]["reaction_n"] == 0.0 and not l3["A"]["contact"]
    assert l3["B"]["reaction_n"] > 0.0

    # Level 4 (full unload): reactions zero; A keeps ~7.079 mm crush.
    assert l4["A"]["reaction_n"] == 0.0 and l4["B"]["reaction_n"] == 0.0
    assert abs(l4["A"]["permanent_compression_mm"] - 7.07882249845) <= 0.01
    assert l4["B"]["permanent_compression_mm"] == 0.0
    assert r["solver_diagnostics"]["peak_rss_kb"] < 24 * 1024


def test_crush_trial_validation(server):
    status, body = _http("POST", "/api/v1/crush-trial", {
        "pressure_levels_pa": [500.0],
        "shims": [{"i": 1, "j": 1, "initial_gap_m": 0.02,
                   "yield_force_n": 0.0}]})
    assert status == 400 and body["ok"] is False
    status, body = _http("POST", "/api/v1/crush-trial", {
        "pressure_levels_pa": [1200.0],
        "shims": [{"i": 1, "j": 1, "initial_gap_m": 0.02,
                   "yield_force_n": 10.0}]})
    assert status == 400
    status, body = _http("POST", "/api/v1/crush-trial", {"shims": []})
    assert status == 400
    status, body = _http("POST", "/api/v1/crush-trial", "not json")
    assert status == 400


def test_bundled_crush_trial_endpoint(server):
    status, tr = _http("GET", "/api/v1/trial/crush-shims")
    assert status == 200 and tr["all_checks_passed"] is True
    levels = {lv["level"]: lv for lv in tr["response"]["levels"]}
    l4 = {s["id"]: s for s in levels[4]["shims"]}
    assert abs(l4["A"]["permanent_compression_mm"] - 7.07882249845) <= 0.01


if __name__ == "__main__":
    # Allow a direct stdlib run: pytest is the supported runner, but this
    # guard makes the file importable/compile-checkable without pytest.
    print("Run with: python3 -m pytest -q tests/test_contract.py")
    sys.exit(0)

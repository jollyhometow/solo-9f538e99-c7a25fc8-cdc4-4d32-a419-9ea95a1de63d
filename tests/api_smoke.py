#!/usr/bin/env python3
"""api_smoke.py — stdlib-only HTTP smoke + contract checks for the
membrane contact service.  Usage: api_smoke.py [BASE_URL]"""
import json
import sys
import urllib.request
import urllib.error

BASE = sys.argv[1] if len(sys.argv) > 1 else "http://127.0.0.1:8080"
FAILURES = []


def call(method, path, payload=None, expect_status=200):
    url = BASE + path
    data = None
    headers = {"Content-Type": "application/json"}
    if payload is not None:
        data = json.dumps(payload).encode()
    req = urllib.request.Request(url, data=data, headers=headers, method=method)
    try:
        with urllib.request.urlopen(req, timeout=30) as resp:
            body = resp.read().decode()
            status = resp.status
    except urllib.error.HTTPError as e:
        body = e.read().decode()
        status = e.code
    if status != expect_status:
        FAILURES.append(f"{method} {path}: expected status {expect_status}, got {status}: {body[:200]}")
    try:
        return json.loads(body), status
    except json.JSONDecodeError:
        FAILURES.append(f"{method} {path}: non-JSON response: {body[:200]}")
        return None, status


def main():
    info, _ = call("GET", "/healthz")
    if not info or not info.get("ok"):
        FAILURES.append("GET /healthz missing ok:true")

    # Main solve: full field + max + reactions (single tight center post).
    req = {
        "pressure_pa": 1000.0,
        "posts": [
            {"id": "C", "x_m": 0.5, "y_m": 0.5, "allowable_deflection_m": 0.02},
        ],
    }
    r, _ = call("POST", "/solve", req)
    if r is None:
        return report()
    if not r.get("ok"):
        FAILURES.append(f"/solve not ok: {r}")
    else:
        field = r.get("deflection_field_m")
        if not isinstance(field, list) or len(field) != 127 or \
                any(not isinstance(row, list) or len(row) != 127 for row in field):
            FAILURES.append("deflection_field_m must be 127x127")
        if not (0.0 < r["max_deflection_m"] < 0.08):
            FAILURES.append(f"max_deflection_m out of expected range: {r['max_deflection_m']}")
        posts = {p["id"]: p for p in r["posts"]}
        c = posts.get("C")
        if not c or not c["contact"] or abs(c["reaction_n"] - 57.6265236658) > 1e-6:
            FAILURES.append(f"center post reaction mismatch: {c}")
        # No penetration anywhere at post nodes.
        for p in r["posts"]:
            if p["deflection_m"] > p["allowable_deflection_m"] + 1e-9:
                FAILURES.append(f"penetration at {p['id']}")
            if p["reaction_n"] < 0:
                FAILURES.append(f"negative reaction at {p['id']}")
        diag = r.get("solver_diagnostics", {})
        if diag.get("peak_rss_kb", 0) >= 24 * 1024:
            FAILURES.append(f"RSS {diag.get('peak_rss_kb')} KiB >= 24 MiB")

    # Two-post baseline used by the bundled trial: both posts must contact
    # with the reference reactions.
    req2 = {
        "pressure_pa": 1000.0,
        "posts": [
            {"id": "A", "i": 64, "j": 64, "allowable_deflection_m": 0.050},
            {"id": "B", "i": 67, "j": 64, "allowable_deflection_m": 0.055},
        ],
        "include_field": False,
    }
    r2b, _ = call("POST", "/solve", req2)
    if r2b and r2b.get("ok"):
        pp = {p["id"]: p for p in r2b["posts"]}
        if not pp.get("A", {}).get("contact") or abs(pp["A"]["reaction_n"] - 20.698307) > 1e-3:
            FAILURES.append(f"trial baseline A reaction mismatch: {pp.get('A')}")
        if not pp.get("B", {}).get("contact") or abs(pp["B"]["reaction_n"] - 8.764864) > 1e-3:
            FAILURES.append(f"trial baseline B reaction mismatch: {pp.get('B')}")
    else:
        FAILURES.append(f"two-post baseline solve failed: {r2b}")

    # Alias endpoint + flexible key names.
    r2, _ = call("POST", "/api/v1/solve", {
        "pressure": 500, "posts": [{"name": "P", "x": 0.25, "y": 0.25,
                                   "allowable": 0.01}]})
    if not r2 or not r2.get("ok"):
        FAILURES.append(f"alias schema /api/v1/solve failed: {r2}")

    # Validation.
    call("POST", "/solve", {"pressure_pa": 9999, "posts": []}, expect_status=400)
    call("POST", "/solve", "{bad json", expect_status=400)

    # Bundled trial endpoint.
    tr, _ = call("GET", "/api/v1/trial/raise-unload")
    if not tr or not tr.get("all_checks_passed"):
        FAILURES.append(f"trial endpoint did not pass: {str(tr)[:300]}")
    else:
        cases = {c["name"]: c["response"] for c in tr["cases"]}
        base = cases.get("01_before_raise_A")
        raised = cases.get("02_after_raising_A")
        if base and raised:
            rb = {p["id"]: p for p in raised["posts"]}.get("B")
            bb = {p["id"]: p for p in base["posts"]}.get("B")
            if not bb or bb["reaction_n"] <= 0.01:
                FAILURES.append("trial baseline B should carry load")
            if not rb or rb["contact"] or rb["reaction_n"] != 0.0:
                FAILURES.append("trial raised case B must be detached R=0")

    # Crushable-shim trial: 800 -> 1000 -> 800 -> 0 Pa on the two-post
    # pre-raise layout, A yield 10 N, B yield 30 N.
    crush_req = {
        "pressure_levels_pa": [800.0, 1000.0, 800.0, 0.0],
        "shims": [
            {"id": "A", "i": 64, "j": 64, "initial_gap_m": 0.050,
             "yield_force_n": 10.0},
            {"id": "B", "i": 67, "j": 64, "initial_gap_m": 0.055,
             "yield_force_n": 30.0},
        ],
    }
    cr, status = call("POST", "/api/v1/crush-trial", crush_req)
    if status != 200 or not cr or not cr.get("ok"):
        FAILURES.append(f"crush-trial failed: {str(cr)[:300]}")
    else:
        levels = {lv["level"]: lv for lv in cr["levels"]}
        l1, l2, l3, l4 = (levels[k] for k in (1, 2, 3, 4))
        r1 = {s["id"]: s for s in l1["shims"]}
        r3 = {s["id"]: s for s in l3["shims"]}
        r4 = {s["id"]: s for s in l4["shims"]}
        # First 800 Pa: only A carries (under its 10 N yield), B detached.
        if r1["A"]["reaction_n"] <= 0 or r1["A"]["reaction_n"] >= 10.0:
            FAILURES.append(f"level 1 A must be rigid below yield: {r1['A']}")
        if r1["B"]["reaction_n"] != 0.0 or r1["B"]["contact"]:
            FAILURES.append("level 1 B must be detached with R=0")
        # At 1000 Pa A yields at exactly 10 N.
        r2 = {s["id"]: s for s in l2["shims"]}
        if abs(r2["A"]["reaction_n"] - 10.0) > 1e-9 or not r2["A"]["yielding"]:
            FAILURES.append(f"level 2 A must yield at 10 N: {r2['A']}")
        # Second 800 Pa: only B carries, A unloaded.
        if r3["A"]["reaction_n"] != 0.0 or r3["A"]["contact"]:
            FAILURES.append("level 3 A must be unloaded R=0")
        if r3["B"]["reaction_n"] <= 0.0:
            FAILURES.append("level 3 B must be the only load-bearing shim")
        # Full unload: A keeps ~7.079 mm permanent compression.
        if abs(r4["A"]["permanent_compression_mm"] - 7.07882249845) > 0.01:
            FAILURES.append(
                f"A permanent compression ~7.079 mm expected, got "
                f"{r4['A']['permanent_compression_mm']}")
        if r4["B"]["permanent_compression_mm"] != 0.0:
            FAILURES.append("B must never crush")
        if cr["solver_diagnostics"]["peak_rss_kb"] >= 24 * 1024:
            FAILURES.append("crush RSS exceeds 24 MiB")

    # Crush validation and alias route.
    call("POST", "/api/v1/crush-trial",
         {"pressure_levels_pa": [500], "shims": []}, expect_status=400)
    call("POST", "/crush",
         {"levels": [500],
          "posts": [{"i": 1, "j": 1, "gap": 0.02, "fy": -1}]},
         expect_status=400)
    ctr, _ = call("GET", "/api/v1/trial/crush-shims")
    if not ctr or not ctr.get("all_checks_passed"):
        FAILURES.append(f"bundled crush trial endpoint failed: {str(ctr)[:300]}")

    return report()


def report():
    if FAILURES:
        print("API SMOKE FAILURES:")
        for f in FAILURES:
            print(" -", f)
        return 1
    print(f"API smoke OK against {BASE}")
    return 0


if __name__ == "__main__":
    sys.exit(main())

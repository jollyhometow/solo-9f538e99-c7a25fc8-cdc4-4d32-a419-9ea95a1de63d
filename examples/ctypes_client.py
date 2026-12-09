#!/usr/bin/env python3
"""ctypes_client.py — call the C++ solver library's stable C ABI from Python
(or any FFI-capable runtime) through membrane_solve_json.

Build the shared library first:  make shared
Run:                            python3 -I examples/ctypes_client.py \
                                    build/libmembrane_contact.so

This is only an integration example; the HTTP service and the C++ API are
the primary interfaces.  Only the Python standard library is used.
"""
import ctypes
import json
import sys


def main() -> int:
    lib_path = sys.argv[1] if len(sys.argv) > 1 else \
        "build/libmembrane_contact.so"
    try:
        lib = ctypes.CDLL(lib_path)
    except OSError as exc:
        print(f"cannot load {lib_path}: {exc}\nBuild it with: make shared",
              file=sys.stderr)
        return 2

    lib.membrane_solve_json.restype = ctypes.c_void_p
    lib.membrane_solve_json.argtypes = [ctypes.c_char_p]
    lib.membrane_free_string.argtypes = [ctypes.c_void_p]

    request = {
        "pressure_pa": 1000.0,
        "posts": [
            {"id": "A", "i": 64, "j": 64, "allowable_deflection_m": 0.050},
            {"id": "B", "i": 67, "j": 64, "allowable_deflection_m": 0.055},
        ],
        "include_field": False,
    }
    ptr = lib.membrane_solve_json(json.dumps(request).encode("utf-8"))
    if not ptr:
        print("membrane_solve_json returned NULL", file=sys.stderr)
        return 1
    try:
        body = ctypes.string_at(ptr).decode("utf-8")
    finally:
        lib.membrane_free_string(ptr)

    response = json.loads(body)
    if not response.get("ok"):
        print("solver error:", response)
        return 1
    print("via C ABI membrane_solve_json:")
    print("  max_deflection_m =", response["max_deflection_m"])
    for p in response["posts"]:
        print(f"  post {p['id']}: contact={p['contact']} "
              f"reaction_n={p['reaction_n']:.4f} "
              f"deflection_m={p['deflection_m']:.6f}")
    print("  peak_rss_kb =",
          response["solver_diagnostics"]["peak_rss_kb"])

    # Crushable-shim trial through the JSON C ABI: 800 -> 1000 -> 800 -> 0 Pa
    # on the two-post layout, yield forces 10 N (A) and 30 N (B).
    lib.membrane_solve_crush_json.restype = ctypes.c_void_p
    lib.membrane_solve_crush_json.argtypes = [ctypes.c_char_p]
    crush_request = {
        "pressure_levels_pa": [800.0, 1000.0, 800.0, 0.0],
        "shims": [
            {"id": "A", "i": 64, "j": 64, "initial_gap_m": 0.050,
             "yield_force_n": 10.0},
            {"id": "B", "i": 67, "j": 64, "initial_gap_m": 0.055,
             "yield_force_n": 30.0},
        ],
    }
    ptr = lib.membrane_solve_crush_json(
        json.dumps(crush_request).encode("utf-8"))
    if not ptr:
        print("membrane_solve_crush_json returned NULL", file=sys.stderr)
        return 1
    try:
        crush_body = ctypes.string_at(ptr).decode("utf-8")
    finally:
        lib.membrane_free_string(ptr)
    crush = json.loads(crush_body)
    if not crush.get("ok"):
        print("crush solver error:", crush)
        return 1
    print("\nvia C ABI membrane_solve_crush_json:")
    for lv in crush["levels"]:
        parts = ", ".join(
            f"{s['id']}: R={s['reaction_n']:.4f} N ({s['state']}), "
            f"crush={s['permanent_compression_mm']:.4f} mm"
            for s in lv["shims"])
        print(f"  level {lv['level']} p={lv['pressure_pa']:.0f} Pa: {parts}")
    return 0


if __name__ == "__main__":
    sys.exit(main())

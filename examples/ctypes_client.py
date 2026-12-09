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
    return 0


if __name__ == "__main__":
    sys.exit(main())

// membrane/json_api.hpp — JSON-in / JSON-out facade over the C++ solver.
//
// The HTTP service, the command-line tool and the C ABI wrapper all use
// this same entry point, so there is exactly one request/response schema.
#ifndef MEMBRANE_JSON_API_HPP
#define MEMBRANE_JSON_API_HPP

#include <string>

namespace membrane {

struct JsonResponse {
    int http_status = 200;  // 400 for malformed/invalid requests, 500 otherwise
    std::string body;       // UTF-8 JSON
};

/// Solve one contact request encoded as the documented JSON schema.
/// Never throws for bad input; returns a JSON error body with status 400.
JsonResponse solveJson(const std::string& requestJson);

/// Run a crushable-shim trial encoded as the documented crush JSON schema
/// (pressure_levels_pa + shims with initial_gap_m and yield_force_n).
/// Never throws for bad input; returns a JSON error body with status 400.
JsonResponse solveCrushJson(const std::string& requestJson);

/// Build the standard health/info JSON body.
std::string healthJson();

}  // namespace membrane

#endif  // MEMBRANE_JSON_API_HPP

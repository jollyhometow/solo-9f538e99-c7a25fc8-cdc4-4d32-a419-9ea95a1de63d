// membrane/membrane_c.h — stable C ABI for linking the solver from C/C++
// tooling programs (and from other languages via ctypes/FFI).
#ifndef MEMBRANE_C_H
#define MEMBRANE_C_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MEMBRANE_MAX_POSTS 4
#define MEMBRANE_MAX_CRUSH_LEVELS 32

typedef struct membrane_post_c {
    const char* id;                // may be NULL
    int i;                         // 1-based grid x index; set i/j >= 1 to use
    int j;                         // 1-based grid y index
    double x_m;                    // physical x in metres (used if i < 1)
    double y_m;                    // physical y in metres
    double allowable_deflection_m; // 0..0.08
} membrane_post_c;

typedef struct membrane_request_c {
    int struct_size;               // set to sizeof(membrane_request_c)
    double pressure_pa;             // 0..1000
    double tension_n_per_m;        // <= 0 -> library default 1000
    int grid_n;                    // <= 0 -> library default 127
    int include_field;             // nonzero -> fill field
    int num_posts;                 // 1..4
    const membrane_post_c* posts;
} membrane_request_c;

typedef struct membrane_result_c {
    int ok;                        // 1 success, 0 failure
    char error[256];
    char version[64];

    int grid_n;
    double spacing_m;
    double max_deflection_m;
    int max_i;                     // 1-based
    int max_j;
    double max_x_m;
    double max_y_m;

    int num_posts;
    int* post_i;                   // length num_posts
    int* post_j;
    double* post_x_m;
    double* post_y_m;
    double* post_allowable_m;
    double* post_deflection_m;
    double* post_reaction_n;       // 0 for detached posts
    int* post_contact;             // 1 if contacting

    double* field;                 // n*n row-major w; free with membrane_free_result
    double peak_rss_kb;
    double sum_post_reactions_n;
    double boundary_reaction_n;
} membrane_result_c;

/// Solve.  On success the result owns heap arrays that must be released with
/// membrane_free_result().  Returns 0 on success (also sets result.ok=1),
/// -1 on invalid arguments.
int membrane_solve(const membrane_request_c* request,
                   membrane_result_c* result);

/// Release all heap memory held by a result (safe on zeroed/empty results).
void membrane_free_result(membrane_result_c* result);

/// JSON facade: request/response are UTF-8 JSON strings identical to the
/// HTTP API.  The returned string must be released with membrane_free_string.
/// Returns NULL only on allocation failure.
char* membrane_solve_json(const char* request_json);
void membrane_free_string(char* s);

/// Crushable-shim trial JSON facade (identical schema to
/// POST /api/v1/crush-trial): pressure_levels_pa + shims with
/// initial_gap_m and a positive yield_force_n.  Returns a malloc'd UTF-8
/// JSON string; release with membrane_free_string.
char* membrane_solve_crush_json(const char* request_json);

/// ---- Structured crushable-shim trial API ---------------------------------

typedef struct membrane_shim_c {
    const char* id;                 // may be NULL
    int i;                          // 1-based grid x index; set i/j >= 1 to use
    int j;                          // 1-based grid y index
    double x_m;                     // physical x in metres (used if i < 1)
    double y_m;                     // physical y in metres
    double initial_gap_m;           // new-shim gap, 0..0.08 m
    double yield_force_n;           // positive crushing plateau force (N)
} membrane_shim_c;

typedef struct membrane_crush_request_c {
    int struct_size;                // set to sizeof(membrane_crush_request_c)
    int num_levels;                 // 1..32
    const double* pressure_levels_pa; // length num_levels, each 0..1000
    double tension_n_per_m;         // <= 0 -> library default 1000
    int grid_n;                     // <= 0 -> library default 127
    int num_shims;                  // 1..4
    const membrane_shim_c* shims;
} membrane_crush_request_c;

typedef struct membrane_crush_result_c {
    int ok;                         // 1 success, 0 failure
    char error[256];
    char version[64];

    int grid_n;
    double spacing_m;
    int num_levels;
    int num_shims;

    // level-major tables: [level * num_shims + shim], level 0-based.
    double* reaction_n;             // num_levels*num_shims
    double* deflection_m;
    double* permanent_compression_m;
    double* permanent_compression_mm;
    int* contact;                   // 1 if the shim top is touched
    int* yielding;                  // 1 if pinned at the yield force
    double peak_rss_kb;
} membrane_crush_result_c;

/// Structured crush-trial entry point.  On success the result owns heap
/// arrays released with membrane_free_crush_result().  Returns 0 on
/// success (also sets result.ok=1), -1 on invalid arguments.
int membrane_solve_crush(const membrane_crush_request_c* request,
                         membrane_crush_result_c* result);

/// Release all heap memory held by a crush result.
void membrane_free_crush_result(membrane_crush_result_c* result);

const char* membrane_version_c(void);

#ifdef __cplusplus
}
#endif

#endif  // MEMBRANE_C_H

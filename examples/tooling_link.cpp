// tooling_link.cpp — example of a fixture/tooling program linking the
// membrane contact solver C++ library directly (no HTTP, no JSON).
//
// Build with:  make example
// Or with CMake (see CMakeLists.txt), or directly as one line:
//   g++ -std=c++17 -Iinclude examples/tooling_link.cpp build/libmembrane_contact.a -o tooling-link-example
//
// The same library also exposes a stable C ABI in membrane/membrane_c.h
// (membrane_solve / membrane_solve_json / membrane_solve_crush) for C
// programs and FFI clients.
#include "membrane/contact_solver.hpp"
#include "membrane/crush_solver.hpp"

#include <cmath>
#include <iostream>
#include <string>

using namespace membrane;

int main() {
    // Tooling inputs: 1000 Pa downward differential; two limit posts whose
    // inner-grid coordinates are given as physical metres on the 1 m square.
    SolveRequest req;
    req.pressure_pa = 1000.0;
    req.tension_n_per_m = 1000.0;  // N/m, the specified uniform tension
    req.grid_n = 127;              // 127x127 equidistant interior points
    req.include_field = false;     // tooling only needs maxima/reactions here

    PostSpec a;
    a.id = "A-center";
    a.x_m = 0.5;
    a.y_m = 0.5;
    a.allowable_m = 0.020;  // 20 mm allowed downward deflection
    req.posts.push_back(a);

    PostSpec b;
    b.id = "B-quarter";
    b.i = 32;  // 1-based grid index -> x = 32/128 = 0.25 m
    b.j = 96;  // y = 96/128 = 0.75 m
    b.allowable_m = 0.045;
    req.posts.push_back(b);

    SolveResult res = solve(req);
    if (!res.ok) {
        std::cerr << "solve failed: " << res.error << "\n";
        return 1;
    }

    std::cout << version() << "\n";
    std::cout << "grid h = " << res.spacing_m << " m, "
              << res.grid_n << "x" << res.grid_n << " interior nodes\n";
    std::cout << "max membrane deflection = " << res.max_deflection_m
              << " m at grid (" << res.max_i << "," << res.max_j
              << ") = (" << res.max_x_m << "," << res.max_y_m << ") m\n";
    std::cout << "CG iterations total = " << res.cg_iterations_total
              << ", max relative residual = " << res.final_relative_residual
              << ", peak RSS = " << res.peak_rss_kb << " KiB\n";

    std::cout << "\nPost reactions (upward force on the membrane):\n";
    for (const PostResult& p : res.posts) {
        std::cout << "  " << p.id
                  << " at (" << p.x_m << "," << p.y_m << ") m [grid "
                  << p.i << "," << p.j << "]"
                  << "  delta_limit=" << p.allowable_m << " m"
                  << "  w=" << p.deflection_m << " m"
                  << "  R=" << p.reaction_n << " N"
                  << (p.contact ? "  CONTACT" : "  detached (R=0)")
                  << "\n";
    }
    std::cout << "\nEquilibrium: pressure resultant "
              << res.pressure_resultant_n << " N = post reactions "
              << res.sum_post_reactions_n << " N + clamped-edge reactions "
              << res.boundary_reaction_n << " N\n";

    // A tooling program can also consume the full field (req.include_field
    // = true): res.field[i*n+j] is w((i+1)*h,(j+1)*h) in metres.

    // ---- Crushable-shim trial linked directly from the tooling -----------
    // Same two-post layout (pre-raise gaps), shim yield forces 10 N / 30 N,
    // held at 800 -> 1000 -> 800 -> 0 Pa.  Each trial starts from brand-new
    // shims; permanent compression accumulates irreversibly.
    CrushTrialRequest trial;
    trial.pressure_levels_pa = {800.0, 1000.0, 800.0, 0.0};
    ShimSpec shimA;
    shimA.id = "A";
    shimA.i = 64;
    shimA.j = 64;
    shimA.initial_gap_m = 0.050;  // new-shim gap (m)
    shimA.yield_force_n = 10.0;   // crushing plateau (N)
    ShimSpec shimB;
    shimB.id = "B";
    shimB.i = 67;
    shimB.j = 64;
    shimB.initial_gap_m = 0.055;
    shimB.yield_force_n = 30.0;
    trial.shims = {shimA, shimB};

    CrushTrialResult crush = solveCrushTrial(trial);
    if (!crush.ok) {
        std::cerr << "crush trial failed: " << crush.error << "\n";
        return 1;
    }
    std::cout << "\nCrushable-shim trial (800/1000/800/0 Pa):\n";
    for (const CrushLevelResult& lv : crush.levels) {
        std::cout << "  level " << lv.level << " p=" << lv.pressure_pa
                  << " Pa:";
        for (const ShimLevelResult& s : lv.shims) {
            std::cout << "  " << s.id << " R=" << s.reaction_n << " N ("
                      << s.state << ", crush="
                      << s.permanent_compression_mm << " mm)";
        }
        std::cout << "\n";
    }
    std::cout << "  -> A permanent compression after full unload: "
              << crush.levels.back().shims[0].permanent_compression_mm
              << " mm\n";
    return 0;
}

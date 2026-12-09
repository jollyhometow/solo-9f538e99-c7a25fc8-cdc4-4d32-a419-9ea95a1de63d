// membrane/crush_solver.hpp
//
// Crushable-shim (压溃垫) trial solver for the same five-point small-
// deflection square-membrane model used by contact_solver.hpp
// (L = 1 m, T = 1000 N/m, 127x127 equidistant interior nodes, h = 1/128 m).
//
// Each limit post carries an elasto-plastic shim between the membrane and
// the (fixed) post top.  A shim is described by:
//
//   * its post grid location and an INITIAL GAP g_k (m): the downward
//     membrane travel from the flat position to the top of the *new* shim;
//   * a yield force F_k > 0 (N): the shim is rigid (cannot shorten) while
//     its reaction is below F_k; once the reaction reaches F_k the shim
//     crushes at constant reaction F_k (perfectly plastic plateau).
//
// At a fixed pressure level the equilibrium reaction R_k is therefore
// box-constrained:  0 <= R_k <= F_k, with unilateral contact against the
// shim top whose current effective stop height is
//
//   delta_k = g_k + c_k
//
// where c_k is the cumulative permanent compression accumulated on
// previous levels.  State of one shim at equilibrium:
//
//   detached  : R_k = 0 and w_k < delta_k (membrane above the shim top);
//   rigid     : 0 < R_k < F_k and w_k = delta_k (contact, no crushing);
//   yielding  : R_k = F_k and w_k >= delta_k; the excess w_k - delta_k
//               becomes NEW permanent compression, i.e. c_k is advanced
//               by exactly that amount so that the post again sits at the
//               stop.  Permanent compression is irreversible: c_k never
//               decreases and a shim never springs back on unloading.
//
// On pressure reduction a shim simply stops crushing; when the membrane
// lifts off its top the reaction returns to zero while the accumulated
// compression remains.  Each trial starts from brand-new shims
// (c_k = 0) and walks the supplied pressure levels in order.
//
// The per-level equilibrium is the strictly convex box-constrained QP
//
//   min_R  1/2 R^T G R - d^T R  s.t.  0 <= R_k <= F_k,
//   d_k = w0_k(p) - delta_k,  G = K^{-1}[q, q] (post influence matrix),
//
// solved by enumerating the 3^m shim states (m <= 4 -> <= 81).

#ifndef MEMBRANE_CRUSH_SOLVER_HPP
#define MEMBRANE_CRUSH_SOLVER_HPP

#include <cstddef>
#include <string>
#include <vector>

#include "membrane/contact_solver.hpp"

namespace membrane {

constexpr int kMaxCrushLevels = 32;
constexpr double kMaxYieldForceN = 1.0e6;  // generous sanity bound (N)

/// One crushable-shim post.  Position follows the same rules as PostSpec
/// (either 1-based i/j grid indices or physical x_m/y_m coordinates).
struct ShimSpec {
    std::string id;           ///< optional label; empty -> "P<index+1>"
    int i = -1;               ///< 1-based grid row index (x), 1..n
    int j = -1;               ///< 1-based grid column index (y), 1..n
    double x_m = NaN();       ///< optional physical x coordinate (m)
    double y_m = NaN();       ///< optional physical y coordinate (m)
    double initial_gap_m = 0.0;  ///< g_k: gap to the new-shim top, 0..0.08 m
    double yield_force_n = 0.0;  ///< F_k > 0, crushing plateau force (N)
};

struct CrushTrialRequest {
    std::vector<double> pressure_levels_pa;  ///< 1..32 levels, each 0..1000 Pa
    double tension_n_per_m = kDefaultTensionNPerM;
    int grid_n = kDefaultGridN;
    double side_m = kDefaultSideM;
    std::vector<ShimSpec> shims;             ///< 1..4, distinct grid points
    double cg_tolerance = 1e-14;
    int cg_max_iterations = 6000;
};

/// Per-shim result at one pressure level.
struct ShimLevelResult {
    std::string id;
    int i = 0;
    int j = 0;
    double x_m = 0.0;
    double y_m = 0.0;
    double initial_gap_m = 0.0;
    double yield_force_n = 0.0;
    double effective_stop_m = 0.0;   ///< delta_k = initial gap + permanent crush
    double deflection_m = 0.0;       ///< membrane downward deflection at the node
    double reaction_n = 0.0;         ///< 0 when detached, F_k while yielding
    double permanent_compression_m = 0.0;   ///< cumulative c_k after this level
    double permanent_compression_mm = 0.0;  ///< same quantity in millimetres
    bool contact = false;            ///< membrane touches the shim top
    bool yielding = false;           ///< reaction pinned at the yield force
    std::string state;               ///< "detached" | "rigid" | "yielding"
};

struct CrushLevelResult {
    int level = 0;                   ///< 1-based level index
    double pressure_pa = 0.0;
    std::vector<ShimLevelResult> shims;
    double sum_reactions_n = 0.0;
    double pressure_resultant_n = 0.0;
    double boundary_reaction_n = 0.0;
};

struct CrushTrialResult {
    bool ok = false;
    std::string error;

    int grid_n = kDefaultGridN;
    double side_m = kDefaultSideM;
    double spacing_m = 0.0;
    double tension_n_per_m = kDefaultTensionNPerM;

    std::vector<CrushLevelResult> levels;

    // Diagnostics.
    int cg_iterations_total = 0;
    int cg_solves = 0;
    double final_relative_residual = 0.0;
    double peak_rss_kb = 0.0;
};

/// Run a full crushable-shim trial: brand-new shims, pressure levels
/// applied in order, permanent compression accumulated irreversibly.
/// Thread-safe for distinct requests.
CrushTrialResult solveCrushTrial(const CrushTrialRequest& req);

}  // namespace membrane

#endif  // MEMBRANE_CRUSH_SOLVER_HPP

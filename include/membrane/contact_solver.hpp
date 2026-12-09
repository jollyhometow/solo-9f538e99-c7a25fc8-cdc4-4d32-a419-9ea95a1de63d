// membrane/contact_solver.hpp
//
// Five-point small-deflection membrane model with unilateral limit-post
// contacts, for a square membrane (side L = 1 m) under uniform downward
// pressure differential.
//
// Discrete model (the tooling's five-point model, 127x127 equidistant
// INTERIOR grid points, spacing h = L / (127 + 1) = 1/128 m):
//
//   K w = f_p - C R
//
// where w[i*n+j] is the downward deflection (m) at x = (i+1)*h,
// y = (j+1)*h (0-based i,j in [0,n-1]); the four edges have w = 0.
//
//   K = T * L5,  (L5 w)_ij = 4 w_ij - w_{i-1,j} - w_{i+1,j}
//                                - w_{i,j-1} - w_{i,j+1}
//   T = uniform membrane tension (N/m), default 1000
//   f_p = p * h^2 at every interior node   (pressure resultant per cell, N)
//   R_k >= 0 is the upward reaction (N) of limit post k at grid node q_k;
//   C columns are unit nodal forces e_{q_k}.
//
// Contact / complementarity at each post:
//   w_{q_k} <= delta_k   (membrane must not penetrate the post)
//   R_k >= 0             (post only pushes upward)
//   R_k * (delta_k - w_{q_k}) = 0   (detached post carries zero force)
//
// Because K is symmetric positive definite, this is a strictly convex QP
// with at most 4 inequality constraints.  The solver computes the free
// field w0 = K^-1 f_p and the post influence matrix G = W[q, q] with
// W = K^-1 (unit nodal forces), then enumerates the 2^m active sets
// (m <= 4) and keeps the unique KKT-feasible one.  Linear systems are
// solved with a matrix-free conjugate-gradient iteration to tight
// tolerance; the small active-set systems use Gaussian elimination.

#ifndef MEMBRANE_CONTACT_SOLVER_HPP
#define MEMBRANE_CONTACT_SOLVER_HPP

#include <cstddef>
#include <limits>
#include <string>
#include <vector>

namespace membrane {

/// Default grid: 127x127 equidistant interior points on a 1 m square.
constexpr int kDefaultGridN = 127;
constexpr double kDefaultSideM = 1.0;
constexpr double kDefaultTensionNPerM = 1000.0;
constexpr int kMaxPosts = 4;
constexpr double kMaxPressurePa = 1000.0;
constexpr double kMaxAllowableDeflectionM = 0.08;

inline double NaN() { return std::numeric_limits<double>::quiet_NaN(); }

struct PostSpec {
    std::string id;          ///< optional label; empty -> "P<index+1>"
    int i = -1;              ///< 1-based grid row index (x direction), 1..n
    int j = -1;              ///< 1-based grid column index (y direction), 1..n
    double x_m = membrane::NaN();  ///< optional physical x coordinate in metres
    double y_m = membrane::NaN();  ///< optional physical y coordinate in metres
    double allowable_m = 0.0;///< allowable downward deflection delta (m), 0..0.08
};

struct SolveRequest {
    double pressure_pa = 0.0;            ///< downward pressure differential, 0..1000 Pa
    double tension_n_per_m = kDefaultTensionNPerM;
    int grid_n = kDefaultGridN;          ///< number of interior points per side
    double side_m = kDefaultSideM;
    std::vector<PostSpec> posts;         ///< 0..4 (API contract: 1..4)
    bool include_field = true;           ///< return the full n*n deflection field
    double cg_tolerance = 1e-14;         ///< relative residual target
    int cg_max_iterations = 6000;
};

struct PostResult {
    std::string id;
    int i = 0;                 ///< resolved 1-based grid index
    int j = 0;
    double x_m = 0.0;          ///< resolved physical coordinate (i * h)
    double y_m = 0.0;
    double allowable_m = 0.0;
    double deflection_m = 0.0;///< w at the post node in the solved field
    double reaction_n = 0.0;  ///< upward post reaction (0 when detached)
    bool contact = false;      ///< true iff the post is active (R > 0, w == delta)
};

struct SolveResult {
    bool ok = false;
    std::string error;

    int grid_n = kDefaultGridN;
    double side_m = kDefaultSideM;
    double spacing_m = 0.0;    ///< h = side / (n + 1)
    double tension_n_per_m = kDefaultTensionNPerM;
    double pressure_pa = 0.0;

    /// Full deflection field, row-major: field[i0*n + j0] with
    /// i0 = i-1 (x direction) and j0 = j-1 (y direction).  Downward
    /// positive, metres.  Empty when include_field == false.
    std::vector<double> field;

    double max_deflection_m = 0.0;
    int max_i = 0;             ///< 1-based location of the maximum
    int max_j = 0;
    double max_x_m = 0.0;
    double max_y_m = 0.0;

    std::vector<PostResult> posts;

    /// Indices into SolveRequest::posts of active (contacting) posts.
    std::vector<int> contact_indices;

    /// Diagnostics.
    int cg_iterations_total = 0;
    int cg_solves = 0;
    double final_relative_residual = 0.0;
    double peak_rss_kb = 0.0;  ///< getrusage(RUSAGE_SELF) high-water mark

    /// Global equilibrium bookkeeping (nodal FD convention).
    double pressure_resultant_n = 0.0; ///< p * (n*h)^2 ... actually p*n^2*h^2
    double sum_post_reactions_n = 0.0;
    double boundary_reaction_n = 0.0;   ///< edge shear resultant inferred by balance
};

/// Resolve a post coordinate specification to 1-based grid indices.
/// Accepts either explicit i/j or physical x/y (snapped to the nearest
/// interior node).  Returns false with an error message on bad input.
bool resolvePostGrid(const PostSpec& post, int n, double side,
                     int& i1, int& j1, double& x, double& y,
                     std::string& err);

/// Run the contact solve.  Thread-safe for distinct requests (no global
/// mutable state except the RSS probe).
SolveResult solve(const SolveRequest& req);

/// Human-readable version string of the library.
const char* version();

}  // namespace membrane

#endif  // MEMBRANE_CONTACT_SOLVER_HPP

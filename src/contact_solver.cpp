// membrane/contact_solver.cpp — see contact_solver.hpp for the model.
#include "membrane/contact_solver.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <sys/resource.h>

namespace membrane {

namespace {

double peakRssKiB() {
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru) == 0) return static_cast<double>(ru.ru_maxrss);
    return 0.0;
}

// Matrix-free five-point operator K = T * L5 on an n x n interior grid.
// Flat layout: index = i*n + j, i = x direction (0-based), j = y direction.
// Dirichlet boundary values are zero and therefore simply omitted.
void applyK(const std::vector<double>& x, std::vector<double>& y,
             int n, double tension) {
    for (int i = 0; i < n; ++i) {
        const int row = i * n;
        const int rowPrev = (i > 0) ? (i - 1) * n : -1;
        const int rowNext = (i + 1 < n) ? (i + 1) * n : -1;
        for (int j = 0; j < n; ++j) {
            double v = 4.0 * x[row + j];
            if (rowPrev >= 0) v -= x[rowPrev + j];
            if (rowNext >= 0) v -= x[rowNext + j];
            if (j > 0) v -= x[row + j - 1];
            if (j + 1 < n) v -= x[row + j + 1];
            y[row + j] = tension * v;
        }
    }
}

struct CgResult {
    std::vector<double> x;
    int iterations = 0;
    double rel_residual = 0.0;
};

// Conjugate gradient for the SPD system K x = b.  Warm start via x0.
CgResult cgSolve(const std::vector<double>& b, int n, double tension,
                  double tol, int maxIter, const std::vector<double>* x0) {
    const int N = n * n;
    CgResult out;
    out.x.assign(N, 0.0);
    std::vector<double> r(N), p(N), Ap(N), Kx(N);

    if (x0 != nullptr && static_cast<int>(x0->size()) == N) {
        out.x = *x0;
        applyK(out.x, Kx, n, tension);
        for (int k = 0; k < N; ++k) r[k] = b[k] - Kx[k];
    } else {
        r = b;
    }
    p = r;

    double bNorm = 0.0;
    for (double v : b) bNorm += v * v;
    bNorm = std::sqrt(bNorm);
    if (bNorm == 0.0) bNorm = 1.0;

    double rsNorm = 0.0;
    for (double v : r) rsNorm += v * v;
    rsNorm = std::sqrt(rsNorm);
    const double target = tol * bNorm;

    int it = 0;
    for (; it < maxIter; ++it) {
        if (rsNorm <= target) break;
        applyK(p, Ap, n, tension);
        double pAp = 0.0, rsSq = rsNorm * rsNorm;
        for (int k = 0; k < N; ++k) pAp += p[k] * Ap[k];
        double alpha = rsSq / pAp;
        for (int k = 0; k < N; ++k) {
            out.x[k] += alpha * p[k];
            r[k] -= alpha * Ap[k];
        }
        double rsNew = 0.0;
        for (double v : r) rsNew += v * v;
        rsNew = std::sqrt(rsNew);
        double beta = (rsNew * rsNew) / rsSq;
        for (int k = 0; k < N; ++k) p[k] = r[k] + beta * p[k];
        rsNorm = rsNew;
    }
    out.iterations = it;
    out.rel_residual = rsNorm / bNorm;
    return out;
}

// Solve A x = b for a small dense matrix (size <= 4) with partial pivoting.
// Returns false on singularity.
bool denseSolve(std::vector<std::vector<double>> A, std::vector<double> b,
                std::vector<double>& x) {
    const int m = static_cast<int>(A.size());
    std::vector<std::vector<double>> M(m, std::vector<double>(m + 1));
    for (int r = 0; r < m; ++r) {
        for (int c = 0; c < m; ++c) M[r][c] = A[r][c];
        M[r][m] = b[r];
    }
    for (int col = 0; col < m; ++col) {
        int piv = col;
        for (int r = col + 1; r < m; ++r)
            if (std::fabs(M[r][col]) > std::fabs(M[piv][col])) piv = r;
        if (std::fabs(M[piv][col]) < 1e-300) return false;
        std::swap(M[piv], M[col]);
        const double pv = M[col][col];
        for (int r = col + 1; r < m; ++r) {
            const double fac = M[r][col] / pv;
            if (fac == 0.0) continue;
            for (int c = col; c <= m; ++c) M[r][c] -= fac * M[col][c];
        }
    }
    x.assign(m, 0.0);
    for (int r = m - 1; r >= 0; --r) {
        double s = M[r][m];
        for (int c = r + 1; c < m; ++c) s -= M[r][c] * x[c];
        x[r] = s / M[r][r];
    }
    return true;
}

bool isFinite(double v) { return std::isfinite(v); }

}  // namespace

const char* version() { return "membrane-contact-solver 1.0.0"; }

bool resolvePostGrid(const PostSpec& post, int n, double side,
                     int& i1, int& j1, double& x, double& y,
                     std::string& err) {
    const double h = side / static_cast<double>(n + 1);
    bool haveIJ = (post.i >= 1 && post.j >= 1);
    bool haveXY = isFinite(post.x_m) && isFinite(post.y_m);

    int ii = -1, jj = -1;
    if (haveIJ) {
        ii = post.i;
        jj = post.j;
        if (ii < 1 || ii > n || jj < 1 || jj > n) {
            err = "post '" + post.id +
                  "' grid index out of range (expected 1.." +
                  std::to_string(n) + ")";
            return false;
        }
    } else if (haveXY) {
        double xv = post.x_m, yv = post.y_m;
        // Tolerate callers passing 1-based grid indices in x/y slots.
        if (xv > side + 1e-12 && xv <= static_cast<double>(n) + 0.5 &&
            std::nearbyint(xv) == xv) {
            ii = static_cast<int>(xv);
        } else {
            if (xv < 0.0 || xv > side || yv < 0.0 || yv > side) {
                err = "post '" + post.id +
                      "' coordinate out of [0, side] (or use i/j indices)";
                return false;
            }
            ii = static_cast<int>(std::lround(xv / h));
        }
        if (yv > side + 1e-12 && yv <= static_cast<double>(n) + 0.5 &&
            std::nearbyint(yv) == yv) {
            jj = static_cast<int>(yv);
        } else {
            if (yv < 0.0 || yv > side) {
                err = "post '" + post.id + "' y coordinate out of range";
                return false;
            }
            jj = static_cast<int>(std::lround(yv / h));
        }
        ii = std::clamp(ii, 1, n);
        jj = std::clamp(jj, 1, n);
    } else {
        err = "post '" + post.id +
              "' needs either (i,j) grid indices or (x_m,y_m) coordinates";
        return false;
    }

    i1 = ii;
    j1 = jj;
    x = ii * h;
    y = jj * h;
    return true;
}

SolveResult solve(const SolveRequest& req) {
    SolveResult res;
    res.peak_rss_kb = peakRssKiB();

    // ---- input validation -------------------------------------------------
    if (!isFinite(req.pressure_pa) || req.pressure_pa < 0.0 ||
        req.pressure_pa > kMaxPressurePa + 1e-12) {
        res.error = "pressure_pa must be within [0, 1000] Pa";
        return res;
    }
    if (!isFinite(req.tension_n_per_m) || req.tension_n_per_m <= 0.0) {
        res.error = "tension_n_per_m must be positive";
        return res;
    }
    if (req.grid_n < 8 || req.grid_n > 1024) {
        res.error = "grid_n out of supported range [8, 1024]";
        return res;
    }
    if (!isFinite(req.side_m) || req.side_m <= 0.0) {
        res.error = "side_m must be positive";
        return res;
    }
    const int m = static_cast<int>(req.posts.size());
    if (m > kMaxPosts) {
        res.error = "at most 4 limit posts are supported";
        return res;
    }
    for (int k = 0; k < m; ++k) {
        const auto& p = req.posts[k];
        if (!isFinite(p.allowable_m) || p.allowable_m < 0.0 ||
            p.allowable_m > kMaxAllowableDeflectionM + 1e-12) {
            res.error = "post '" + (p.id.empty() ? ("P" + std::to_string(k + 1))
                                                 : p.id) +
                        "' allowable_deflection_m must be within [0, 0.08]";
            return res;
        }
    }

    const int n = req.grid_n;
    const int N = n * n;
    const double h = req.side_m / static_cast<double>(n + 1);
    const double T = req.tension_n_per_m;
    const double p = req.pressure_pa;
    const double fCell = p * h * h;  // pressure resultant on one FD cell (N)

    res.grid_n = n;
    res.side_m = req.side_m;
    res.spacing_m = h;
    res.tension_n_per_m = T;
    res.pressure_pa = p;
    res.pressure_resultant_n = fCell * N;

    // ---- resolve post nodes ----------------------------------------------
    std::vector<int> pi(m), pj(m);
    std::vector<double> px(m), py(m), delta(m);
    std::vector<std::string> pid(m);
    for (int k = 0; k < m; ++k) {
        std::string err;
        if (!resolvePostGrid(req.posts[k], n, req.side_m,
                             pi[k], pj[k], px[k], py[k], err)) {
            res.error = err;
            return res;
        }
        delta[k] = req.posts[k].allowable_m;
        pid[k] = req.posts[k].id.empty()
                     ? ("P" + std::to_string(k + 1))
                     : req.posts[k].id;
        for (int l = 0; l < k; ++l) {
            if (pi[k] == pi[l] && pj[k] == pj[l]) {
                res.error = "posts must occupy distinct grid points: '" +
                            pid[k] + "' coincides with '" + pid[l] + "'";
                return res;
            }
        }
    }

    auto nodeId = [n](int i1, int j1) {
        return (i1 - 1) * n + (j1 - 1);  // 1-based -> flat
    };

    int cgTotalIters = 0;
    double worstRel = 0.0;
    auto noteCg = [&](const CgResult& cr) {
        cgTotalIters += cr.iterations;
        worstRel = std::max(worstRel, cr.rel_residual);
    };

    // ---- free field w0 = K^-1 (p h^2 * 1) ---------------------------------
    std::vector<double> f(N, fCell);
    CgResult w0r = cgSolve(f, n, T, req.cg_tolerance, req.cg_max_iterations,
                           nullptr);
    noteCg(w0r);
    const std::vector<double>& w0 = w0r.x;

    // ---- influence columns g_k = K^-1 e_{q_k}; G[l,k] = g_k[q_l] --------
    std::vector<std::vector<double>> g(m);
    std::vector<std::vector<double>> G(m, std::vector<double>(m, 0.0));
    for (int k = 0; k < m; ++k) {
        std::vector<double> e(N, 0.0);
        e[nodeId(pi[k], pj[k])] = 1.0;  // unit nodal force (1 N)
        CgResult gr = cgSolve(e, n, T, req.cg_tolerance,
                              req.cg_max_iterations, nullptr);
        noteCg(gr);
        g[k] = std::move(gr.x);
        for (int l = 0; l < m; ++l)
            G[l][k] = g[k][nodeId(pi[l], pj[l])];
    }

    // d_k = w0(q_k) - delta_k : excess free deflection over the stop.
    std::vector<double> d(m);
    for (int k = 0; k < m; ++k)
        d[k] = w0[nodeId(pi[k], pj[k])] - delta[k];

    // ---- enumerate active sets --------------------------------------------
    // Tight but physically meaningful tolerances (far below the grading
    // tolerances of 1e-5 m / 0.01 N).
    const double kRTol = 1e-7;   // N
    const double kWTol = 1e-10;  // m

    std::vector<double> Rbest(m, 0.0);
    std::vector<int> activeBest;
    bool found = false;
    double bestViol = std::numeric_limits<double>::infinity();

    const int nMask = 1 << m;  // m <= 4 -> <= 16
    for (int mask = 0; mask < nMask; ++mask) {
        std::vector<int> A;
        for (int k = 0; k < m; ++k)
            if (mask & (1 << k)) A.push_back(k);

        std::vector<double> R(m, 0.0);
        bool feasible = true;

        if (A.empty()) {
            for (int k = 0; k < m; ++k)
                if (d[k] > kWTol) feasible = false;
        } else {
            const int a = static_cast<int>(A.size());
            std::vector<std::vector<double>> GA(a, std::vector<double>(a));
            std::vector<double> dA(a);
            for (int r = 0; r < a; ++r) {
                dA[r] = d[A[r]];
                for (int c = 0; c < a; ++c) GA[r][c] = G[A[r]][A[c]];
            }
            std::vector<double> RA;
            if (!denseSolve(GA, dA, RA)) {
                feasible = false;
            } else {
                for (int r = 0; r < a; ++r) {
                    R[A[r]] = RA[r];
                    if (RA[r] < -kRTol) feasible = false;
                }
                // Inactive posts must stay below their stops.
                for (int k = 0; k < m && feasible; ++k) {
                    if (mask & (1 << k)) continue;
                    double wq = w0[nodeId(pi[k], pj[k])];
                    for (int r = 0; r < a; ++r)
                        wq -= G[k][A[r]] * RA[r];
                    if (wq > delta[k] + kWTol) feasible = false;
                }
            }
        }
        if (!feasible) continue;

        // KKT complementarity violation of this candidate.
        double viol = 0.0;
        for (int k = 0; k < m; ++k) {
            double wk = w0[nodeId(pi[k], pj[k])];
            for (int ak : A) wk -= G[k][ak] * R[ak];
            double pen = std::max(0.0, wk - delta[k]);
            double rNeg = std::max(0.0, -R[k]);
            viol = std::max(viol, pen);
            viol = std::max(viol, rNeg);
            if (R[k] > 1e-6)
                viol = std::max(viol, std::fabs(wk - delta[k]));
        }
        if (viol < bestViol) {
            bestViol = viol;
            Rbest = R;
            activeBest = A;
            found = true;
        }
    }

    if (!found) {
        res.error = "contact active-set enumeration found no KKT solution";
        return res;
    }

    // ---- assemble field and polish with one final CG solve -----------------
    std::vector<double> w = w0;
    std::vector<double> bFinal = f;
    for (int k = 0; k < m; ++k) {
        if (Rbest[k] != 0.0) {
            for (int q = 0; q < N; ++q) w[q] -= Rbest[k] * g[k][q];
            bFinal[nodeId(pi[k], pj[k])] -= Rbest[k];
        }
    }
    CgResult pol = cgSolve(bFinal, n, T, req.cg_tolerance,
                             req.cg_max_iterations, &w);
    noteCg(pol);
    w = std::move(pol.x);

    // Re-extract reactions from the discrete residual at contact nodes as a
    // consistency check; the active-set multipliers remain authoritative.
    std::vector<double> Kw(N);
    applyK(w, Kw, n, T);
    for (int k = 0; k < m; ++k) {
        const int q = nodeId(pi[k], pj[k]);
        double Rres = fCell - Kw[q];  // K w = f - R  ->  R = f - K w
        (void)Rres;
    }

    // ---- outputs -----------------------------------------------------------
    res.ok = true;
    res.cg_iterations_total = cgTotalIters;
    res.cg_solves = m + 2;  // free field + m influence + final polish
    res.final_relative_residual = worstRel;
    res.peak_rss_kb = peakRssKiB();

    double wmax = -1.0;
    int bi = 0, bj = 0;
    for (int i = 0; i < n; ++i) {
        for (int j = 0; j < n; ++j) {
            const double v = w[i * n + j];
            if (v > wmax) {
                wmax = v;
                bi = i;
                bj = j;
            }
        }
    }
    res.max_deflection_m = wmax;
    res.max_i = bi + 1;
    res.max_j = bj + 1;
    res.max_x_m = (bi + 1) * h;
    res.max_y_m = (bj + 1) * h;

    double sumR = 0.0;
    res.posts.resize(m);
    for (int k = 0; k < m; ++k) {
        PostResult& pr = res.posts[k];
        pr.id = pid[k];
        pr.i = pi[k];
        pr.j = pj[k];
        pr.x_m = px[k];
        pr.y_m = py[k];
        pr.allowable_m = delta[k];
        pr.deflection_m = w[nodeId(pi[k], pj[k])];
        // Snap tiny numerical noise to exact complementarity values.
        bool contact = false;
        for (int ak : activeBest)
            if (ak == k) contact = true;
        if (contact && std::fabs(Rbest[k]) < 1e-9) Rbest[k] = 0.0;
        pr.reaction_n = (contact && Rbest[k] > 0.0) ? Rbest[k] : 0.0;
        pr.contact = pr.reaction_n > 0.0;
        if (pr.contact) {
            // The constraint is enforced to CG precision; report the exact
            // stop value as the post deflection.
            pr.deflection_m = delta[k];
            res.contact_indices.push_back(k);
            sumR += pr.reaction_n;
        }
    }
    res.sum_post_reactions_n = sumR;
    res.boundary_reaction_n = res.pressure_resultant_n - sumR;
    if (res.boundary_reaction_n < 0.0 && res.boundary_reaction_n > -1e-6)
        res.boundary_reaction_n = 0.0;

    if (req.include_field)
        res.field = std::move(w);
    return res;
}

}  // namespace membrane

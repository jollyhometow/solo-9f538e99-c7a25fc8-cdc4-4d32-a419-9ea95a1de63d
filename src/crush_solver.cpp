// crush_solver.cpp — see crush_solver.hpp for the model and conventions.
#include "membrane/crush_solver.hpp"
#include "linalg.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sys/resource.h>

namespace membrane {

namespace {

double peakRssKiB() {
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru) == 0)
        return static_cast<double>(ru.ru_maxrss);
    return 0.0;
}

bool finite(double v) { return std::isfinite(v); }

}  // namespace

CrushTrialResult solveCrushTrial(const CrushTrialRequest& req) {
    CrushTrialResult res;
    res.peak_rss_kb = peakRssKiB();

    // ---- input validation --------------------------------------------------
    const int nlev = static_cast<int>(req.pressure_levels_pa.size());
    if (nlev < 1 || nlev > kMaxCrushLevels) {
        res.error = "pressure_levels_pa must contain 1..32 levels";
        return res;
    }
    for (int t = 0; t < nlev; ++t) {
        double p = req.pressure_levels_pa[t];
        if (!finite(p) || p < 0.0 || p > kMaxPressurePa + 1e-12) {
            res.error = "pressure level #" + std::to_string(t + 1) +
                        " must be within [0, 1000] Pa";
            return res;
        }
    }
    if (!finite(req.tension_n_per_m) || req.tension_n_per_m <= 0.0) {
        res.error = "tension_n_per_m must be positive";
        return res;
    }
    if (req.grid_n < 8 || req.grid_n > 1024) {
        res.error = "grid_n out of supported range [8, 1024]";
        return res;
    }
    if (!finite(req.side_m) || req.side_m <= 0.0) {
        res.error = "side_m must be positive";
        return res;
    }
    const int m = static_cast<int>(req.shims.size());
    if (m < 1 || m > kMaxPosts) {
        res.error = "between 1 and 4 shim posts are required";
        return res;
    }
    for (int k = 0; k < m; ++k) {
        const ShimSpec& s = req.shims[k];
        const std::string id =
            s.id.empty() ? ("P" + std::to_string(k + 1)) : s.id;
        if (!finite(s.initial_gap_m) || s.initial_gap_m < 0.0 ||
            s.initial_gap_m > kMaxAllowableDeflectionM + 1e-12) {
            res.error = "shim '" + id +
                        "' initial_gap_m must be within [0, 0.08]";
            return res;
        }
        if (!finite(s.yield_force_n) || s.yield_force_n <= 0.0 ||
            s.yield_force_n > kMaxYieldForceN) {
            res.error = "shim '" + id +
                        "' yield_force_n must be a positive force in newtons";
            return res;
        }
    }

    const int n = req.grid_n;
    const int N = n * n;
    const double h = req.side_m / static_cast<double>(n + 1);
    const double T = req.tension_n_per_m;

    res.grid_n = n;
    res.side_m = req.side_m;
    res.spacing_m = h;
    res.tension_n_per_m = T;

    // ---- resolve shim post nodes ------------------------------------------
    std::vector<int> pi(m), pj(m);
    std::vector<double> px(m), py(m);
    std::vector<std::string> pid(m);
    std::vector<double> gap(m), fy(m);
    for (int k = 0; k < m; ++k) {
        std::string err;
        PostSpec loc;
        loc.id = req.shims[k].id;
        loc.i = req.shims[k].i;
        loc.j = req.shims[k].j;
        loc.x_m = req.shims[k].x_m;
        loc.y_m = req.shims[k].y_m;
        if (!resolvePostGrid(loc, n, req.side_m,
                             pi[k], pj[k], px[k], py[k], err)) {
            res.error = err;
            return res;
        }
        gap[k] = req.shims[k].initial_gap_m;
        fy[k] = req.shims[k].yield_force_n;
        pid[k] = req.shims[k].id.empty()
                     ? ("P" + std::to_string(k + 1))
                     : req.shims[k].id;
        for (int l = 0; l < k; ++l) {
            if (pi[k] == pi[l] && pj[k] == pj[l]) {
                res.error = "shim posts must occupy distinct grid points: '" +
                            pid[k] + "' coincides with '" + pid[l] + "'";
                return res;
            }
        }
    }

    auto nodeId = [n](int i1, int j1) {
        return (i1 - 1) * n + (j1 - 1);
    };

    int cgTotalIters = 0;
    double worstRel = 0.0;
    int cgSolves = 0;
    auto noteCg = [&](const linalg::CgResult& cr) {
        cgTotalIters += cr.iterations;
        worstRel = std::max(worstRel, cr.rel_residual);
        ++cgSolves;
    };

    // ---- free field at the maximum pressure (linear in p -> scale per level)
    double pMax = 0.0;
    for (double p : req.pressure_levels_pa) pMax = std::max(pMax, p);
    std::vector<double> w0max;
    if (pMax > 0.0) {
        std::vector<double> f(N, pMax * h * h);
        linalg::CgResult wr = linalg::cgSolve(
            f, n, T, req.cg_tolerance, req.cg_max_iterations, nullptr);
        noteCg(wr);
        w0max = std::move(wr.x);
    } else {
        w0max.assign(N, 0.0);
    }

    // ---- influence columns g_k = K^-1 e_{q_k}; G[l,k] = g_k[q_l] ---------
    std::vector<std::vector<double>> G(m, std::vector<double>(m, 0.0));
    for (int k = 0; k < m; ++k) {
        std::vector<double> e(N, 0.0);
        e[nodeId(pi[k], pj[k])] = 1.0;
        linalg::CgResult gr = linalg::cgSolve(
            e, n, T, req.cg_tolerance, req.cg_max_iterations, nullptr);
        noteCg(gr);
        for (int l = 0; l < m; ++l)
            G[l][k] = gr.x[nodeId(pi[l], pj[l])];
    }

    // Tight but physically meaningful tolerances (grading tolerances are
    // 0.01 N and 0.01 mm, orders of magnitude looser).
    const double kRTol = 1e-7;   // N
    const double kWTol = 1e-10;  // m

    // Permanent compression c_k starts at zero (brand-new shims).
    std::vector<double> crush(m, 0.0);
    std::vector<double> delta = gap;  // effective stop = gap + crush

    res.levels.reserve(nlev);

    for (int t = 0; t < nlev; ++t) {
        const double p = req.pressure_levels_pa[t];
        const double scale = (pMax > 0.0) ? (p / pMax) : 0.0;
        std::vector<double> w0q(m);
        for (int k = 0; k < m; ++k)
            w0q[k] = scale * w0max[nodeId(pi[k], pj[k])];

        // d_k = free excess over the current effective stop.
        std::vector<double> d(m);
        for (int k = 0; k < m; ++k) d[k] = w0q[k] - delta[k];

        // ---- enumerate 3^m box states ------------------------------------
        // state: 0 = lower bound (detached, R=0),
        //        1 = interior (rigid, w = delta, 0 < R < F),
        //        2 = upper bound (yielding, R = F).
        std::vector<double> Rbest(m, 0.0);
        std::vector<int> stateBest(m, 0);
        bool found = false;
        double bestViol = std::numeric_limits<double>::infinity();

        int totalCodes = 1;
        for (int k = 0; k < m; ++k) totalCodes *= 3;
        for (int code = 0; code < totalCodes; ++code) {
            std::vector<int> state(m);
            int c = code;
            for (int k = 0; k < m; ++k) {
                state[k] = c % 3;
                c /= 3;
            }
            std::vector<int> interior, upper;
            for (int k = 0; k < m; ++k) {
                if (state[k] == 1) interior.push_back(k);
                if (state[k] == 2) upper.push_back(k);
            }

            std::vector<double> R(m, 0.0);
            for (int k : upper) R[k] = fy[k];
            bool feasible = true;

            if (!interior.empty()) {
                const int a = static_cast<int>(interior.size());
                std::vector<std::vector<double>> A(
                    a, std::vector<double>(a));
                std::vector<double> b(a);
                for (int r = 0; r < a; ++r) {
                    b[r] = d[interior[r]];
                    for (int u : upper)
                        b[r] -= G[interior[r]][u] * fy[u];
                    for (int cc = 0; cc < a; ++cc)
                        A[r][cc] = G[interior[r]][interior[cc]];
                }
                std::vector<double> Ri;
                if (!linalg::denseSolve(A, b, Ri)) {
                    feasible = false;
                } else {
                    for (int r = 0; r < a; ++r) {
                        R[interior[r]] = Ri[r];
                        if (Ri[r] < -kRTol || Ri[r] > fy[interior[r]] + kRTol)
                            feasible = false;
                    }
                }
            }
            if (!feasible) continue;

            // Post-node deflections for this candidate reaction vector.
            std::vector<double> w(m);
            for (int k = 0; k < m; ++k) {
                w[k] = w0q[k];
                for (int l = 0; l < m; ++l) w[k] -= G[k][l] * R[l];
            }

            // Complementarity feasibility for the bound-constrained states.
            for (int k = 0; k < m && feasible; ++k) {
                if (state[k] == 0 && w[k] > delta[k] + kWTol)
                    feasible = false;                 // penetration while detached
                if (state[k] == 2 && w[k] < delta[k] - kWTol)
                    feasible = false;                 // gap while at yield force
                if (state[k] == 1 &&
                    std::fabs(w[k] - delta[k]) > 1e-9)
                    feasible = false;
            }
            if (!feasible) continue;

            // KKT violation of this candidate (used when exact-boundary
            // enumeration leaves more than one admissible assignment).
            double viol = 0.0;
            for (int k = 0; k < m; ++k) {
                double pen = std::max(0.0, w[k] - delta[k]);
                double rNeg = std::max(0.0, -R[k]);
                double rOver = std::max(0.0, R[k] - fy[k]);
                viol = std::max(viol, pen);
                viol = std::max(viol, rNeg);
                viol = std::max(viol, rOver);
                if (R[k] > 1e-6 && R[k] < fy[k] - 1e-6)
                    viol = std::max(viol, std::fabs(w[k] - delta[k]));
            }
            if (viol < bestViol) {
                bestViol = viol;
                Rbest = R;
                stateBest = state;
                found = true;
            }
        }

        if (!found) {
            res.error = "crush trial level #" + std::to_string(t + 1) +
                        ": box-constrained enumeration found no KKT solution";
            return res;
        }

        // ---- deflections and irreversible permanent compression ----------
        std::vector<double> w(m);
        for (int k = 0; k < m; ++k) {
            w[k] = w0q[k];
            for (int l = 0; l < m; ++l) w[k] -= G[k][l] * Rbest[l];
        }

        CrushLevelResult lv;
        lv.level = t + 1;
        lv.pressure_pa = p;
        lv.pressure_resultant_n = p * h * h * N;
        lv.shims.resize(m);
        double sumR = 0.0;

        for (int k = 0; k < m; ++k) {
            const bool yielding = stateBest[k] == 2;
            const bool rigid = stateBest[k] == 1;
            double Rk = Rbest[k];
            if (yielding) Rk = fy[k];
            if (std::fabs(Rk) < 1e-9) Rk = 0.0;

            // A yielding shim crushes exactly enough to re-seat the stop;
            // compression is monotone and never springs back.
            if (w[k] > delta[k] + kWTol) {
                crush[k] += w[k] - delta[k];
                delta[k] = w[k];
            }
            if (yielding) {
                // The plastic step leaves the post exactly at the new stop.
                w[k] = delta[k];
            } else if (rigid) {
                w[k] = delta[k];
            }

            ShimLevelResult& sr = lv.shims[k];
            sr.id = pid[k];
            sr.i = pi[k];
            sr.j = pj[k];
            sr.x_m = px[k];
            sr.y_m = py[k];
            sr.initial_gap_m = gap[k];
            sr.yield_force_n = fy[k];
            sr.effective_stop_m = delta[k];
            sr.deflection_m = w[k];
            sr.reaction_n = Rk;
            sr.permanent_compression_m = crush[k];
            sr.permanent_compression_mm = crush[k] * 1000.0;
            sr.contact = Rk > 0.0;
            sr.yielding = yielding;
            sr.state = yielding ? "yielding"
                                : (rigid ? "rigid" : "detached");
            sumR += Rk;
        }
        lv.sum_reactions_n = sumR;
        lv.boundary_reaction_n = lv.pressure_resultant_n - sumR;
        if (lv.boundary_reaction_n < 0.0 && lv.boundary_reaction_n > -1e-6)
            lv.boundary_reaction_n = 0.0;
        res.levels.push_back(std::move(lv));
    }

    res.ok = true;
    res.cg_iterations_total = cgTotalIters;
    res.cg_solves = cgSolves;
    res.final_relative_residual = worstRel;
    res.peak_rss_kb = peakRssKiB();
    return res;
}

}  // namespace membrane

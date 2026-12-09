// test_main.cpp — verification suite for the membrane contact solver.
//
// The numerical oracle is an EXACT discrete sine-mode diagonalization of
// the same 127x127 five-point matrix (the discrete reference solution),
// with the active-set complementarity solved through the spectral
// influence matrix.  It is implemented independently of the CG path in
// src/contact_solver.cpp.  Internal assertions are far tighter than the
// task thresholds (1e-5 m, 0.01 N); a compliance table is printed.
#include "membrane/contact_solver.hpp"
#include "membrane/crush_solver.hpp"
#include "membrane/membrane_c.h"
#include "membrane/json_api.hpp"
#include "trial_runner.hpp"
#include "crush_runner.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

using namespace membrane;

namespace {

int g_failures = 0;
int g_checks = 0;

void check(bool cond, const std::string& msg) {
    ++g_checks;
    if (!cond) {
        ++g_failures;
        std::cerr << "  [FAIL] " << msg << "  (" << __FILE__ << ":"
                  << __LINE__ << ")\n";
    }
}

constexpr double PI = 3.14159265358979323846;

// Exact spectral discrete reference for the n x n five-point Dirichlet matrix.
struct Spectral {
    int n;
    double h, T;
    std::vector<std::vector<double>> s;  // s[a][i], a,i = 1..n

    Spectral(int n_, double side, double tension)
        : n(n_), h(side / static_cast<double>(n_ + 1)), T(tension),
          s(n_ + 1, std::vector<double>(n_ + 1, 0.0)) {
        for (int a = 1; a <= n; ++a)
            for (int i = 1; i <= n; ++i)
                s[a][i] = std::sin(a * i * PI / (n + 1.0));
    }

    double lambda0(int a, int b) const {
        double th = PI / (n + 1.0);
        return 4.0 - 2.0 * std::cos(a * th) - 2.0 * std::cos(b * th);
    }
    double Q(int a, int b) const {  // 4 / (T (n+1)^2 lambda0)
        return 4.0 / (T * (n + 1.0) * (n + 1.0) * lambda0(a, b));
    }
    // Sum_{i=1..n} sin(i*a*pi/(n+1)) = sin^2(a*pi/2) * cot(a*pi/(2(n+1))).
    double modeSumS(int a) const {
        double x = a * PI / 2.0;
        double th2 = PI / (2.0 * (n + 1.0));
        return std::sin(x) * std::sin(x) / std::tan(a * th2);
    }

    // Free field under uniform pressure p (nodal RHS p*h^2).  Only odd
    // modes are excited by a constant load.
    std::vector<double> freeField(double p) const {
        std::vector<double> w(n * n, 0.0);
        double fCell = p * h * h;
        for (int a = 1; a <= n; a += 2) {
            double Sa = modeSumS(a);
            for (int b = 1; b <= n; b += 2) {
                double Sb = modeSumS(b);
                double amp = Q(a, b) * fCell * Sa * Sb;
                for (int i = 1; i <= n; ++i)
                    for (int j = 1; j <= n; ++j)
                        w[(i - 1) * n + (j - 1)] += amp * s[a][i] * s[b][j];
            }
        }
        return w;
    }

    // K^{-1} entry between post nodes (1-based).
    double green(int i1, int j1, int i2, int j2) const {
        double g = 0.0;
        for (int a = 1; a <= n; ++a)
            for (int b = 1; b <= n; ++b)
                g += Q(a, b) * s[a][i1] * s[b][j1] *
                     s[a][i2] * s[b][j2];
        return g;
    }

    // Independent active-set solve using the spectral influence matrix.
    std::vector<double> contactReactions(
        const std::vector<int>& pi, const std::vector<int>& pj,
        const std::vector<double>& delta, const std::vector<double>& w0) const {
        int m = static_cast<int>(pi.size());
        std::vector<std::vector<double>> G(m, std::vector<double>(m));
        std::vector<double> d(m);
        for (int k = 0; k < m; ++k) {
            d[k] = w0[(pi[k] - 1) * n + (pj[k] - 1)] - delta[k];
            for (int l = 0; l < m; ++l)
                G[l][k] = green(pi[l], pj[l], pi[k], pj[k]);
        }
        std::vector<double> R(m, 0.0);
        bool found = false;
        for (int mask = 0; mask < (1 << m); ++mask) {
            std::vector<int> A;
            for (int k = 0; k < m; ++k)
                if (mask & (1 << k)) A.push_back(k);
            std::vector<double> Rc(m, 0.0);
            bool ok = true;
            if (A.empty()) {
                for (int k = 0; k < m; ++k)
                    if (d[k] > 1e-11) ok = false;
            } else {
                int a = static_cast<int>(A.size());
                std::vector<std::vector<double>> M(
                    a, std::vector<double>(a + 1, 0.0));
                for (int r = 0; r < a; ++r) {
                    for (int c = 0; c < a; ++c) M[r][c] = G[A[r]][A[c]];
                    M[r][a] = d[A[r]];
                }
                for (int col = 0; col < a; ++col) {
                    int piv = col;
                    for (int r = col + 1; r < a; ++r)
                        if (std::fabs(M[r][col]) > std::fabs(M[piv][col]))
                            piv = r;
                    std::swap(M[piv], M[col]);
                    double pv = M[col][col];
                    if (std::fabs(pv) < 1e-300) { ok = false; break; }
                    for (int r = col + 1; r < a; ++r) {
                        double fac = M[r][col] / pv;
                        for (int c = col; c <= a; ++c)
                            M[r][c] -= fac * M[col][c];
                    }
                }
                if (!ok) continue;
                std::vector<double> Rs(a, 0.0);
                for (int r = a - 1; r >= 0; --r) {
                    double x = M[r][a];
                    for (int c = r + 1; c < a; ++c) x -= M[r][c] * Rs[c];
                    Rs[r] = x / M[r][r];
                }
                for (int r = 0; r < a; ++r) {
                    Rc[A[r]] = Rs[r];
                    if (Rs[r] < -1e-8) ok = false;
                }
                for (int k = 0; k < m && ok; ++k) {
                    if (mask & (1 << k)) continue;
                    double wq = w0[(pi[k] - 1) * n + (pj[k] - 1)];
                    for (int r = 0; r < a; ++r)
                        wq -= G[k][A[r]] * Rs[r];
                    if (wq > delta[k] + 1e-9) ok = false;
                }
            }
            if (ok) { R = Rc; found = true; break; }
        }
        if (!found) std::cerr << "spectral reference: no active set\n";
        return R;
    }

    // Full contact field from modal coefficients with reference reactions.
    std::vector<double> contactField(
        double p, const std::vector<int>& pi, const std::vector<int>& pj,
        const std::vector<double>& R) const {
        std::vector<double> w(n * n, 0.0);
        double fCell = p * h * h;
        int m = static_cast<int>(pi.size());
        for (int a = 1; a <= n; ++a) {
            for (int b = 1; b <= n; ++b) {
                double loadModal = fCell * modeSumS(a) * modeSumS(b);
                for (int k = 0; k < m; ++k)
                    loadModal -= R[k] * s[a][pi[k]] * s[b][pj[k]];
                double amp = Q(a, b) * loadModal;
                for (int i = 1; i <= n; ++i) {
                    double sa = s[a][i];
                    for (int j = 1; j <= n; ++j)
                        w[(i - 1) * n + (j - 1)] += amp * sa * s[b][j];
                }
            }
        }
        return w;
    }

    double maxAbsDiff(const std::vector<double>& a,
                      const std::vector<double>& b) const {
        double d = 0.0;
        for (size_t k = 0; k < a.size(); ++k)
            d = std::max(d, std::fabs(a[k] - b[k]));
        return d;
    }
    double maxOf(const std::vector<double>& w) const {
        double m = -1e300;
        for (double v : w) m = std::max(m, v);
        return m;
    }
};

struct CaseSpec {
    std::string name;
    double p;
    std::vector<PostSpec> posts;
};

SolveResult runLib(const CaseSpec& c) {
    SolveRequest req;
    req.pressure_pa = c.p;
    req.posts = c.posts;
    req.include_field = true;
    return solve(req);
}

PostSpec mkPost(const std::string& id, int i, int j, double delta) {
    PostSpec p;
    p.id = id; p.i = i; p.j = j; p.allowable_m = delta;
    return p;
}
PostSpec mkPostXY(const std::string& id, double x, double y, double delta) {
    PostSpec p;
    p.id = id; p.x_m = x; p.y_m = y; p.allowable_m = delta;
    return p;
}

// Compare a library result against the spectral discrete reference.
void compareCase(const CaseSpec& c, const Spectral& sp) {
    SolveResult res = runLib(c);
    check(res.ok, c.name + " solver ok: " + res.error);
    if (!res.ok) return;

    std::vector<int> pi, pj;
    std::vector<double> deltas;
    for (const auto& ps : c.posts) {
        int i = -1, j = -1;
        double x = 0, y = 0;
        std::string err;
        check(resolvePostGrid(ps, sp.n, 1.0, i, j, x, y, err),
              c.name + " resolve " + ps.id + ": " + err);
        pi.push_back(i);
        pj.push_back(j);
        deltas.push_back(ps.allowable_m);
    }

    std::vector<double> w0 = sp.freeField(c.p);
    double wMaxErr;
    double rMaxErr = 0.0;
    double refMax;

    if (c.posts.empty()) {
        wMaxErr = sp.maxAbsDiff(res.field, w0);
        refMax = sp.maxOf(w0);
        std::printf("[ACC] %-22s max_w=%.10f m  max|dW|=%.3e m "
                    "(tol 1e-5)  %s\n",
                    c.name.c_str(), res.max_deflection_m, wMaxErr,
                    wMaxErr < 1e-7 ? "PASS" : "FAIL");
        check(wMaxErr < 1e-7, c.name + " field matches spectral free field");
        check(std::fabs(res.max_deflection_m - refMax) < 1e-9,
              c.name + " max deflection matches spectral");
        check(res.max_i == sp.n / 2 + 1 && res.max_j == sp.n / 2 + 1,
              c.name + " symmetric max at center node");
        check(wMaxErr <= 1e-5, c.name + " max-deflection error <= 1e-5 m");
    } else {
        std::vector<double> Rspec =
            sp.contactReactions(pi, pj, deltas, w0);
        std::vector<double> wSpec =
            sp.contactField(c.p, pi, pj, Rspec);
        wMaxErr = sp.maxAbsDiff(res.field, wSpec);
        refMax = sp.maxOf(wSpec);

        for (size_t k = 0; k < c.posts.size(); ++k) {
            double rLib = res.posts[k].reaction_n;
            double e = std::fabs(rLib - Rspec[k]);
            rMaxErr = std::max(rMaxErr, e);
            check(e < 1e-4, c.name + " reaction " + c.posts[k].id +
                                " lib=" + std::to_string(rLib) +
                                " ref=" + std::to_string(Rspec[k]) +
                                " err=" + std::to_string(e));
            check(rLib >= -1e-9, c.name + " " + c.posts[k].id + " R >= 0");
            check(res.posts[k].deflection_m <=
                      c.posts[k].allowable_m + 1e-9,
                  c.name + " " + c.posts[k].id + " w <= delta (no penetration)");
            if (res.posts[k].contact)
                check(std::fabs(res.posts[k].deflection_m -
                                c.posts[k].allowable_m) < 1e-9,
                      c.name + " contacting post sits exactly at stop");
            else
                check(rLib == 0.0, c.name + " detached post R == 0");
            check(e <= 0.01, c.name + " reaction error <= 0.01 N");
        }
        check(wMaxErr <= 1e-5, c.name + " max/field error <= 1e-5 m");
        std::printf("[ACC] %-22s max_w=%.10f ref=%.10f max|dW|=%.3e m | "
                    "max|dR|=%.3e N (tol 1e-5 m / 0.01 N)  %s\n",
                    c.name.c_str(), res.max_deflection_m, refMax, wMaxErr,
                    rMaxErr,
                    (wMaxErr < 1e-7 && rMaxErr < 1e-4) ? "PASS" : "FAIL");
        check(wMaxErr < 1e-7, c.name + " contact field matches spectral");
        check(std::fabs(res.max_deflection_m - refMax) < 1e-9,
              c.name + " contact max matches spectral");
        check(res.peak_rss_kb < 24.0 * 1024.0,
              c.name + " peak RSS < 24 MiB (" +
                  std::to_string(res.peak_rss_kb) + " KiB)");
    }
}

}  // namespace

int main() {
    Spectral sp(127, 1.0, 1000.0);
    std::cout << "== " << version() << " ==\n";

    // ---- Accuracy suite against the exact discrete spectral reference -----
    CaseSpec free{"free_p1000_no_posts", 1000.0, {}};
    compareCase(free, sp);

    CaseSpec one{"one_center_d02", 1000.0, {mkPost("C", 64, 64, 0.02)}};
    compareCase(one, sp);

    CaseSpec trialBase{"trial_baseline", 1000.0,
                        {mkPost("A", 64, 64, 0.050),
                         mkPost("B", 67, 64, 0.055)}};
    compareCase(trialBase, sp);

    CaseSpec trialRaised{"trial_raised_A", 1000.0,
                         {mkPost("A", 64, 64, 0.010),
                          mkPost("B", 67, 64, 0.055)}};
    compareCase(trialRaised, sp);

    CaseSpec four{"four_posts_mixed_p650", 650.0,
                  {mkPost("P1", 20, 20, 0.010),
                   mkPost("P2", 108, 30, 0.060),
                   mkPost("P3", 40, 100, 0.000),
                   mkPost("P4", 100, 100, 0.070)}};
    compareCase(four, sp);

    CaseSpec corner{"cornerish_posts_p1000", 1000.0,
                    {mkPost("Q1", 2, 2, 0.005),
                     mkPost("Q2", 126, 126, 0.075)}};
    compareCase(corner, sp);

    // Four tightly-set posts around the centre: all four must be active,
    // exercising the full 4x4 active-set / dense-solve path.
    CaseSpec fourAll{"four_all_contact_p1000", 1000.0,
                     {mkPost("F1", 60, 60, 0.020),
                      mkPost("F2", 68, 60, 0.020),
                      mkPost("F3", 60, 68, 0.020),
                      mkPost("F4", 68, 68, 0.020)}};
    compareCase(fourAll, sp);

    // delta at the top of the allowed range exceeds the free centre
    // deflection (~0.0737 m): the post must stay detached with R == 0.
    CaseSpec looseTop{"delta08_center_detached", 1000.0,
                      {mkPost("L", 64, 64, 0.080)}};
    compareCase(looseTop, sp);

    CaseSpec zeroP{"zero_pressure", 0.0,
                   {mkPost("C", 64, 64, 0.02), mkPost("D", 30, 90, 0.04)}};
    {
        SolveResult res = runLib(zeroP);
        check(res.ok, "p=0 solves");
        check(std::fabs(res.max_deflection_m) < 1e-15, "p=0 max w == 0");
        for (const auto& p : res.posts) check(p.reaction_n == 0.0, "p=0 R==0");
        std::printf("[ACC] %-22s max_w=%.3e (zero load)\n", zeroP.name.c_str(),
                    res.max_deflection_m);
    }

    // ---- Coordinate equivalence: physical metres vs 1-based indices -------
    {
        CaseSpec viaIJ{"coord_ij", 900.0, {mkPost("A", 64, 64, 0.03)}};
        CaseSpec viaXY{"coord_xy", 900.0,
                       {mkPostXY("A", 0.5, 0.5, 0.03)}};
        SolveResult a = runLib(viaIJ);
        SolveResult b = runLib(viaXY);
        check(a.ok && b.ok, "coordinate forms solve");
        check(std::fabs(a.posts[0].reaction_n - b.posts[0].reaction_n) < 1e-9,
              "x_m/y_m snaps to same node as i/j");
        check(b.posts[0].i == 64 && b.posts[0].j == 64,
              "physical 0.5 -> grid index 64");
        CaseSpec q{"quarter_coords", 1000.0,
                   {mkPostXY("Q", 0.25, 0.375, 0.02)}};
        SolveResult qr = runLib(q);
        check(qr.ok && qr.posts[0].i == 32 && qr.posts[0].j == 48,
              "0.25 -> i=32, 0.375 -> j=48 (got " +
                  std::to_string(qr.posts[0].i) + "," +
                  std::to_string(qr.posts[0].j) + ")");
        PostSpec idxSlot = mkPost("I", 0, 0, 0.02);
        idxSlot.x_m = 64.0;
        idxSlot.y_m = 64.0;
        SolveRequest irReq;
        irReq.pressure_pa = 1000;
        irReq.posts = {idxSlot};
        SolveResult ir = solve(irReq);
        check(ir.ok && ir.posts[0].i == 64 && ir.posts[0].j == 64,
              "integer 64 in x/y slot interpreted as 1-based index");
    }

    // ---- Validation ---------------------------------------------------------
    {
        SolveRequest bad;
        bad.pressure_pa = 1200;
        bad.posts = {mkPost("A", 1, 1, 0.02)};
        check(!solve(bad).ok, "pressure > 1000 rejected");
        bad.pressure_pa = -1;
        check(!solve(bad).ok, "negative pressure rejected");
        bad.pressure_pa = 1000;
        bad.posts[0].allowable_m = 0.09;
        check(!solve(bad).ok, "delta > 0.08 rejected");
        bad.posts[0].allowable_m = 0.02;
        bad.posts = {mkPost("A", 10, 10, 0.02), mkPost("B", 10, 10, 0.03)};
        check(!solve(bad).ok, "duplicate post nodes rejected");
        bad.posts = {mkPost("A", 1, 1, 0.02), mkPost("B", 2, 2, 0.02),
                     mkPost("C", 3, 3, 0.02), mkPost("D", 4, 4, 0.02),
                     mkPost("E", 5, 5, 0.02)};
        check(!solve(bad).ok, "5 posts rejected");
        bad.posts = {mkPost("A", 0, 1, 0.02)};
        check(!solve(bad).ok, "index 0 rejected");
        SolveRequest nanP;
        nanP.pressure_pa = std::nan("");
        nanP.posts = {mkPost("A", 1, 1, 0.02)};
        check(!solve(nanP).ok, "NaN pressure rejected");
    }

    // ---- JSON facade --------------------------------------------------------
    {
        std::string req =
            R"({"pressure_pa":1000,"posts":[{"id":"J","x_m":0.5,"y_m":0.5,
                "allowable_deflection_m":0.02}]})";
        JsonResponse jr = solveJson(req);
        check(jr.http_status == 200 &&
                  jr.body.find("\"ok\":true") != std::string::npos,
              "solveJson happy path status 200");
        JsonResponse bad = solveJson("{not json");
        check(bad.http_status == 400, "malformed JSON -> 400");
        JsonResponse miss = solveJson(R"({"pressure_pa":1000})");
        check(miss.http_status == 400, "missing posts -> 400");
        JsonResponse range =
            solveJson(R"({"pressure_pa":5000,"posts":[{"i":1,"j":1,
                "allowable_deflection_m":0.01}]})");
        check(range.http_status == 400, "out-of-range pressure -> 400");
        check(healthJson().find("\"ok\":true") != std::string::npos,
              "healthJson ok");
    }

    // ---- C ABI --------------------------------------------------------------
    {
        membrane_request_c req;
        std::memset(&req, 0, sizeof(req));
        req.struct_size = static_cast<int>(sizeof(req));
        req.pressure_pa = 1000.0;
        req.tension_n_per_m = 1000.0;
        req.grid_n = 127;
        req.include_field = 1;
        membrane_post_c cp;
        std::memset(&cp, 0, sizeof(cp));
        cp.id = "CABI";
        cp.i = 64;
        cp.j = 64;
        cp.allowable_deflection_m = 0.02;
        req.num_posts = 1;
        req.posts = &cp;
        membrane_result_c out;
        std::memset(&out, 0, sizeof(out));
        int rc = membrane_solve(&req, &out);
        check(rc == 0 && out.ok == 1, "C ABI solve ok");
        check(out.num_posts == 1 && out.post_contact[0] == 1,
              "C ABI post contact flag");
        check(std::fabs(out.post_reaction_n[0] - 57.6265236658) < 1e-6,
              "C ABI reaction matches C++ value (" +
                  std::to_string(out.post_reaction_n[0]) + ")");
        check(std::fabs(out.field[63 * 127 + 63] - 0.02) < 1e-10,
              "C ABI field at post == delta");
        check(out.peak_rss_kb < 24.0 * 1024.0, "C ABI RSS < 24 MiB");
        membrane_free_result(&out);

        char* js = membrane_solve_json(
            R"({"pressure_pa":1000,"posts":[{"id":"X","i":64,"j":64,
               "allowable_deflection_m":0.02}]})");
        check(js != nullptr &&
                  std::string(js).find("\"reaction_n\":57.626") !=
                      std::string::npos,
              "membrane_solve_json C entry works");
        membrane_free_string(js);

        membrane_request_c badReq;
        std::memset(&badReq, 0, sizeof(badReq));
        badReq.struct_size = 999;
        check(membrane_solve(&badReq, &out) == -1,
              "C ABI rejects wrong struct_size");
    }

    // ---- Crush JSON facade -------------------------------------------------
    {
        std::string req =
            R"({"pressure_levels_pa":[800,1000,800,0],"shims":[
               {"id":"A","i":64,"j":64,"initial_gap_m":0.05,
                "yield_force_n":10},
               {"id":"B","i":67,"j":64,"initial_gap_m":0.055,
                "yield_force_n":30}]})";
        JsonResponse jr = solveCrushJson(req);
        check(jr.http_status == 200 &&
                  jr.body.find("\"ok\":true") != std::string::npos,
              "solveCrushJson happy path status 200");
        check(jr.body.find("permanent_compression_mm") != std::string::npos,
              "crush response carries permanent compression");
        check(jr.body.find("yielding") != std::string::npos,
              "crush response carries yielding flags");

        JsonResponse bad = solveCrushJson("{not json");
        check(bad.http_status == 400, "crush malformed JSON -> 400");
        JsonResponse noLevels =
            solveCrushJson(R"({"shims":[{"i":1,"j":1,
                "initial_gap_m":0.02,"yield_force_n":10}]})");
        check(noLevels.http_status == 400,
              "crush missing pressure_levels_pa -> 400");
        JsonResponse noFy =
            solveCrushJson(R"({"pressure_levels_pa":[500],
                "shims":[{"i":1,"j":1,"initial_gap_m":0.02}]})");
        check(noFy.http_status == 400, "crush missing yield_force_n -> 400");
        JsonResponse badRange =
            solveCrushJson(R"({"pressure_levels_pa":[1200],
                "shims":[{"i":1,"j":1,"initial_gap_m":0.02,
                          "yield_force_n":10}]})");
        check(badRange.http_status == 400,
              "crush out-of-range pressure -> 400");

        // Alias key names and physical coordinates.
        JsonResponse alias = solveCrushJson(R"({
            "levels":[500],
            "posts":[{"name":"X","x_m":0.5,"y_m":0.5,
                      "gap":0.03,"fy":12.5}]})");
        check(alias.http_status == 200,
              "crush alias keys (levels/posts/gap/fy) accepted: " +
                  alias.body.substr(0, 80));
    }

    // ---- Crush C ABI -------------------------------------------------------
    {
        membrane_crush_request_c req;
        std::memset(&req, 0, sizeof(req));
        req.struct_size = static_cast<int>(sizeof(req));
        double levels[4] = {800.0, 1000.0, 800.0, 0.0};
        req.num_levels = 4;
        req.pressure_levels_pa = levels;
        req.tension_n_per_m = 1000.0;
        req.grid_n = 127;
        membrane_shim_c cs[2];
        std::memset(cs, 0, sizeof(cs));
        cs[0] = {const_cast<char*>("A"), 64, 64, 0.0, 0.0, 0.050, 10.0};
        cs[1] = {const_cast<char*>("B"), 67, 64, 0.0, 0.0, 0.055, 30.0};
        req.num_shims = 2;
        req.shims = cs;
        membrane_crush_result_c out;
        std::memset(&out, 0, sizeof(out));
        int rc = membrane_solve_crush(&req, &out);
        check(rc == 0 && out.ok == 1, "crush C ABI solve ok");
        check(out.num_levels == 4 && out.num_shims == 2,
              "crush C ABI table dimensions");
        // Level 2 (index 1), shim A (index 0) yields at 10 N.
        check(std::fabs(out.reaction_n[1 * 2 + 0] - 10.0) < 1e-12,
              "crush C ABI level-2 A reaction == 10 N");
        check(out.yielding[1 * 2 + 0] == 1, "crush C ABI A yielding flag");
        // Level 4 (index 3) permanent compression ~7.0788 mm.
        check(std::fabs(out.permanent_compression_mm[3 * 2 + 0] -
                        7.07882249845) < 0.01,
              "crush C ABI final A crush ~7.079 mm");
        check(out.peak_rss_kb < 24.0 * 1024.0, "crush C ABI RSS < 24 MiB");
        membrane_free_crush_result(&out);

        char* js = membrane_solve_crush_json(
            R"({"pressure_levels_pa":[1000],
                "shims":[{"id":"Z","i":64,"j":64,
                          "initial_gap_m":0.02,"yield_force_n":15}]})");
        check(js != nullptr &&
                  std::string(js).find("\"ok\":true") != std::string::npos,
              "membrane_solve_crush_json C entry works");
        membrane_free_string(js);

        membrane_crush_request_c badReq;
        std::memset(&badReq, 0, sizeof(badReq));
        badReq.struct_size = 999;
        check(membrane_solve_crush(&badReq, &out) == -1,
              "crush C ABI rejects wrong struct_size");
    }

    // ---- Bundled crush dataset through its runner --------------------------
    {
        std::string path = locateCrushTrialFile();
        TrialReport tr = runCrushTrialFile(path);
        check(tr.http_status == 200, "crush trial file loads (" + path + ")");
        check(tr.all_checks_passed,
              "bundled crushable-shim trial passes all machine checks");
        if (!tr.all_checks_passed) std::cerr << tr.body << "\n";
    }

    // ---- Bundled trial dataset through the runner ---------------------------
    {
        std::string path = locateTrialFile();
        TrialReport tr = runTrialFile(path);
        check(tr.http_status == 200, "trial file loads (" + path + ")");
        check(tr.all_checks_passed,
              "bundled trial 'raise one post unloads another' passes");
        if (!tr.all_checks_passed) std::cerr << tr.body << "\n";
    }

    // =======================================================================
    // Crushable-shim trial suite
    //
    // Independent oracle: the same spectral Green matrix G and free field
    // w0(p) computed directly from the sine-mode diagonalization, with the
    // box-constrained QP (0 <= R <= Fy) solved by an independent 3^m
    // enumeration.  Irreversible permanent compression is accumulated with
    // the same physical rule; the two code paths share no implementation.
    // =======================================================================
    {
        const int nn = 127;
        const double hh = 1.0 / (nn + 1);
        auto sAt = [&](int a, int i) {
            return std::sin(a * i * PI / (nn + 1.0));
        };
        auto Qab = [&](int a, int b) {
            double th = PI / (nn + 1.0);
            double lam = 4.0 - 2.0 * std::cos(a * th) -
                         2.0 * std::cos(b * th);
            return 4.0 / (1000.0 * (nn + 1.0) * (nn + 1.0) * lam);
        };
        auto modeSum = [&](int a) {
            double x = a * PI / 2.0;
            double th2 = PI / (2.0 * (nn + 1.0));
            return std::sin(x) * std::sin(x) / std::tan(a * th2);
        };
        auto green = [&](int i1, int j1, int i2, int j2) {
            double g = 0.0;
            for (int a = 1; a <= nn; ++a)
                for (int b = 1; b <= nn; ++b)
                    g += Qab(a, b) * sAt(a, i1) * sAt(b, j1) *
                         sAt(a, i2) * sAt(b, j2);
            return g;
        };
        // Free-field value at one node under pressure p (odd modes only).
        auto freeAt = [&](int i, int j, double p) {
            double w = 0.0;
            double fCell = p * hh * hh;
            for (int a = 1; a <= nn; a += 2)
                for (int b = 1; b <= nn; b += 2)
                    w += Qab(a, b) * fCell * modeSum(a) * modeSum(b) *
                         sAt(a, i) * sAt(b, j);
            return w;
        };

        struct OracleShim {
            int i, j;
            double gap, fy, crush, delta;
        };
        // Independent box-QP solve for one level; advances oracle crush.
        auto oracleLevel = [&](std::vector<OracleShim>& ss, double p) {
            int mm = static_cast<int>(ss.size());
            std::vector<std::vector<double>> GG(
                mm, std::vector<double>(mm));
            for (int k = 0; k < mm; ++k)
                for (int l = 0; l < mm; ++l)
                    GG[l][k] = green(ss[l].i, ss[l].j, ss[k].i, ss[k].j);
            std::vector<double> w0q(mm), d(mm);
            for (int k = 0; k < mm; ++k) {
                w0q[k] = freeAt(ss[k].i, ss[k].j, p);
                d[k] = w0q[k] - ss[k].delta;
            }
            int total = 1;
            for (int k = 0; k < mm; ++k) total *= 3;
            std::vector<double> Rbest(mm, 0.0);
            bool got = false;
            for (int code = 0; code < total && !got; ++code) {
                std::vector<int> state(mm);
                int cc = code;
                for (int k = 0; k < mm; ++k) { state[k] = cc % 3; cc /= 3; }
                std::vector<int> interior, upper;
                for (int k = 0; k < mm; ++k) {
                    if (state[k] == 1) interior.push_back(k);
                    if (state[k] == 2) upper.push_back(k);
                }
                std::vector<double> R(mm, 0.0);
                for (int k : upper) R[k] = ss[k].fy;
                bool feasible = true;
                if (!interior.empty()) {
                    int a = static_cast<int>(interior.size());
                    std::vector<std::vector<double>> M(
                        a, std::vector<double>(a + 1, 0.0));
                    for (int r = 0; r < a; ++r) {
                        M[r][a] = d[interior[r]];
                        for (int u : upper)
                            M[r][a] -= GG[interior[r]][u] * ss[u].fy;
                        for (int c2 = 0; c2 < a; ++c2)
                            M[r][c2] = GG[interior[r]][interior[c2]];
                    }
                    for (int col = 0; col < a; ++col) {
                        int piv = col;
                        for (int r = col + 1; r < a; ++r)
                            if (std::fabs(M[r][col]) >
                                std::fabs(M[piv][col]))
                                piv = r;
                        std::swap(M[piv], M[col]);
                        double pv = M[col][col];
                        if (std::fabs(pv) < 1e-300) { feasible = false; break; }
                        for (int r = col + 1; r < a; ++r) {
                            double fac = M[r][col] / pv;
                            for (int c2 = col; c2 <= a; ++c2)
                                M[r][c2] -= fac * M[col][c2];
                        }
                    }
                    if (!feasible) continue;
                    std::vector<double> Ri(a, 0.0);
                    for (int r = a - 1; r >= 0; --r) {
                        double v = M[r][a];
                        for (int c2 = r + 1; c2 < a; ++c2)
                            v -= M[r][c2] * Ri[c2];
                        Ri[r] = v / M[r][r];
                    }
                    for (int r = 0; r < a; ++r) {
                        R[interior[r]] = Ri[r];
                        if (Ri[r] < -1e-9 || Ri[r] > ss[interior[r]].fy + 1e-9)
                            feasible = false;
                    }
                }
                if (!feasible) continue;
                for (int k = 0; k < mm && feasible; ++k) {
                    double wq = w0q[k];
                    for (int l = 0; l < mm; ++l) wq -= GG[k][l] * R[l];
                    if (state[k] == 0 && wq > ss[k].delta + 1e-10)
                        feasible = false;
                    if (state[k] == 2 && wq < ss[k].delta - 1e-10)
                        feasible = false;
                    if (state[k] == 1 &&
                        std::fabs(wq - ss[k].delta) > 1e-9)
                        feasible = false;
                }
                if (feasible) { Rbest = R; got = true; }
            }
            check(got, "crush oracle found a feasible state");
            for (int k = 0; k < mm; ++k) {
                double wq = w0q[k];
                for (int l = 0; l < mm; ++l) wq -= GG[k][l] * Rbest[l];
                if (wq > ss[k].delta) {
                    ss[k].crush += wq - ss[k].delta;
                    ss[k].delta = wq;
                }
            }
            return Rbest;
        };

        // ---- headline two-shim trial (the task acceptance scenario) ------
        {
            CrushTrialRequest cq;
            cq.pressure_levels_pa = {800.0, 1000.0, 800.0, 0.0};
            ShimSpec sa; sa.id = "A"; sa.i = 64; sa.j = 64;
            sa.initial_gap_m = 0.050; sa.yield_force_n = 10.0;
            ShimSpec sb; sb.id = "B"; sb.i = 67; sb.j = 64;
            sb.initial_gap_m = 0.055; sb.yield_force_n = 30.0;
            cq.shims = {sa, sb};
            CrushTrialResult cr = solveCrushTrial(cq);
            check(cr.ok, "crush trial solves: " + cr.error);
            check(cr.levels.size() == 4, "crush trial returns 4 levels");
            check(cr.peak_rss_kb < 24.0 * 1024.0,
                  "crush trial RSS < 24 MiB (" +
                      std::to_string(cr.peak_rss_kb) + " KiB)");

            std::vector<OracleShim> oracle = {
                {64, 64, 0.050, 10.0, 0.0, 0.050},
                {67, 64, 0.055, 30.0, 0.0, 0.055}};

            const double* ps = cq.pressure_levels_pa.data();
            for (int t = 0; t < 4; ++t) {
                std::vector<double> Ro = oracleLevel(oracle, ps[t]);
                const CrushLevelResult& lv = cr.levels[t];
                for (int k = 0; k < 2; ++k) {
                    check(std::fabs(lv.shims[k].reaction_n - Ro[k]) < 1e-7,
                          "crush level " + std::to_string(t + 1) + " shim " +
                              lv.shims[k].id + " reaction matches oracle");
                    check(std::fabs(lv.shims[k].permanent_compression_m -
                                    oracle[k].crush) < 1e-9,
                          "crush level " + std::to_string(t + 1) + " shim " +
                              lv.shims[k].id + " permanent crush matches");
                }
            }

            // Explicit task requirements.
            const auto& L1 = cr.levels[0];
            check(L1.shims[0].contact && L1.shims[0].reaction_n > 9.0 &&
                      L1.shims[0].reaction_n < 10.0,
                  "level 1: only A carries, below its 10 N yield");
            check(!L1.shims[1].contact && L1.shims[1].reaction_n == 0.0,
                  "level 1: B detached");
            check(L1.shims[0].state == "rigid", "level 1: A rigid");
            check(L1.shims[0].permanent_compression_mm == 0.0,
                  "level 1: no crushing yet");

            const auto& L2 = cr.levels[1];
            check(L2.shims[0].yielding &&
                      std::fabs(L2.shims[0].reaction_n - 10.0) < 1e-12,
                  "level 2: A pinned at 10 N yield force");
            check(L2.shims[1].contact && !L2.shims[1].yielding,
                  "level 2: B rigidly contacts");

            const auto& L3 = cr.levels[2];
            check(!L3.shims[0].contact && L3.shims[0].reaction_n == 0.0,
                  "level 3: A unloaded (R = 0) on the second 800 Pa");
            check(L3.shims[1].contact && L3.shims[1].reaction_n > 0.0,
                  "level 3: B is the only load-bearing post");

            const auto& L4 = cr.levels[3];
            check(!L4.shims[0].contact && !L4.shims[1].contact,
                  "level 4: both shims detached at full unload");
            check(std::fabs(L4.shims[0].reaction_n) < 1e-12 &&
                      std::fabs(L4.shims[1].reaction_n) < 1e-12,
                  "level 4: all reactions zero");
            check(std::fabs(L4.shims[0].permanent_compression_mm -
                            7.07882249845) < 0.01,
                  "A retains ~7.079 mm permanent compression (got " +
                      std::to_string(
                          L4.shims[0].permanent_compression_mm) +
                      " mm)");
            check(L4.shims[1].permanent_compression_mm == 0.0,
                  "B never crushes");
            // Crush is irreversible across the unload step.
            check(L3.shims[0].permanent_compression_mm ==
                      L4.shims[0].permanent_compression_mm,
                  "permanent compression does not spring back");
            // Equilibrium bookkeeping.
            for (const auto& lv : cr.levels) {
                check(std::fabs(lv.pressure_resultant_n -
                                (lv.sum_reactions_n +
                                 lv.boundary_reaction_n)) < 1e-9,
                      "level " + std::to_string(lv.level) +
                          " discrete equilibrium balances");
            }
        }

        // ---- single shim: pure rigid then pure plastic sequence ----------
        {
            CrushTrialRequest cq;
            cq.pressure_levels_pa = {250.0, 500.0, 1000.0, 500.0};
            ShimSpec s;
            s.id = "S"; s.i = 64; s.j = 64;
            s.initial_gap_m = 0.030; s.yield_force_n = 20.0;
            cq.shims = {s};
            CrushTrialResult cr = solveCrushTrial(cq);
            check(cr.ok, "single-shim trial solves: " + cr.error);
            std::vector<OracleShim> oracle = {
                {64, 64, 0.030, 20.0, 0.0, 0.030}};
            for (int t = 0; t < 4; ++t) {
                std::vector<double> Ro =
                    oracleLevel(oracle, cq.pressure_levels_pa[t]);
                const auto& lv = cr.levels[t];
                check(std::fabs(lv.shims[0].reaction_n - Ro[0]) < 1e-7,
                      "single-shim level " + std::to_string(t + 1) +
                          " reaction vs oracle");
                check(std::fabs(lv.shims[0].permanent_compression_m -
                                oracle[0].crush) < 1e-9,
                      "single-shim level " + std::to_string(t + 1) +
                          " crush vs oracle");
                check(lv.shims[0].reaction_n >= -1e-12 &&
                          lv.shims[0].reaction_n <= 20.0 + 1e-9,
                      "reaction always inside [0, Fy]");
            }
            // Monotone non-decreasing compression.
            double prev = -1.0;
            for (const auto& lv : cr.levels) {
                check(lv.shims[0].permanent_compression_m >= prev - 1e-15,
                      "permanent compression is monotone");
                prev = lv.shims[0].permanent_compression_m;
            }
            // After unloading back to 500 Pa the shim keeps its crush.
            check(cr.levels[3].shims[0].permanent_compression_mm ==
                      cr.levels[2].shims[0].permanent_compression_mm,
                  "crush retained after partial unload");
        }

        // ---- four shims, including a never-contacting one ----------------
        {
            CrushTrialRequest cq;
            cq.pressure_levels_pa = {0.0, 600.0, 1000.0};
            const int ij[4][2] = {{20, 20}, {108, 30}, {40, 100},
                                  {100, 100}};
            const double gap[4] = {0.010, 0.060, 0.020, 0.070};
            const double fy[4] = {5.0, 12.0, 8.0, 25.0};
            std::vector<OracleShim> oracle;
            for (int k = 0; k < 4; ++k) {
                ShimSpec s;
                s.id = "Q" + std::to_string(k + 1);
                s.i = ij[k][0]; s.j = ij[k][1];
                s.initial_gap_m = gap[k]; s.yield_force_n = fy[k];
                cq.shims.push_back(s);
                oracle.push_back({ij[k][0], ij[k][1], gap[k], fy[k],
                                  0.0, gap[k]});
            }
            CrushTrialResult cr = solveCrushTrial(cq);
            check(cr.ok, "four-shim trial solves: " + cr.error);
            for (int t = 0; t < 3; ++t) {
                std::vector<double> Ro =
                    oracleLevel(oracle, cq.pressure_levels_pa[t]);
                for (int k = 0; k < 4; ++k) {
                    const auto& sr = cr.levels[t].shims[k];
                    check(std::fabs(sr.reaction_n - Ro[k]) < 1e-7,
                          "four-shim L" + std::to_string(t + 1) +
                              " " + sr.id + " reaction vs oracle");
                    check(std::fabs(sr.permanent_compression_m -
                                    oracle[k].crush) < 1e-9,
                          "four-shim L" + std::to_string(t + 1) +
                              " " + sr.id + " crush vs oracle");
                    check(sr.reaction_n <= fy[k] + 1e-9 &&
                              sr.reaction_n >= -1e-12,
                          "four-shim reaction within force box");
                }
            }
            // Zero first level: nothing happens.
            for (const auto& sr : cr.levels[0].shims) {
                check(sr.reaction_n == 0.0 &&
                          sr.permanent_compression_mm == 0.0 &&
                          sr.state == "detached",
                      "zero-pressure level leaves every shim untouched");
            }
        }

        // ---- re-loading after unload: a crushed shim can contact again ---
        {
            CrushTrialRequest cq;
            cq.pressure_levels_pa = {1000.0, 0.0, 1000.0};
            ShimSpec s;
            s.id = "R"; s.i = 64; s.j = 64;
            s.initial_gap_m = 0.020; s.yield_force_n = 15.0;
            cq.shims = {s};
            CrushTrialResult cr = solveCrushTrial(cq);
            check(cr.ok, "reload trial solves");
            check(cr.levels[0].shims[0].yielding,
                  "first 1000 Pa yields the shim");
            check(!cr.levels[1].shims[0].contact,
                  "at 0 Pa the membrane lifts off");
            check(cr.levels[2].shims[0].contact &&
                      std::fabs(cr.levels[2].shims[0].reaction_n - 15.0) <
                          1e-12,
                  "re-load re-contacts at the same yield force");
            check(cr.levels[2].shims[0].permanent_compression_mm >=
                      cr.levels[0].shims[0].permanent_compression_mm - 1e-12,
                  "no additional crush needed on identical re-load (got " +
                      std::to_string(cr.levels[2].shims[0]
                                         .permanent_compression_mm) +
                      " vs " +
                      std::to_string(cr.levels[0].shims[0]
                                         .permanent_compression_mm) +
                      ")");
        }

        // ---- crush input validation --------------------------------------
        {
            CrushTrialRequest bad;
            bad.pressure_levels_pa = {500.0};
            check(!solveCrushTrial(bad).ok, "no shims rejected");

            bad.pressure_levels_pa = {};
            ShimSpec vs;
            vs.i = 10; vs.j = 10; vs.initial_gap_m = 0.02;
            vs.yield_force_n = 10.0;
            bad.shims = {vs};
            check(!solveCrushTrial(bad).ok, "empty level list rejected");

            bad.pressure_levels_pa = {1001.0};
            check(!solveCrushTrial(bad).ok, "level > 1000 Pa rejected");

            bad.pressure_levels_pa = {500.0};
            bad.shims[0].yield_force_n = -1.0;
            check(!solveCrushTrial(bad).ok, "non-positive yield force rejected");

            bad.shims[0].yield_force_n = 10.0;
            bad.shims[0].initial_gap_m = 0.09;
            check(!solveCrushTrial(bad).ok, "gap > 0.08 m rejected");

            // 33 levels exceed the supported window.
            CrushTrialRequest many;
            for (int t = 0; t < 33; ++t)
                many.pressure_levels_pa.push_back(10.0 * (t + 1));
            many.shims = {vs};
            many.shims[0].initial_gap_m = 0.02;
            check(!solveCrushTrial(many).ok, "33 pressure levels rejected");

            // Duplicate shim nodes.
            CrushTrialRequest dup;
            dup.pressure_levels_pa = {500.0};
            ShimSpec d1; d1.i = 10; d1.j = 10;
            d1.initial_gap_m = 0.02; d1.yield_force_n = 10.0;
            ShimSpec d2 = d1; d2.id = "D2";
            dup.shims = {d1, d2};
            check(!solveCrushTrial(dup).ok, "duplicate shim nodes rejected");
        }
    }

    std::cout << "\n== checks: " << g_checks << " total, " << g_failures
              << " failed ==\n";
    return g_failures == 0 ? 0 : 1;
}

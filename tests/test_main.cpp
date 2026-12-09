// test_main.cpp — verification suite for the membrane contact solver.
//
// The numerical oracle is an EXACT discrete sine-mode diagonalization of
// the same 127x127 five-point matrix (the discrete reference solution),
// with the active-set complementarity solved through the spectral
// influence matrix.  It is implemented independently of the CG path in
// src/contact_solver.cpp.  Internal assertions are far tighter than the
// task thresholds (1e-5 m, 0.01 N); a compliance table is printed.
#include "membrane/contact_solver.hpp"
#include "membrane/membrane_c.h"
#include "membrane/json_api.hpp"
#include "trial_runner.hpp"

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

    // ---- Bundled trial dataset through the runner ---------------------------
    {
        std::string path = locateTrialFile();
        TrialReport tr = runTrialFile(path);
        check(tr.http_status == 200, "trial file loads (" + path + ")");
        check(tr.all_checks_passed,
              "bundled trial 'raise one post unloads another' passes");
        if (!tr.all_checks_passed) std::cerr << tr.body << "\n";
    }

    std::cout << "\n== checks: " << g_checks << " total, " << g_failures
              << " failed ==\n";
    return g_failures == 0 ? 0 : 1;
}

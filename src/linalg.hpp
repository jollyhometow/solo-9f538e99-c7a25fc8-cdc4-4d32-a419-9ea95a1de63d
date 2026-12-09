// linalg.hpp — shared matrix-free linear algebra for the five-point
// membrane model: the discrete operator K = T * L5, a conjugate-gradient
// solver for K x = b, and small dense elimination for the active-set /
// box-constraint systems (at most 4 unknowns).
//
// Grid convention: n x n interior nodes, flat index = i*n + j with
// 0-based i (x direction) and j (y direction); the four edges carry
// Dirichlet zero values and are simply omitted.
#ifndef MEMBRANE_LINALG_HPP
#define MEMBRANE_LINALG_HPP

#include <algorithm>
#include <cmath>
#include <vector>

namespace membrane::linalg {

// Matrix-free five-point operator K = T * L5.
//   (L5 w)_ij = 4 w_ij - w_{i-1,j} - w_{i+1,j} - w_{i,j-1} - w_{i,j+1}
inline void applyK(const std::vector<double>& x, std::vector<double>& y,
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

// Conjugate gradient for the SPD system K x = b.  Optional warm start x0.
inline CgResult cgSolve(const std::vector<double>& b, int n, double tension,
                        double tol, int maxIter,
                        const std::vector<double>* x0 = nullptr) {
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
inline bool denseSolve(std::vector<std::vector<double>> A,
                       std::vector<double> b, std::vector<double>& x) {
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

}  // namespace membrane::linalg

#endif  // MEMBRANE_LINALG_HPP

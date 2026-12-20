/* Laplace-Native linear algebra: Laplacian eigenmaps, Procrustes and Gram-Schmidt, over Eigen and Spectra.
 *
 * In the library laplace_linalg, built when LAPLACE_EIGEN_DIR and LAPLACE_SPECTRA_DIR are set. Matrices are row-major
 * doubles. Every output is canonical: each vector's largest-magnitude component (the first, on a tie) is positive and
 * eigenvalues are in ascending order, so the same inputs give the same bits on every machine. Eigen is compiled at
 * locked 128-bit 2-double packet width (Packet2d: SSE2 on x86-64, NEON on ARM64, no FMA) with fixed blocking
 * (EIGEN_NO_CPUID) and deterministic single-thread order (EIGEN_DONT_PARALLELIZE).
 * Returns: 0, or -1 a null or non-finite argument, -2 a size out of range, -3 no convergence, -4 rank-deficient. */
#ifndef LAPLACE_LINALG_H
#define LAPLACE_LINALG_H

#include "laplace/laplace.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The Laplacian eigenmap of a dense affinity W (n x n): W's positive part, symmetrized ((W + W^T) / 2, diagonal
 * ignored), its normalized Laplacian I - D^-1/2 W D^-1/2, and its k smallest eigenpairs after the trivial one, found
 * one at a time by Spectra's symmetric Lanczos with the pairs before deflated (a repeated eigenvalue gives all of its
 * eigenspace). Y (n x k) holds f = D^-1/2 v, the solutions of (D - W) f = lambda D f with f^T D f = 1; lambda (k, or
 * NULL) their eigenvalues. 1 <= k <= n - 2. */
LP_API int lp_eigenmap(const double *W, size_t n, size_t k, double *Y, double *lambda);

/* An undirected affinity is supplied once, with a < b, positive weight,
 * and rows strictly sorted by (a,b). Missing pairs have weight zero.
 * Same normalized Laplacian, column layout and return contract as above.
 * Positive-degree graphs solve the full projected problem if it fits
 * the Lanczos workspace, otherwise reuse a sparse shifted LDLT factor.
 * Workspace includes Cholesky fill in addition to edges and basis.
 * Eigenvalues and residuals refer to the original unshifted graph. */
typedef struct { uint32_t a,b; double weight; } lp_affinity_edge;
LP_API int lp_eigenmap_edges(const lp_affinity_edge *edges, size_t count,
                             size_t n, size_t k, double *Y, double *lambda);

/* Orthogonal Procrustes about the origin: the rotation R (d x d, det +1) and scale s that minimize |s A R - B| for
 * A, B (n x d), from the SVD (JacobiSVD) of A^T B. Center A and B first for a rigid fit. scale may be NULL. */
LP_API int lp_procrustes(const double *A, const double *B, size_t n, size_t d, double *R, double *scale);

/* Orthonormalize m vectors of dimension d (rows of V, m <= d) in place, by Householder QR: rows 0..i of the result
 * span what rows 0..i of V spanned. */
LP_API int lp_gram_schmidt(double *V, size_t m, size_t d);

/* Deterministic 2-pass Modified Gram-Schmidt residual of v (d) orthogonal to an existing orthonormal row basis
 * Q (k x d, row-major). Writes r_out (d, optional) and Euclidean residual norm *norm_out (optional).
 * Returns 0 on success, -1 on null/non-finite input, -2 on invalid dimensions. */
LP_API int lp_qr_basis_residual(const double *Q, size_t k, size_t d, const double *v,
                                double *r_out, double *norm_out);

/* Append normalized orthogonal residual of v (d) to orthonormal row basis Q (capacity max_k x d, current count *k)
 * when ||r||_2 > tol and *k < max_k. Writes ||r||_2 to *novelty_out (optional).
 * Returns 1 if appended, 0 if linearly dependent (<= tol) or full, negative on error. */
LP_API int lp_qr_basis_append(double *Q, size_t *k, size_t max_k, size_t d, const double *v,
                              double tol, double *novelty_out);

#ifdef __cplusplus
}
#endif
#endif

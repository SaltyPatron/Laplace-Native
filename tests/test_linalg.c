/* linalg: Procrustes recovers a known rotation, Gram-Schmidt is orthonormal, the ring graph's eigenmap is a circle,
 * and every output on fixed inputs hashes (NaN canonical) to a golden value. Prints the hash so a new machine can be
 * compared before the golden value moves. */
#include "laplace/linalg.h"
#include "check.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GOLDEN 0xc13be230c7325b5aull                  /* Vectorized x86-64-v2 + CORE-MATH + EIGEN_NO_CPUID; x86-64-v2 and x86-64 builds agree */

static uint64_t mix(uint64_t *s){
    uint64_t z = (*s += 0x9e3779b97f4a7c15u);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9u; z = (z ^ (z >> 27)) * 0x94d049bb133111ebu; return z ^ (z >> 31);
}
static double uni(uint64_t *s){ return (double)(mix(s) >> 11) / 9007199254740992.0 - 0.5; }   /* [-0.5, 0.5) */
static void fnv(uint64_t *h, const double *x, size_t n){
    for (size_t i = 0; i < n; i++) {
        double v = x[i]; uint64_t u;
        if (v != v) u = 0x7ff8000000000000u; else memcpy(&u, &v, 8);
        for (int b = 0; b < 64; b += 8) { *h ^= (u >> b) & 0xff; *h *= 0x100000001b3u; }
    }
}
/* The largest-magnitude component (the first, on a tie) of x[0], x[stride], ... is positive. */
static int canonical(const double *x, size_t n, size_t stride){
    size_t best = 0; double m = -1;
    for (size_t i = 0; i < n; i++) if (fabs(x[i * stride]) > m) { m = fabs(x[i * stride]); best = i; }
    return x[best * stride] > 0;
}

static void procrustes(void){
    enum { n = 16, d = 4 };
    uint64_t s = 11;
    double A[n * d], B[n * d], R0[d * d], R[d * d], sc = 0, G[d * d];
    /* The known rotation: Givens rotations in the planes (0,1), (2,3), (1,2), (0,3). */
    for (int i = 0; i < d * d; i++) R0[i] = i % (d + 1) == 0;
    const int pl[4][2] = { {0, 1}, {2, 3}, {1, 2}, {0, 3} };
    const double th[4] = { 0.7, -1.3, 2.1, 0.4 };
    for (int g = 0; g < 4; g++) {
        int p = pl[g][0], q = pl[g][1]; double c = cos(th[g]), sn = sin(th[g]);
        memcpy(G, R0, sizeof G);
        for (int i = 0; i < d; i++) { R0[i * d + p] = c * G[i * d + p] - sn * G[i * d + q]; R0[i * d + q] = sn * G[i * d + p] + c * G[i * d + q]; }
    }
    for (int i = 0; i < n * d; i++) A[i] = uni(&s);
    for (int i = 0; i < n; i++)
        for (int j = 0; j < d; j++) { double t = 0; for (int l = 0; l < d; l++) t += A[i * d + l] * R0[l * d + j]; B[i * d + j] = 1.5 * t; }
    CHECK(lp_procrustes(A, B, n, d, R, &sc) == 0, "procrustes runs");
    double e = 0; for (int i = 0; i < d * d; i++) e = fmax(e, fabs(R[i] - R0[i]));
    CHECK(e < 1e-12, "procrustes recovers the rotation (max error %g)", e);
    CHECK(fabs(sc - 1.5) < 1e-12, "procrustes recovers the scale (%.17g)", sc);
    CHECK(lp_procrustes(A, B, 0, d, R, &sc) == -2, "procrustes rejects n = 0");
    A[3] = NAN; CHECK(lp_procrustes(A, B, n, d, R, &sc) == -1, "procrustes rejects NaN");
}

static void gram_schmidt(void){
    enum { m = 5, d = 8 };
    uint64_t s = 23;
    double V[m * d];
    for (int i = 0; i < m * d; i++) V[i] = uni(&s);
    CHECK(lp_gram_schmidt(V, m, d) == 0, "gram_schmidt runs");
    double e = 0;
    for (int i = 0; i < m; i++) {
        for (int j = i; j < m; j++) { double t = 0; for (int l = 0; l < d; l++) t += V[i * d + l] * V[j * d + l]; e = fmax(e, fabs(t - (i == j))); }
        CHECK(canonical(V + i * d, d, 1), "gram_schmidt vector %d canonical", i);
    }
    CHECK(e < 1e-14, "gram_schmidt orthonormal (max error %g)", e);
    double D[9] = { 1, 0, 0, 0, 1, 0, 1, 1, 0 };
    CHECK(lp_gram_schmidt(D, 3, 3) == -4, "gram_schmidt rank deficiency");
    CHECK(lp_gram_schmidt(D, 4, 3) == -2, "gram_schmidt more vectors than dimensions");
}

/* The ring C_n: its first nontrivial eigenspace is cos and sin of 2 pi i / n, doubly degenerate, so the embedding is
 * that circle up to a rotation and a reflection: every point at one radius, consecutive points 2 pi / n apart. */
static void ring(void){
    enum { n = 24 };
    static double W[n * n];
    double Y[n * 2], lam[2];
    for (int i = 0; i < n; i++) { W[i * n + (i + 1) % n] = 1; W[i * n + (i + n - 1) % n] = 1; }
    CHECK(lp_eigenmap(W, n, 2, Y, lam) == 0, "eigenmap runs on the ring");
    const double two_pi = 6.283185307179586, l1 = 1 - cos(two_pi / n);
    CHECK(fabs(lam[0] - l1) < 1e-10 && fabs(lam[1] - l1) < 1e-10, "ring eigenvalues %.17g %.17g, expected %.17g", lam[0], lam[1], l1);
    double r2 = Y[0] * Y[0] + Y[1] * Y[1], er = 0, ea = 0, c00 = 0, c11 = 0, c01 = 0;
    for (int i = 0; i < n; i++) {
        const double *p = Y + 2 * i, *q = Y + 2 * ((i + 1) % n);
        er = fmax(er, fabs((p[0] * p[0] + p[1] * p[1]) / r2 - 1));
        ea = fmax(ea, fabs((p[0] * q[0] + p[1] * q[1]) / r2 - cos(two_pi / n)));
        c00 += p[0] * p[0]; c11 += p[1] * p[1]; c01 += p[0] * p[1];
    }
    CHECK(er < 1e-8, "ring embedding on one circle (max error %g)", er);
    CHECK(ea < 1e-8, "ring embedding steps by 2 pi / n (max error %g)", ea);
    CHECK(fabs(c00 - 0.5) < 1e-10 && fabs(c11 - 0.5) < 1e-10 && fabs(c01) < 1e-10, "ring columns D-orthonormal (%g %g %g)", c00, c11, c01);
    CHECK(canonical(Y, n, 2) && canonical(Y + 1, n, 2), "ring columns canonical");
    CHECK(lp_eigenmap(W, n, n - 1, Y, lam) == -2, "eigenmap rejects k > n - 2");
}

/* Two disjoint 3-node paths: the second eigenvalue (Fiedler gap) is algebraically 0 and must never underflow < 0. */
static void disconnected(void){
    enum { n = 6 };
    double W[n * n] = { 0 }, Y[n * 2] = { 0 }, lam[2] = { -1.0, -1.0 };
    W[0 * n + 1] = W[1 * n + 0] = 0.813;
    W[1 * n + 2] = W[2 * n + 1] = 0.791;
    W[3 * n + 4] = W[4 * n + 3] = 0.3333333333333333;
    W[4 * n + 5] = W[5 * n + 4] = 0.3333333333333333;
    CHECK(lp_eigenmap(W, n, 2, Y, lam) == 0, "eigenmap runs on two disjoint components");
    CHECK(lam[0] >= 0.0 && lam[0] < 1e-10, "disconnected Fiedler gap clamped to >= 0 (%.17g)", lam[0]);
    CHECK(lam[1] > 0.1, "disconnected third eigenvalue positive (%.17g)", lam[1]);
}

/* Numerical invariant verification on dense random affinity, Procrustes, and Gram-Schmidt,
 * plus repeatability across consecutive runs under vectorized/parallel Eigen. */
static uint64_t verify_dense(void){
    enum { n = 40, k = 3, pn = 20, pd = 5, gm = 6, gd = 9 };
    uint64_t s = 101, h = 0xcbf29ce484222325u;
    static double W[n * n], Y[n * k];
    double lam[k], A[pn * pd], B[pn * pd], R[pd * pd], sc, V[gm * gd];
    for (int i = 0; i < n; i++) for (int j = 0; j < n; j++) W[i * n + j] = uni(&s) + 0.5;
    CHECK(lp_eigenmap(W, n, k, Y, lam) == 0, "eigenmap runs");
    for (int c = 0; c < k; c++) CHECK(canonical(Y + c, n, k), "eigenmap column %d canonical", c);
    CHECK(lam[0] > 0.0 && lam[0] <= lam[1] && lam[1] <= lam[2], "eigenvalues positive ascending");
    double deg[n];
    for (int i = 0; i < n; i++) {
        double dsum = 0.0;
        for (int j = 0; j < n; j++) if (i != j) dsum += 0.5 * (fmax(W[i * n + j], 0.0) + fmax(W[j * n + i], 0.0));
        deg[i] = dsum;
    }
    double max_eig_err = 0.0;
    for (int c = 0; c < k; c++) {
        for (int i = 0; i < n; i++) {
            double wy = 0.0;
            for (int j = 0; j < n; j++) if (i != j) wy += 0.5 * (fmax(W[i * n + j], 0.0) + fmax(W[j * n + i], 0.0)) * Y[j * k + c];
            double res = fabs((deg[i] * Y[i * k + c] - wy) - lam[c] * deg[i] * Y[i * k + c]);
            if (res > max_eig_err) max_eig_err = res;
        }
    }
    CHECK(max_eig_err < 1e-10, "eigenmap residual (max error %g)", max_eig_err);
    fnv(&h, Y, n * k); fnv(&h, lam, k);
    for (int i = 0; i < pn * pd; i++) { A[i] = uni(&s); B[i] = uni(&s); }
    CHECK(lp_procrustes(A, B, pn, pd, R, &sc) == 0, "procrustes runs");
    double max_rot_err = 0.0;
    for (int i = 0; i < pd; i++) for (int j = 0; j < pd; j++) {
        double dot = 0.0;
        for (int t = 0; t < pd; t++) dot += R[t * pd + i] * R[t * pd + j];
        double err = fabs(dot - (i == j ? 1.0 : 0.0));
        if (err > max_rot_err) max_rot_err = err;
    }
    CHECK(max_rot_err < 1e-12, "procrustes R orthogonal (max error %g)", max_rot_err);
    CHECK(isfinite(sc) && sc > 0.0, "procrustes scale positive (%g)", sc);
    fnv(&h, R, pd * pd); fnv(&h, &sc, 1);
    for (int i = 0; i < gm * gd; i++) V[i] = uni(&s);
    CHECK(lp_gram_schmidt(V, gm, gd) == 0, "gram_schmidt runs");
    double max_gs_err = 0.0;
    for (int i = 0; i < gm; i++) {
        CHECK(canonical(V + i * gd, gd, 1), "gram_schmidt dense vector %d canonical", i);
        for (int j = 0; j < gm; j++) {
            double dot = 0.0;
            for (int t = 0; t < gd; t++) dot += V[i * gd + t] * V[j * gd + t];
            double err = fabs(dot - (i == j ? 1.0 : 0.0));
            if (err > max_gs_err) max_gs_err = err;
        }
    }
    CHECK(max_gs_err < 1e-12, "gram_schmidt dense orthonormal (max error %g)", max_gs_err);
    fnv(&h, V, gm * gd);
    return h;
}

/* A weighted chain with cross-links and a tail beyond the historical
 * forward field width. Compare the complete normalized eigensystem in
 * the requested subspace, including the last vertex. */
static void sparse_parity(void){
    enum { n=151, k=4 };
    double W[n*n]={0}, dense[n*k], sparse[n*k], again[n*k], dl[k], sl[k], al[k];
    lp_affinity_edge edges[2*n];
    size_t m=0;
    for (int i=0;i<n;i++) for (int j=i+1;j<n;j++) {
        if (j!=i+1 && j!=i+17) continue;
        double g=(double)(1+(i*7+j*11)%29)/32;
        W[i*n+j]=W[j*n+i]=g;
        edges[m++]=(lp_affinity_edge){(uint32_t)i,(uint32_t)j,g};
    }
    CHECK(lp_eigenmap(W,n,k,dense,dl)==0,"dense reference for sparse graph");
    CHECK(lp_eigenmap_edges(edges,m,n,k,sparse,sl)==0,"sparse normalized Laplacian");
    CHECK(lp_eigenmap_edges(edges,m,n,k,again,al)==0,"repeat sparse normalized Laplacian");
    CHECK(!memcmp(sl,al,sizeof sl) && !memcmp(sparse,again,sizeof sparse),"repeatable sparse modes");
    double err=0, residual=0;
    for (int c=0;c<k;c++) {
        err=fmax(err,fabs(dl[c]-sl[c]));
        for (int i=0;i<n;i++) {
            double d=0,w=0;
            for (int j=0;j<n;j++) { d+=W[i*n+j]; w+=W[i*n+j]*sparse[j*k+c]; }
            residual=fmax(residual,fabs((1-sl[c])*d*sparse[i*k+c]-w));
            err=fmax(err,fabs(dense[i*k+c]-sparse[i*k+c]));
        }
    }
    CHECK(err<1e-9 && residual<1e-10,"sparse error %g, residual %g",err,residual);
    edges[1]=edges[0];
    CHECK(lp_eigenmap_edges(edges,m,n,k,sparse,sl)==-1,"reject duplicate undirected edge");
    edges[0].b=n;
    CHECK(lp_eigenmap_edges(edges,m,n,k,sparse,sl)==-1,"reject endpoint outside graph");
}

/* Three two-vertex components have two remaining null directions after
 * removing sqrt(D). A small positive bridge must reduce nullity by one.
 * Test the full weighted subspace, independent of its choice of basis. */
static void sparse_components(void){
    enum { n=6, k=4 };
    lp_affinity_edge edges[]={{0,1,1.0},{2,3,0.5},{4,5,0.25},{0,0,0}};
    double Y[n*k], lambda[k];
    for (int joined=0;joined<=1;joined++) {
        if (joined) {
            edges[3]=edges[2]; edges[2]=edges[1];
            edges[1]=(lp_affinity_edge){1,2,0x1p-32};
        }
        double degree[n]={0};
        for (int j=0;j<3+joined;j++) {
            degree[edges[j].a]+=edges[j].weight;
            degree[edges[j].b]+=edges[j].weight;
        }
        int rc=lp_eigenmap_edges(edges,3+joined,n,k,Y,lambda);
        CHECK(rc==0,"sparse component solve %d returned %d",joined,rc);
        if (rc) return;
        CHECK(lambda[0]<1e-20 && (joined ? lambda[1]>0 && lambda[1]<1e-8 : lambda[1]<1e-20),
              "null and weak modes %g %g",lambda[0],lambda[1]);
        CHECK(fabs(lambda[2]-(2-lambda[1]))<1e-10 && fabs(lambda[3]-2)<1e-10,
              "bipartite symmetry and repeated modes %g %g",lambda[2],lambda[3]);
        for (int a=0;a<k;a++) for (int b=0;b<=a;b++) {
            double dot=0;
            for (int i=0;i<n;i++) dot+=degree[i]*Y[i*k+a]*Y[i*k+b];
            CHECK(fabs(dot-(a==b))<1e-10,"degree orthogonality (%d,%d) %g",a,b,dot);
        }
    }
}

/* Repeat the component/bridge test outside the full Krylov workspace.
 * Each cycle has a repeated smallest positive eigenvalue. */
static void sparse_cycles(void){
    enum { half=33, n=2*half, k=4 };
    lp_affinity_edge edges[n+1];
    double Y[n*k], lambda[k];
    for (int joined=0;joined<=1;joined++) {
        size_t m=0;
        for (int i=0;i<n;i++) {
            if (i%half<half-1) edges[m++]=(lp_affinity_edge){i,i+1,0.5};
            if (i%half==0) edges[m++]=(lp_affinity_edge){i,i+half-1,0.5};
            if (joined && i==half-1) edges[m++]=(lp_affinity_edge){i,i+1,1e-8};
        }
        int rc=lp_eigenmap_edges(edges,m,n,k,Y,lambda);
        CHECK(rc==0,"sparse cycles %d returned %d",joined,rc);
        if (rc) return;
        CHECK(joined ? lambda[0]>0 && lambda[0]<1e-8 : lambda[0]==0,
              "cycle connectivity %d, eigenvalue %g",joined,lambda[0]);
        for (int j=1;j<k;j++)
            CHECK(fabs(lambda[j]-(1-cos(2*acos(-1.0)/half)))<1e-8,
                  "repeated cycle mode %d: %g",j,lambda[j]);
    }
}

int main(void){
    procrustes();
    gram_schmidt();
    ring();
    disconnected();
    sparse_parity();
    sparse_components();
    sparse_cycles();
    uint64_t h1 = verify_dense();
    uint64_t h2 = verify_dense();
    printf("linalg: hash %016llx (golden %016llx)\n", (unsigned long long)h1, (unsigned long long)GOLDEN);
    CHECK(h1 == h2, "linalg repeatable (%016llx vs %016llx)", (unsigned long long)h1, (unsigned long long)h2);
    CHECK(h1 == GOLDEN, "linalg golden cross-ISA/OS hash (%016llx vs expected %016llx)", (unsigned long long)h1, (unsigned long long)GOLDEN);

    /* Incremental orthonormal QR basis helpers */
    {
        double Q[3 * 4] = {0}, r[4] = {0}, nov = 0.0;
        size_t k = 0;
        const double v0[4] = { 1.0, 1.0, 0.0, 0.0 };
        const double v1[4] = { 2.0, 2.0, 0.0, 0.0 }; /* linearly dependent on v0 */
        const double v2[4] = { 1.0, 0.0, 1.0, 0.0 };
        CHECK(lp_qr_basis_append(Q, &k, 3, 4, v0, 1e-12, &nov) == 1 && k == 1 && fabs(nov - sqrt(2.0)) < 1e-14, "qr append v0");
        CHECK(lp_qr_basis_append(Q, &k, 3, 4, v1, 1e-12, &nov) == 0 && k == 1 && nov < 1e-14, "qr rejects dependent v1");
        CHECK(lp_qr_basis_append(Q, &k, 3, 4, v2, 1e-12, &nov) == 1 && k == 2 && nov > 0.5, "qr appends independent v2");
        double dot = 0.0;
        for (int j = 0; j < 4; j++) dot += Q[0 * 4 + j] * Q[1 * 4 + j];
        CHECK(fabs(dot) < 1e-14, "qr basis rows orthonormal (%g)", dot);
        CHECK(lp_qr_basis_residual(Q, k, 4, v2, r, &nov) == 0 && nov < 1e-14, "qr residual of span member is 0");
    }
    DONE("linalg");
}

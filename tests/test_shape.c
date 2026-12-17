/* Shape measures: what each does with a stray vertex and with a repeat, as measured (Research: Numerics). */
#include "laplace/laplace.h"
#include "check.h"
#include <math.h>
#include <string.h>

int main(void){
    lp_isa_or_skip();
    enum { N = 60 }; double a[4 * N], b[4 * (N + 1)]; uint64_t s = 0x9E3779B97F4A7C15ull;
    for (int i = 0; i < 4 * N; i++) { s ^= s << 13; s ^= s >> 7; s ^= s << 17; a[i] = (double)(s >> 11) / 9007199254740992.0; }
    size_t steps;
    CHECK(lp_frechet4(a, N, a, N) == 0 && lp_frechet4_outliers(a, N, a, N, 1) == 0, "identical: Frechet 0");
    CHECK(lp_dtw4(a, N, a, N, &steps) == 0 && steps == N, "identical: DTW 0 over %zu steps", steps);
    CHECK(lp_edr4(a, N, a, N, 0.1) == 0, "identical: EDR 0");

    memcpy(b, a, sizeof a); for (int d = 0; d < 4; d++) b[4 * 30 + d] = 5.0 + d;                 /* one stray vertex */
    double f = lp_frechet4(a, N, b, N), f1 = lp_frechet4_outliers(a, N, b, N, 1);
    CHECK(f > 4.0, "a stray vertex sets the Frechet distance (%g)", f);
    CHECK(f1 == 0.0, "skipping one vertex removes it (%g)", f1);
    CHECK(lp_edr4(a, N, b, N, 0.1) == 1, "a stray vertex is one edit (%zu)", lp_edr4(a, N, b, N, 0.1));
    double dt = lp_dtw4(a, N, b, N, NULL);
    CHECK(dt > 4.0 && dt < 2 * f, "a stray vertex adds its distance to DTW once (%g)", dt);

    memcpy(b, a, 4 * 31 * sizeof(double)); memcpy(b + 4 * 31, a + 4 * 30, 4 * 30 * sizeof(double));   /* vertex 30 twice */
    CHECK(lp_frechet4(a, N, b, N + 1) == 0, "a repeat is nothing to Frechet");
    CHECK(lp_dtw4(a, N, b, N + 1, &steps) == 0 && steps == N + 1, "a repeat is nothing to DTW");
    CHECK(lp_edr4(a, N, b, N + 1, 0.1) == 1, "a repeat is one edit");
    CHECK(lp_frechet4_outliers(a, N, b, N, 0) == lp_frechet4(a, N, b, N), "no outliers allowed is Frechet");
    CHECK(lp_hausdorff4(a, N, b, N + 1) == 0, "a repeat is nothing to Hausdorff");

    for (int i = 0; i < N; i++) memcpy(b + 4 * i, a + 4 * (N - 1 - i), 4 * sizeof(double));       /* reversed */
    CHECK(lp_hausdorff4(a, N, b, N) == 0, "a reversal is nothing to Hausdorff");
    CHECK(lp_frechet4(a, N, b, N) > 0, "but it is to Frechet");
    memcpy(b, a, sizeof a); for (int d = 0; d < 4; d++) b[4 * 30 + d] = 5.0 + d;
    double h = lp_hausdorff4(a, N, b, N), hb = lp_hausdorff4(b, N, a, N);
    CHECK(h > 4.0 && h <= lp_frechet4(a, N, b, N), "a stray vertex sets Hausdorff, which is at most Frechet (%g)", h);
    CHECK(h == hb, "Hausdorff is symmetric, bit for bit");
    { double brute = 0;                                                                    /* against the definition */
      for (int w = 0; w < 2; w++) {
          const double *p = w ? b : a, *q = w ? a : b;
          for (int i = 0; i < N; i++) { double m = INFINITY;
              for (int j = 0; j < N; j++) { double dx = p[4*i] - q[4*j], dy = p[4*i+1] - q[4*j+1], dz = p[4*i+2] - q[4*j+2], dm = p[4*i+3] - q[4*j+3];
                  double d2 = ((dx * dx + dy * dy) + dz * dz) + dm * dm; if (d2 < m) m = d2; }
              if (m > brute) brute = m; } }
      CHECK(h == sqrt(brute), "Hausdorff equals its definition, bit for bit"); }

    /* Sub-trajectory Fréchet: exact window recovery at distance 0 and bit-for-bit parity against brute-force windows */
    { size_t ms = 999, me = 999;
      double ds0 = lp_frechet4_sub(a + 4 * 12, 9, a, N, &ms, &me);
      CHECK(ds0 == 0.0 && ms == 12 && me == 20, "sub-Frechet exact window [12..20] got [%zu..%zu] d=%g", ms, me, ds0);
      double q[4 * 7]; memcpy(q, a + 4 * 18, sizeof q);
      q[4 * 3 + 0] += 0.03125; q[4 * 3 + 2] -= 0.015625; /* fuzzy interior perturbation */
      double ds = lp_frechet4_sub(q, 7, a, N, &ms, &me);
      double brute_sub = INFINITY; size_t exp_s = 0, exp_e = 0;
      for (size_t e = 0; e < (size_t)N; e++) {
          for (size_t s0 = 0; s0 <= e; s0++) {
              double df = lp_frechet4(q, 7, a + 4 * s0, e - s0 + 1);
              if (df < brute_sub || (df == brute_sub && e == exp_e && s0 > exp_s)) {
                  brute_sub = df; exp_s = s0; exp_e = e;
              }
          }
      }
      CHECK(ds == brute_sub && ms == exp_s && me == exp_e,
            "sub-Frechet equals brute-force window bit for bit (got %g [%zu..%zu], want %g [%zu..%zu])",
            ds, ms, me, brute_sub, exp_s, exp_e);
      size_t dms = 0, dme = 0;
      CHECK(lp_curve_distance4(LP_CURVE_FRECHET, 0, a, N, b, N, NULL, NULL) == lp_frechet4(a, N, b, N), "curve_distance4 frechet");
      CHECK(lp_curve_distance4(LP_CURVE_FRECHET_SUB, 0, q, 7, a, N, &dms, &dme) == ds && dms == ms && dme == me, "curve_distance4 sub");
      CHECK(lp_curve_distance4(LP_CURVE_FRECHET_OUTLIERS, 1.0, a, N, b, N, NULL, NULL) == lp_frechet4_outliers(a, N, b, N, 1), "curve_distance4 outliers");
      CHECK(lp_curve_distance4(LP_CURVE_DTW, 0, a, N, b, N, NULL, &dme) == lp_dtw4(a, N, b, N, &steps) && dme == steps, "curve_distance4 dtw");
      CHECK(lp_curve_distance4(LP_CURVE_EDR, 0.1, a, N, b, N, NULL, NULL) == (double)lp_edr4(a, N, b, N, 0.1), "curve_distance4 edr");
      CHECK(lp_curve_distance4(LP_CURVE_HAUSDORFF, 0, a, N, b, N, NULL, NULL) == lp_hausdorff4(a, N, b, N), "curve_distance4 hausdorff");
      CHECK(isnan(lp_curve_distance4((lp_curve_mode)99, 0, a, N, b, N, NULL, NULL)), "curve_distance4 invalid mode"); }
    DONE("shape");
}

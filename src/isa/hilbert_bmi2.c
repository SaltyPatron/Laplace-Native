/* BMI2 Hilbert interleave and 8-way AVX2 Skilling transpose: exact integer bit-identical to scalar. */
#include "../core/internal.h"
#include <immintrin.h>

uint64_t lp_hilbert4_interleave_bmi2(const uint64_t X[4]){
    const uint64_t lane = 0x1111111111111111ull;
    return _pdep_u64(X[0], lane << 3) | _pdep_u64(X[1], lane << 2) | _pdep_u64(X[2], lane << 1) | _pdep_u64(X[3], lane);
}

void lp_hilbert4_batch_avx2(const lp_coord *coords, size_t n, uint64_t *out){
    const int64_t one = INT64_C(1) << 53;
    const uint64_t lane = 0x1111111111111111ull;
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        uint32_t g0[8], g1[8], g2[8], g3[8];
        for (size_t k = 0; k < 8; k++) {
            const int64_t *m = coords[i + k].m;
            g0[k] = m[0] <= -one ? 0u : m[0] >= one ? 65535u : (uint32_t)((uint64_t)(m[0] + one) >> 38);
            g1[k] = m[1] <= -one ? 0u : m[1] >= one ? 65535u : (uint32_t)((uint64_t)(m[1] + one) >> 38);
            g2[k] = m[2] <= -one ? 0u : m[2] >= one ? 65535u : (uint32_t)((uint64_t)(m[2] + one) >> 38);
            g3[k] = m[3] <= -one ? 0u : m[3] >= one ? 65535u : (uint32_t)((uint64_t)(m[3] + one) >> 38);
        }
        __m256i x0 = _mm256_loadu_si256((const __m256i *)g0);
        __m256i x1 = _mm256_loadu_si256((const __m256i *)g1);
        __m256i x2 = _mm256_loadu_si256((const __m256i *)g2);
        __m256i x3 = _mm256_loadu_si256((const __m256i *)g3);
        for (uint32_t Q = 1u << 15; Q > 1u; Q >>= 1) {
            __m256i vQ = _mm256_set1_epi32((int)Q);
            __m256i vP = _mm256_set1_epi32((int)(Q - 1u));
            __m256i bit, t;
            /* i = 0 */
            bit = _mm256_cmpeq_epi32(_mm256_and_si256(x0, vQ), vQ);
            x0 = _mm256_xor_si256(x0, _mm256_and_si256(vP, bit));
            /* i = 1 */
            bit = _mm256_cmpeq_epi32(_mm256_and_si256(x1, vQ), vQ);
            t = _mm256_andnot_si256(bit, _mm256_and_si256(_mm256_xor_si256(x0, x1), vP));
            x0 = _mm256_xor_si256(x0, _mm256_or_si256(_mm256_and_si256(vP, bit), t));
            x1 = _mm256_xor_si256(x1, t);
            /* i = 2 */
            bit = _mm256_cmpeq_epi32(_mm256_and_si256(x2, vQ), vQ);
            t = _mm256_andnot_si256(bit, _mm256_and_si256(_mm256_xor_si256(x0, x2), vP));
            x0 = _mm256_xor_si256(x0, _mm256_or_si256(_mm256_and_si256(vP, bit), t));
            x2 = _mm256_xor_si256(x2, t);
            /* i = 3 */
            bit = _mm256_cmpeq_epi32(_mm256_and_si256(x3, vQ), vQ);
            t = _mm256_andnot_si256(bit, _mm256_and_si256(_mm256_xor_si256(x0, x3), vP));
            x0 = _mm256_xor_si256(x0, _mm256_or_si256(_mm256_and_si256(vP, bit), t));
            x3 = _mm256_xor_si256(x3, t);
        }
        x1 = _mm256_xor_si256(x1, x0);
        x2 = _mm256_xor_si256(x2, x1);
        x3 = _mm256_xor_si256(x3, x2);
        __m256i vt = _mm256_setzero_si256();
        for (uint32_t Q = 1u << 15; Q > 1u; Q >>= 1) {
            __m256i vQ = _mm256_set1_epi32((int)Q);
            __m256i vP = _mm256_set1_epi32((int)(Q - 1u));
            __m256i bit = _mm256_cmpeq_epi32(_mm256_and_si256(x3, vQ), vQ);
            vt = _mm256_xor_si256(vt, _mm256_and_si256(vP, bit));
        }
        x0 = _mm256_xor_si256(x0, vt);
        x1 = _mm256_xor_si256(x1, vt);
        x2 = _mm256_xor_si256(x2, vt);
        x3 = _mm256_xor_si256(x3, vt);
        _mm256_storeu_si256((__m256i *)g0, x0);
        _mm256_storeu_si256((__m256i *)g1, x1);
        _mm256_storeu_si256((__m256i *)g2, x2);
        _mm256_storeu_si256((__m256i *)g3, x3);
        for (size_t k = 0; k < 8; k++) {
            out[i + k] = _pdep_u64(g0[k], lane << 3) | _pdep_u64(g1[k], lane << 2)
                       | _pdep_u64(g2[k], lane << 1) | _pdep_u64(g3[k], lane);
        }
    }
    for (; i < n; i++) out[i] = lp_hilbert4(coords + i);
}

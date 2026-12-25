/* 8-way AVX2 BLAKE3-128 for single-codepoint UTF-8 inputs (1..4 bytes, m[1..15] == 0). */
#include "../core/internal.h"
#include <immintrin.h>

static inline __m256i rotr12(__m256i x){
    return _mm256_or_si256(_mm256_srli_epi32(x, 12), _mm256_slli_epi32(x, 20));
}
static inline __m256i rotr7(__m256i x){
    return _mm256_or_si256(_mm256_srli_epi32(x, 7), _mm256_slli_epi32(x, 25));
}

#define G_M0(a, b, c, d, has_x, has_y) do { \
    (a) = _mm256_add_epi32((a), (b)); \
    if (has_x) (a) = _mm256_add_epi32((a), m0); \
    (d) = _mm256_shuffle_epi8(_mm256_xor_si256((d), (a)), r16); \
    (c) = _mm256_add_epi32((c), (d)); \
    (b) = rotr12(_mm256_xor_si256((b), (c))); \
    (a) = _mm256_add_epi32((a), (b)); \
    if (has_y) (a) = _mm256_add_epi32((a), m0); \
    (d) = _mm256_shuffle_epi8(_mm256_xor_si256((d), (a)), r8); \
    (c) = _mm256_add_epi32((c), (d)); \
    (b) = rotr7(_mm256_xor_si256((b), (c))); \
} while (0)

#define B3_ROUND(s0,s1,s2,s3,s4,s5,s6,s7,s8,s9,s10,s11,s12,s13,s14,s15) do { \
    G_M0(v0,  v4,  v8,  v12, (s0)==0,  (s1)==0); \
    G_M0(v1,  v5,  v9,  v13, (s2)==0,  (s3)==0); \
    G_M0(v2,  v6,  v10, v14, (s4)==0,  (s5)==0); \
    G_M0(v3,  v7,  v11, v15, (s6)==0,  (s7)==0); \
    G_M0(v0,  v5,  v10, v15, (s8)==0,  (s9)==0); \
    G_M0(v1,  v6,  v11, v12, (s10)==0, (s11)==0); \
    G_M0(v2,  v7,  v8,  v13, (s12)==0, (s13)==0); \
    G_M0(v3,  v4,  v9,  v14, (s14)==0, (s15)==0); \
} while (0)

void lp_hash_codepoints_avx2(const uint32_t *cps, size_t n, lp_id *out){
    const __m256i iv0 = _mm256_set1_epi32((int)0x6A09E667u);
    const __m256i iv1 = _mm256_set1_epi32((int)0xBB67AE85u);
    const __m256i iv2 = _mm256_set1_epi32((int)0x3C6EF372u);
    const __m256i iv3 = _mm256_set1_epi32((int)0xA54FF53Au);
    const __m256i iv4 = _mm256_set1_epi32((int)0x510E527Fu);
    const __m256i iv5 = _mm256_set1_epi32((int)0x9B05688Cu);
    const __m256i iv6 = _mm256_set1_epi32((int)0x1F83D9ABu);
    const __m256i iv7 = _mm256_set1_epi32((int)0x5BE0CD19u);
    const __m256i zero = _mm256_setzero_si256();
    const __m256i flags = _mm256_set1_epi32(11); /* CHUNK_START | CHUNK_END | ROOT */
    const __m256i r16 = _mm256_setr_epi8(
        2,3,0,1, 6,7,4,5, 10,11,8,9, 14,15,12,13,
        2,3,0,1, 6,7,4,5, 10,11,8,9, 14,15,12,13);
    const __m256i r8 = _mm256_setr_epi8(
        1,2,3,0, 5,6,7,4, 9,10,11,8, 13,14,15,12,
        1,2,3,0, 5,6,7,4, 9,10,11,8, 13,14,15,12);

    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        uint32_t w0[8], bl[8];
        for (int k = 0; k < 8; k++) {
            uint8_t u[4] = { 0, 0, 0, 0 };
            size_t len = lp_utf8_put(cps[i + (size_t)k], u);
            w0[k] = (uint32_t)u[0] | ((uint32_t)u[1] << 8) | ((uint32_t)u[2] << 16) | ((uint32_t)u[3] << 24);
            bl[k] = (uint32_t)len;
        }
        const __m256i m0 = _mm256_loadu_si256((const __m256i *)w0);
        __m256i v0 = iv0, v1 = iv1, v2 = iv2, v3 = iv3;
        __m256i v4 = iv4, v5 = iv5, v6 = iv6, v7 = iv7;
        __m256i v8 = iv0, v9 = iv1, v10 = iv2, v11 = iv3;
        __m256i v12 = zero, v13 = zero;
        __m256i v14 = _mm256_loadu_si256((const __m256i *)bl);
        __m256i v15 = flags;

        B3_ROUND( 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,15);
        B3_ROUND( 2, 6, 3,10, 7, 0, 4,13, 1,11,12, 5, 9,14,15, 8);
        B3_ROUND( 3, 4,10,12,13, 2, 7,14, 6, 5, 9, 0,11,15, 8, 1);
        B3_ROUND(10, 7,12, 9,14, 3,13,15, 4, 0,11, 2, 5, 8, 1, 6);
        B3_ROUND(12,13, 9,11,15,10,14, 8, 7, 2, 5, 3, 0, 1, 6, 4);
        B3_ROUND( 9,14,11, 5, 8,12,15, 1,13, 3, 0,10, 2, 6, 4, 7);
        B3_ROUND(11,15, 5, 0, 1, 9, 8, 6,14,10, 2,12, 3, 4, 7,13);

        __m256i h0 = _mm256_xor_si256(v0, v8);
        __m256i h1 = _mm256_xor_si256(v1, v9);
        __m256i h2 = _mm256_xor_si256(v2, v10);
        __m256i h3 = _mm256_xor_si256(v3, v11);

        __m256i t0 = _mm256_unpacklo_epi32(h0, h1);
        __m256i t1 = _mm256_unpackhi_epi32(h0, h1);
        __m256i t2 = _mm256_unpacklo_epi32(h2, h3);
        __m256i t3 = _mm256_unpackhi_epi32(h2, h3);

        __m256i o0 = _mm256_unpacklo_epi64(t0, t2);
        __m256i o1 = _mm256_unpackhi_epi64(t0, t2);
        __m256i o2 = _mm256_unpacklo_epi64(t1, t3);
        __m256i o3 = _mm256_unpackhi_epi64(t1, t3);

        _mm_storeu_si128((__m128i *)(out + i + 0), _mm256_castsi256_si128(o0));
        _mm_storeu_si128((__m128i *)(out + i + 1), _mm256_castsi256_si128(o1));
        _mm_storeu_si128((__m128i *)(out + i + 2), _mm256_castsi256_si128(o2));
        _mm_storeu_si128((__m128i *)(out + i + 3), _mm256_castsi256_si128(o3));
        _mm_storeu_si128((__m128i *)(out + i + 4), _mm256_extracti128_si256(o0, 1));
        _mm_storeu_si128((__m128i *)(out + i + 5), _mm256_extracti128_si256(o1, 1));
        _mm_storeu_si128((__m128i *)(out + i + 6), _mm256_extracti128_si256(o2, 1));
        _mm_storeu_si128((__m128i *)(out + i + 7), _mm256_extracti128_si256(o3, 1));
    }
    for (; i < n; i++) lp_id_codepoint(cps[i], out + i);
}

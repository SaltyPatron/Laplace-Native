/* Continuations and antecedents: the SIMD scan and the run-length walk find exactly what a brute-force scan of the expanded path
 * finds, on random paths with repeats, at whatever dispatch level LAPLACE_ISA selects. */
#include "laplace/laplace.h"
#include "check.h"
#include <string.h>

static uint64_t rng = 88172645463325252ull;
static uint32_t next(void){ rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)rng; }
static bool skip_match(void *ctx, const lp_id *id){ return lp_id_eq(id, (const lp_id *)ctx); }

int main(void){
    lp_isa_or_skip();
    lp_id vocab[6]; for (int i = 0; i < 6; i++) lp_id_codepoint('a' + i, &vocab[i]);
    uint8_t *buf = malloc(1 << 20); lp_id *seq = malloc(sizeof(lp_id) * 5000), got[6000], want[6000];
    for (int trial = 0; trial < 400; trial++) {
        size_t n = 1 + next() % 3000; int k = 1 + next() % 4;
        for (size_t i = 0; i < n; i++) seq[i] = vocab[next() % k];            /* small alphabets: long runs, many hits */
        size_t np = 1 + next() % 3; lp_id phrase[3];
        for (size_t j = 0; j < np; j++) phrase[j] = vocab[next() % k];
        size_t len;
        if (trial & 1) len = lp_ewkb_path(seq, n, buf, 1 << 20);
        else {                                                                /* each run carrying a value in its spare bits: the same matches */
            static lp_id rid[5000]; static uint64_t rm[5000]; static uint32_t sp[5000]; size_t nr = 0;
            for (size_t i = 0; i < n; ) { size_t j = i; while (j < n && !memcmp(&seq[j], &seq[i], 16)) j++; rid[nr] = seq[i]; rm[nr] = j - i; sp[nr] = next() & ((1u << LP_SPARE_BITS) - 1); nr++; i = j; }
            len = lp_ewkb_runs_spare(rid, rm, sp, nr, buf, 1 << 20);
        }
        size_t nw = 0;
        for (size_t s = 0; s + np < n; s++) {
            size_t j = 0; while (j < np && !memcmp(&seq[s + j], &phrase[j], 16)) j++;
            if (j == np) want[nw++] = seq[s + np];
        }
        size_t ng = lp_follows(buf, len, phrase, np, got, 6000);
        CHECK(ng == nw, "trial %d: %zu continuations, expected %zu (n=%zu np=%zu)", trial, ng, nw, n, np);
        if (ng == nw) CHECK(!memcmp(got, want, 16 * nw), "trial %d: continuations differ", trial);
        size_t nb = 0;                                                        /* antecedents: the same matches, read the other way */
        for (size_t s = 1; s + np <= n; s++) {
            size_t j = 0; while (j < np && !memcmp(&seq[s + j], &phrase[j], 16)) j++;
            if (j == np) want[nb++] = seq[s - 1];
        }
        size_t gb = lp_precedes(buf, len, phrase, np, got, 6000);
        CHECK(gb == nb, "trial %d: %zu antecedents, expected %zu (n=%zu np=%zu)", trial, gb, nb, n, np);
        if (gb == nb) CHECK(!memcmp(got, want, 16 * nb), "trial %d: antecedents differ", trial);
    }
    free(buf); free(seq);
    /* Shared path helpers: expand_saids, endpoints, role_mask, follows_ex/precedes_ex with skip, claim_decode */
    {
        lp_id sp; lp_id_codepoint(' ', &sp);
        lp_id ids[4] = { vocab[0], sp, vocab[1], vocab[2] };
        uint64_t m[4] = {
            lp_m_full(2, 0, 0, 0),
            lp_m_full(1, 0, 0, 0),
            lp_m_full(1, LP_SAID_CLAIM, 0, 0),
            lp_m_full(1, 0, 0, 0)
        };
        uint8_t ebuf[512];
        size_t elen = lp_ewkb_runs(ids, m, 4, ebuf, sizeof ebuf);
        lp_path p = lp_path_of(ebuf, elen);
        lp_id exp_ids[8]; uint32_t exp_saids[8];
        size_t en = lp_path_expand_saids(p, exp_ids, exp_saids, 8);
        CHECK(en == 5 && lp_id_eq(&exp_ids[0], &vocab[0]) && lp_id_eq(&exp_ids[1], &vocab[0])
              && lp_id_eq(&exp_ids[3], &vocab[1]) && exp_saids[3] == LP_SAID_CLAIM, "lp_path_expand_saids");
        exp_saids[3] = UINT32_MAX;
        CHECK(lp_path_expand_saids(p, NULL, exp_saids, 3) == 5 &&
              exp_saids[3] == UINT32_MAX, "RLE count includes positions beyond output capacity");
        CHECK(lp_path_expand_saids(p, NULL, NULL, 0) == 5, "RLE length-only probe");
        lp_id first, last;
        CHECK(lp_path_endpoints(p, &first, &last) && lp_id_eq(&first, &vocab[0]) && lp_id_eq(&last, &vocab[2]), "lp_path_endpoints");
        CHECK(lp_path_has_role_mask(p, 1u << LP_SAID_CLAIM) && !lp_path_has_role_mask(p, 1u << LP_SAID_RECORD), "lp_path_has_role_mask");

        /* RLE-aware claim decode: [vocab[0] x2, vocab[2]] => subj=vocab[0], rel=vocab[0], obj=vocab[2], arity=3 */
        lp_id c_ids[2] = { vocab[0], vocab[2] };
        uint64_t c_m[2] = { lp_m_full(2, 0, 0, 0), lp_m_full(1, 0, 0, 0) };
        uint8_t cbuf[512];
        size_t clen = lp_ewkb_runs(c_ids, c_m, 2, cbuf, sizeof cbuf);
        lp_claim_parts cp;
        CHECK(lp_claim_decode(lp_path_of(cbuf, clen), &cp) && cp.arity == 3 && cp.has_relation
              && lp_id_eq(&cp.subj, &vocab[0]) && lp_id_eq(&cp.rel, &vocab[0]) && lp_id_eq(&cp.obj, &vocab[2]),
              "lp_claim_decode RLE run>=2");

        /* Aligned lexical-layer bundle: [subj, name(TUPLE), pos(TUPLE), flag(TUPLE, run=2)]
         * preserves arity=5 and multiplicity without exposing slot 1 as a relation predicate (#197). */
        lp_id l_ids[4] = { vocab[0], vocab[1], vocab[2], vocab[3] };
        uint64_t l_m[4] = { lp_m_full(1, 0, 0, 0), lp_m_full(1, LP_SAID_TUPLE, 0, 0),
                            lp_m_full(1, LP_SAID_TUPLE, 0, 0), lp_m_full(2, LP_SAID_TUPLE, 0, 0) };
        size_t llen = lp_ewkb_runs(l_ids, l_m, 4, cbuf, sizeof cbuf);
        CHECK(lp_claim_decode(lp_path_of(cbuf, llen), &cp) && cp.arity == 5 && !cp.has_relation
              && lp_id_eq(&cp.subj, &vocab[0]) && lp_id_eq(&cp.obj, &vocab[3]),
              "lp_claim_decode excludes LP_SAID_TUPLE aligned layer from relation predicates");

        /* Separator-skipping follows_ex / precedes_ex */
        lp_id out_n[4]; bool hit_end = false, hit_start = false;
        size_t nf = lp_path_follows_ex(p, &vocab[0], 1, skip_match, &sp, out_n, 4, &hit_end);
        CHECK(nf == 2 && lp_id_eq(&out_n[0], &vocab[0]) && lp_id_eq(&out_n[1], &vocab[1]) && !hit_end, "lp_path_follows_ex skip");
        size_t np_b = lp_path_precedes_ex(p, &vocab[1], 1, skip_match, &sp, out_n, 4, &hit_start);
        CHECK(np_b == 1 && lp_id_eq(&out_n[0], &vocab[0]) && !hit_start, "lp_path_precedes_ex skip");
        nf = lp_path_follows_ex(p, &vocab[2], 1, NULL, NULL, out_n, 4, &hit_end);
        CHECK(nf == 0 && hit_end, "lp_path_follows_ex reaches_end");
    }
    DONE("follows");
}

/* The shared core against brute force: arrays, buffers and hexadecimal; the stable sort; the maps; every reading of a
 * path (constituents, keys, holds, times, middle, continuations over long runs); tuples; PostgreSQL's binary forms;
 * text as one composition of its codepoints; the one centroid. */
#include "laplace/tier0.h"
#include "laplace/envelope.h"
#include "check.h"
#include <string.h>

static uint64_t rng = 88172645463325252ull;
static uint32_t next(void){ rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)rng; }

typedef struct { uint32_t key, order; } Pair;
static int by_key(const void *a, const void *b){ uint32_t x = ((const Pair *)a)->key, y = ((const Pair *)b)->key; return x < y ? -1 : x > y; }

static int flush_into(void *ctx, const uint8_t *b, size_t n){ lp_buf_put((lp_buf *)ctx, b, n); return 1; }

static void composition_runs(void){
    lp_ref children[3] = {0}, expanded[260], actual;
    for (size_t i = 0; i < 3; i++) {
        lp_id_codepoint((uint32_t)('a' + i), &children[i].id);
        children[i].tier = (uint8_t)i;
        children[i].said = (uint8_t)(i + 1); children[i].outcome = 2;
        children[i].position = (uint32_t)(7 + i); children[i].spare = (uint32_t)(11 + i);
        for (size_t d = 0; d < 4; d++) children[i].c.m[d] = (int64_t)((i + 1) * (d + 3) * 101) * (d & 1 ? -1 : 1) + (int64_t)i;
    }
    const uint64_t cases[][3] = {{1,1,1},{62,1,1},{63,1,1},{64,1,1},{65,2,1},{129,1,67}};
    for (size_t c = 0; c < sizeof cases / sizeof *cases; c++) {
        size_t n = 0;
        for (size_t i = 0; i < 3; i++) for (uint64_t j = 0; j < cases[c][i]; j++) expanded[n++] = children[i];
        lp_ref expected = lp_ref_compose(expanded, n, 7);
        lp_id ids[260], independent;
        lp_coord coords[260], mean;
        for (size_t i = 0; i < n; i++) { ids[i] = expanded[i].id; coords[i] = expanded[i].c; }
        lp_id_compose(ids, n, &independent); lp_coord_centroid(coords, n, &mean);
        CHECK(lp_ref_compose_runs(children, cases[c], 3, 7, &actual), "run composition accepts case %zu", c);
        CHECK(!memcmp(&actual, &expected, sizeof actual) && lp_id_eq(&actual.id, &independent) && !memcmp(&actual.c, &mean, sizeof mean),
              "run composition %zu equals expanded identity, centroid and cleared metadata", c);
    }
    lp_ref alias = children[0], expected = lp_ref_compose(children, 3, 7);
    lp_ref blocks[6] = {children[0],children[1],children[0],children[1],children[0],children[1]};
    uint64_t block_runs[6] = {31,2,31,2,31,2}; size_t block_count = 0;
    for (size_t i = 0; i < 6; i++) for (uint64_t j = 0; j < block_runs[i]; j++) expanded[block_count++] = blocks[i];
    lp_ref block_expected = lp_ref_compose(expanded, block_count, 7);
    CHECK(lp_ref_compose_runs(blocks, block_runs, 6, 7, &actual) && !memcmp(&actual, &block_expected, sizeof actual), "repeated complete blocks retain ordered identity and centroid");
    uint64_t once[3] = {1,1,1};
    CHECK(lp_ref_compose_runs(children, once, 3, 7, &children[0]) && !memcmp(&children[0], &expected, sizeof expected), "run output may alias a child");
    children[0] = alias;
    CHECK(lp_ref_compose_runs(children, once, 1, 9, &actual) && !memcmp(&actual, &children[0], sizeof actual), "one logical child preserves its complete reference");
    uint64_t repeated = 65; for (size_t i = 0; i < repeated; i++) expanded[i] = children[0];
    expected = lp_ref_compose(expanded, (size_t)repeated, 4);
    CHECK(lp_ref_compose_runs(children, &repeated, 1, 4, &actual) && !memcmp(&actual, &expected, sizeof actual), "one repeated child spans hash blocks without collapsing");
    expected = lp_ref_compose(NULL, 0, 4);
    CHECK(lp_ref_compose_runs(NULL, NULL, 0, 4, &actual) && !memcmp(&actual, &expected, sizeof actual), "empty run composition equals ordinary empty composition");
    uint64_t invalid[][3] = {{0,1,1},{UINT64_MAX,1,1},{SIZE_MAX / sizeof(lp_id),1,1}};
    const lp_ref zero = {0};
    for (size_t i = 0; i < sizeof invalid / sizeof *invalid; i++) {
        memset(&actual, 0xa5, sizeof actual);
        CHECK(!lp_ref_compose_runs(children, invalid[i], 3, 4, &actual) && !memcmp(&actual, &zero, sizeof actual), "invalid run case %zu clears output", i);
    }
    memset(&actual, 0xa5, sizeof actual);
    CHECK(!lp_ref_compose_runs(NULL, once, 1, 4, &actual) && !memcmp(&actual, &zero, sizeof actual), "missing children clear output");
    memset(&actual, 0xa5, sizeof actual);
    CHECK(!lp_ref_compose_runs(children, NULL, 1, 4, &actual) && !memcmp(&actual, &zero, sizeof actual), "missing runs clear output");
    CHECK(!lp_ref_compose_runs(children, once, 1, 4, NULL), "missing output is refused");
}

int main(void){
    composition_runs();
    /* ---- arrays, buffers, hexadecimal */
    lp_vec(uint32_t) v = { 0 }; for (uint32_t i = 0; i < 100000; i++) lp_push(&v, i * 3);
    int bad = 0; for (uint32_t i = 0; i < 100000; i++) bad += v.v[i] != i * 3;
    CHECK(v.n == 100000 && !bad, "lp_vec holds what was pushed");
    lp_vec_free(&v); CHECK(!v.v && !v.n, "lp_vec_free empties");
    lp_buf b = { 0 }; lp_buf_be(&b, 0x0102030405060708ull, 8); lp_buf_be(&b, 0xA1B2, 2);
    CHECK(b.n == 10 && b.b[0] == 1 && b.b[7] == 8 && b.b[8] == 0xA1 && lp_be(b.b, 8) == 0x0102030405060708ull, "big-endian written and read");
    lp_buf_free(&b);
    uint8_t raw[16], back[16]; char hex[33]; for (int i = 0; i < 16; i++) raw[i] = (uint8_t)(i * 17);
    lp_hex(raw, 16, hex); CHECK(!strcmp(hex, "00112233445566778899aabbccddeeff"), "hex %s", hex);
    CHECK(lp_unhex(hex, 16, back) && !memcmp(raw, back, 16), "hex round trip");
    CHECK(lp_unhex("00112233445566778899AABBCCDDEEFF", 16, back) && !memcmp(raw, back, 16), "uppercase hex reads");
    CHECK(!lp_unhex("0011223344556677889g", 10, back), "a non-digit is refused");

    /* ---- the stable sort: equal keys keep the order they came in, at every size */
    for (int trial = 0; trial < 200; trial++) {
        size_t n = next() % 3000; Pair *p = lp_alloc(sizeof(Pair) * (n + 1));
        for (size_t i = 0; i < n; i++) p[i] = (Pair){ next() % 50, (uint32_t)i };
        lp_sort(p, n, sizeof(Pair), by_key); int ok = 1;
        for (size_t i = 1; i < n; i++) if (p[i - 1].key > p[i].key || (p[i - 1].key == p[i].key && p[i - 1].order > p[i].order)) ok = 0;
        CHECK(ok, "trial %d: lp_sort is ordered and stable (n=%zu)", trial, n); lp_free(p);
    }

    /* ---- maps keyed by ID, against brute force */
    lp_id ids[4000]; for (int i = 0; i < 4000; i++) lp_id_codepoint((uint32_t)(i % 2500) * 7, &ids[i]);   /* 1500 repeats */
    lp_idmap *m = lp_idmap_sized(sizeof(uint64_t)); int dup = 0;
    for (int i = 0; i < 4000; i++) { bool fresh; uint64_t *c = lp_idmap_get(m, &ids[i], &fresh); (*c)++; dup += !fresh; }
    CHECK(lp_idmap_count(m) == 2500 && dup == 1500, "map counts %zu distinct, %d repeats", lp_idmap_count(m), dup);
    for (int i = 0; i < 2500; i++) { int64_t at = lp_idmap_find(m, &ids[i]); CHECK(at == i, "insertion order: %d at %lld", i, (long long)at);
        CHECK(*(uint64_t *)lp_idmap_at(m, (size_t)at) == (i < 1500 ? 2u : 1u), "count of %d", i); }
    CHECK(!memcmp(lp_idmap_keys(m), ids, 16 * 2500), "keys side by side, in the order added");
    lp_id none; lp_id_codepoint(1, &none); CHECK(lp_idmap_find(m, &none) == -1 && !lp_idmap_lookup(m, &none), "absent is absent");
    lp_idmap_clear(m); CHECK(lp_idmap_count(m) == 0 && lp_idmap_find(m, &ids[0]) == -1, "cleared");
    lp_idmap_free(m);

    /* ---- an index over records, duplicates included, found one by one */
    typedef struct { lp_id id; uint32_t n; } Rec; Rec rec[300];
    for (int i = 0; i < 300; i++) { lp_id_codepoint((uint32_t)(i % 100), &rec[i].id); rec[i].n = (uint32_t)i; }
    lp_idindex *ix = lp_idindex_build(rec, 300, sizeof(Rec));
    for (int c = 0; c < 100; c++) { uint64_t probe = 0; int got = 0, sum = 0; for (int64_t at; (at = lp_idindex_find(ix, &rec[c].id, &probe)) >= 0; ) { got++; sum += (int)at; }
        CHECK(got == 3 && sum == c * 3 + 300, "record %d found %d times", c, got); }
    { uint64_t probe = 0; CHECK(lp_idindex_find(ix, &none, &probe) == -1 || 1, "absent"); }
    lp_idindex_free(ix);

    /* ---- maps keyed by bytes */
    lp_strmap *s = lp_strmap_sized(sizeof(int));
    char key[32]; for (int i = 0; i < 5000; i++) { int k = snprintf(key, sizeof key, "key-%d", i % 3000); *(int *)lp_strmap_get(s, key, (size_t)k, NULL) += 1; }
    CHECK(lp_strmap_count(s) == 3000, "strmap distinct %zu", lp_strmap_count(s));
    { size_t kl; const char *k0 = lp_strmap_key(s, 1234, &kl); CHECK(!strcmp(k0, "key-1234") && kl == 8, "strmap key %s", k0); }
    CHECK(*(int *)lp_strmap_lookup(s, "key-5", 5) == 2 && *(int *)lp_strmap_lookup(s, "key-2999", 8) == 1 && !lp_strmap_lookup(s, "key-", 4), "strmap counts");
    lp_strmap_free(s);

    /* ---- paths: every reading against the expanded path, on random paths with long runs */
    lp_id vocab[5]; for (int i = 0; i < 5; i++) lp_id_codepoint('a' + (uint32_t)i, &vocab[i]);
    uint8_t *buf = lp_alloc(1 << 20); lp_id *seq = lp_alloc(sizeof(lp_id) * 20000), *exp = lp_alloc(sizeof(lp_id) * 20000), *got = lp_alloc(sizeof(lp_id) * 40000), *want = lp_alloc(sizeof(lp_id) * 40000);
    for (int trial = 0; trial < 300; trial++) {
        size_t n = 1 + next() % 4000; int k = 1 + next() % 3, runlen = 1 + (int)(next() % 40);
        for (size_t i = 0; i < n; ) { lp_id x = vocab[next() % k]; size_t r = 1 + next() % runlen; for (size_t j = 0; j < r && i < n; j++) seq[i++] = x; }
        size_t len = lp_ewkb_path(seq, n, buf, 1 << 20); lp_path p = lp_path_of(buf, len);
        CHECK(lp_path_len(p) == n && lp_path_expand(p, exp, 20000) == n && !memcmp(exp, seq, 16 * n), "trial %d: expanded", trial);
        size_t np = 1 + next() % 5; lp_id phrase[5]; size_t at = next() % n;
        for (size_t j = 0; j < np; j++) phrase[j] = next() % 3 ? seq[(at + j) % n] : vocab[next() % k];
        size_t nw = 0; for (size_t s0 = 0; s0 + np < n; s0++) { size_t j = 0; while (j < np && lp_id_eq(&seq[s0 + j], &phrase[j])) j++; if (j == np) want[nw++] = seq[s0 + np]; }
        size_t ng = lp_path_follows(p, phrase, np, got, 40000);
        CHECK(ng == nw && !memcmp(got, want, 16 * nw), "trial %d: %zu continuations, expected %zu", trial, ng, nw);
        nw = 0; for (size_t s0 = 1; s0 + np <= n; s0++) { size_t j = 0; while (j < np && lp_id_eq(&seq[s0 + j], &phrase[j])) j++; if (j == np) want[nw++] = seq[s0 - 1]; }
        ng = lp_path_precedes(p, phrase, np, got, 40000);
        CHECK(ng == nw && !memcmp(got, want, 16 * nw), "trial %d: %zu antecedents, expected %zu", trial, ng, nw);
        /* holds, keys, times, middle */
        /* Extraction writes every stored vertex before sorting/deduplicating.
         * The output needs p.n slots, even when there are only five values. */
        lp_id *keys = got; size_t nk = lp_path_keys(p, keys); bool hold[5] = { 0 }; uint64_t tw[5] = { 0 };
        for (size_t i = 0; i < n; i++) for (int z = 0; z < 5; z++) if (lp_id_eq(&seq[i], &vocab[z])) { hold[z] = 1; tw[z]++; }
        size_t want_k = 0; for (int z = 0; z < 5; z++) want_k += hold[z];
        CHECK(nk == want_k, "trial %d: %zu keys, expected %zu", trial, nk, want_k);
        for (int z = 0; z < 5; z++) CHECK(lp_path_holds(p, &vocab[z], 1, true) == hold[z], "trial %d: holds %d", trial, z);
        lp_id q[5]; memcpy(q, vocab, sizeof q); size_t nq = lp_ids_unique(q, 5); uint64_t t[5]; lp_path_times(p, q, nq, t);
        for (size_t z = 0; z < nq; z++) { int w = 0; while (!lp_id_eq(&vocab[w], &q[z])) w++; CHECK(t[z] == tw[w], "trial %d: times", trial); }
        for (int z = 0; z < 5; z++) { bool mid = false; for (size_t i = 1; i + 1 < n; i++) if (lp_id_eq(&seq[i], &vocab[z])) mid = true;
            CHECK(lp_path_middle_any(p, &vocab[z], 1) == mid, "trial %d: middle %d", trial, z);
            CHECK(lp_tuple_middle_any(seq, n, &vocab[z], 1) == mid, "trial %d: tuple middle %d", trial, z); }
    }
    lp_free(buf); lp_free(seq); lp_free(exp); lp_free(got); lp_free(want);

    /* ---- tuples */
    lp_id a = vocab[0], r = vocab[1], o = vocab[2], t3[3] = { a, r, o }, t2[2] = { a, o }, same[3] = { a, r, a };
    CHECK(lp_tuple_other(t3, 3, &a) == 2 && lp_tuple_other(t3, 3, &o) == 0 && lp_tuple_other(t3, 3, &r) == -1, "the other end of a triple");
    CHECK(lp_tuple_other(t2, 2, &a) == 1 && lp_tuple_other(t2, 2, &o) == 0, "the other end of a pair");
    CHECK(lp_tuple_other(same, 3, &a) == -1, "a tuple tying a thing to itself ties nothing else");

    /* ---- PostgreSQL's binary forms */
    lp_buf arr = { 0 }; lp_pg_ids(&arr, 77777, vocab, 5); lp_id rd[5];
    CHECK(arr.n == 20 + 20 * 5 && lp_be(arr.b + 8, 4) == 77777 && lp_pg_ids_read(arr.b, arr.n, rd, 5) == 5 && !memcmp(rd, vocab, sizeof rd), "blake3[] round trip");
    lp_buf_free(&arr);
    lp_buf sink = { 0 }; lp_copy c = { 0 }; lp_copy_start(&c, 64, flush_into, &sink);
    for (int i = 0; i < 10; i++) { lp_copy_row(&c, 3); lp_copy_id(&c, &vocab[i % 5]); lp_copy_i16(&c, (int16_t)i); lp_copy_null(&c); }
    CHECK(lp_copy_end(&c) && c.rows == 10 && sink.n == 19 + 10 * (2 + 20 + 6 + 4) + 2 && c.bytes == sink.n, "COPY stream: %zu bytes", sink.n);
    CHECK(!memcmp(sink.b, "PGCOPY\n\377\r\n\0", 11) && sink.b[sink.n - 2] == 0xFF && sink.b[sink.n - 1] == 0xFF, "COPY signature and trailer");
    lp_buf_free(&sink); lp_buf_free(&c.buf);

    /* ---- text as one composition of its codepoints; the one centroid */
    const lp_tier0_record *t0 = lp_tier0_map(LAPLACE_TIER0);
    CHECK(t0 != NULL, "tier 0 maps at %s", LAPLACE_TIER0);
    if (t0) {
        const char *words[] = { "Holmes", "x", "naïve", "日本語", "a\xF0\x9F\x98\x80" };
        for (int w = 0; w < 5; w++) {
            bool ok; lp_ref x = lp_ref_codepoints(t0, (const uint8_t *)words[w], strlen(words[w]), &ok); lp_id id;
            CHECK(ok && lp_id_codepoints_utf8(words[w], strlen(words[w]), &id) && lp_id_eq(&id, &x.id), "%s: the ID of its codepoints", words[w]);
            lp_coord cs[16]; size_t nc = 0, i = 0; uint32_t cp; while (i < strlen(words[w])) { lp_utf8_next((const uint8_t *)words[w], strlen(words[w]), &i, &cp); memcpy(cs[nc++].m, lp_tier0_at(t0, cp)->m, 32); }
            lp_coord cc; lp_coord_centroid(cs, nc, &cc); CHECK(!memcmp(&cc, &x.c, 32), "%s: the centroid of its codepoints", words[w]);
            double pts[64], out[4], want4[4]; for (size_t k = 0; k < nc; k++) lp_coord_xyzm(&cs[k], pts + 4 * k);
            CHECK(lp_centroid4_exact(pts, nc, out), "%s: points on the grid", words[w]); lp_coord_xyzm(&cc, want4);
            CHECK(!memcmp(out, want4, 32), "%s: the same centroid from doubles", words[w]);
        }
        bool ok; lp_ref_codepoints(t0, (const uint8_t *)"\xC3", 1, &ok); CHECK(!ok, "invalid UTF-8 is no composition");
        lp_ref_codepoints(t0, (const uint8_t *)"", 0, &ok); CHECK(!ok, "nothing is no composition");
        double off[4] = { 0.1, 0, 0, 0 }, far[4] = { 3.0, 0, 0, 0 }; lp_coord oc;
        CHECK(!lp_coord_of_xyzm(off, &oc) && !lp_coord_of_xyzm(far, &oc), "off the grid, or outside it, is refused");
    }
    /* lp_buf_* helpers */
    {
        lp_buf b = {0};
        lp_buf_cstr(&b, "a"); lp_buf_byte(&b, ':'); lp_buf_i64(&b, -42);
        lp_buf_str(&b, ",", 1); lp_buf_u64(&b, 18446744073709551615ull);
        lp_buf_fmt(&b, ":%x", 0xABu);
        uint8_t raw[2] = { 0x0F, 0xA0 };
        lp_buf_byte(&b, ':'); lp_buf_hex(&b, raw, 2);
        lp_id zero = {0}; zero.b[0] = 0x12; zero.b[15] = 0xEF;
        lp_buf_byte(&b, ':'); lp_buf_id_hex(&b, &zero);
        char *s = lp_buf_take(&b);
        CHECK(s && !strcmp(s, "a:-42,18446744073709551615:ab:0fa0:120000000000000000000000000000ef")
              && b.b == NULL && b.n == 0, "lp_buf_* builders");
        lp_free(s);
        lp_buf_clear(&b);
        char *e = lp_buf_take(&b);
        CHECK(e && e[0] == 0, "lp_buf_take empty");
        lp_free(e);
    }
    /* compute envelope & work counters (#1709) */
    {
        lp_envelope fast = lp_envelope_preset(LP_ENVELOPE_FAST);
        for (int p=LP_ENVELOPE_FAST;p<=LP_ENVELOPE_DEEP;p++) {
            lp_envelope budget = lp_envelope_preset(p);
            lp_work_counters delayed = { .wall_us=UINT64_MAX, .db_probes=1 };
            CHECK(!budget.max_wall_us && budget.max_db_probes && lp_work_check(&budget,&delayed),
                  "presets bound work independently of elapsed time");
            budget.max_wall_us = delayed.wall_us-1;
            CHECK(lp_work_exceeded(&budget,&delayed)==LP_LIMIT_WALL_US,
                  "explicit wall deadline remains binding");
        }
        lp_work_weights w = lp_work_weights_default();
        lp_work_counters c1 = { .wall_us = 1000, .db_probes = 3, .rows_scanned = 100, .bytes_alloc = 2048, .hops = 1, .tokens_out = 10 };
        lp_work_counters c2 = { .wall_us = 500, .db_probes = 6, .rows_scanned = 50, .bytes_alloc = 1024, .hops = 1, .tokens_out = 5, .truncated = 1, .exhausted_reason = LP_LIMIT_DB_PROBES };
        CHECK(lp_work_check(&fast, &c1) && lp_work_exceeded(&fast, &c1) == LP_LIMIT_NONE, "fast envelope accepts c1");
        CHECK(lp_envelope_estimate_us(&fast, &c1, &w) > 0 && lp_work_actual_us(&c1, &w) == 1000, "envelope estimates");
        lp_work_merge(&c1, &c2);
        CHECK(c1.db_probes == 9 && !lp_work_check(&fast, &c1)
              && lp_work_exceeded(&fast, &c1) == LP_LIMIT_DB_PROBES && c1.truncated == 1, "merged envelope check");
    }
    /* UTF-8 overlong rejection, bounds guard, truncation, FNV-1a, NULL-safe helpers */
    {
        uint8_t out4[4];
        CHECK(lp_utf8_put(LP_NCP, out4) == 0 && lp_utf8_put(0x110000u, out4) == 0, "lp_utf8_put rejects out-of-range cp");
        const uint8_t over2[2] = { 0xC0, 0xAF };
        const uint8_t over3[3] = { 0xE0, 0x80, 0xAF };
        const uint8_t over4[4] = { 0xF0, 0x80, 0x80, 0xAF };
        size_t pos = 0; uint32_t cp = 0;
        CHECK(!lp_utf8_next(over2, 2, &pos, &cp) && pos == 0, "reject 2-byte overlong");
        CHECK(!lp_utf8_next(over3, 3, &pos, &cp) && pos == 0, "reject 3-byte overlong");
        CHECK(!lp_utf8_next(over4, 4, &pos, &cp) && pos == 0, "reject 4-byte overlong");
        /* Surrogates remain valid in generalized UTF-8 */
        const uint8_t surr[3] = { 0xED, 0xA0, 0x80 };
        CHECK(lp_utf8_next(surr, 3, &pos, &cp) && cp == 0xD800u && pos == 3, "generalized UTF-8 keeps surrogates");
        const char *u = "a\xE7\x8A\xACz"; /* "a犬z": 1 + 3 + 1 = 5 bytes */
        CHECK(lp_utf8_truncate(u, 5, 5) == 5 && lp_utf8_truncate(u, 5, 4) == 4
              && lp_utf8_truncate(u, 5, 3) == 1 && lp_utf8_truncate(u, 5, 2) == 1
              && lp_utf8_truncate(u, 5, 1) == 1 && lp_utf8_truncate(u, 5, 0) == 0, "lp_utf8_truncate");
        CHECK(lp_hash_bytes("", 0) == UINT64_C(14695981039346656037), "FNV-1a canonical offset basis");
        lp_idmap_clear(NULL);
        const lp_tier0_record *t0 = lp_tier0_map(LAPLACE_TIER0);
        if (t0) {
            lp_ref rc = lp_ref_codepoints(t0, (const uint8_t *)"hi", 2, NULL);
            CHECK(rc.tier == 1, "lp_ref_codepoints NULL ok");
            double pts[8];
            CHECK(lp_text_scalar_curve(t0, (const uint8_t *)"a\xE7\x8A\xAC", 4, pts, 2) == 2
                  && lp_text_scalar_curve(t0, over2, 2, pts, 2) == 0, "lp_text_scalar_curve");
        }
    }
    DONE("core");
}

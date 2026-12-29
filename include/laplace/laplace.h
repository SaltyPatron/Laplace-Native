/* Laplace-Native: the shared native library of Laplace.
 *
 * Identity, UTF-8, tier 0, fixed-point coordinates, composition, text decomposition (UAX #29), geometry packing,
 * Hilbert order, trajectory matching, shape measures, consensus (Glicko-2 with signed trust), and the pull's search
 * kernels. Laplace-Engine and Laplace-postgres call it and keep no copy of any of it. Every function here is
 * deterministic: the same inputs give the same bits on every CPU, whichever SIMD path runs. */
#ifndef LAPLACE_H
#define LAPLACE_H

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32)
#  define LP_API __declspec(dllexport)
#else
#  define LP_API __attribute__((visibility("default")))
#endif

/* ---------------------------------------------------------------- constants */
#define LP_NCP        1114112u               /* codepoints in the Unicode codespace */
#define LP_FIXED_ONE  9007199254740992.0     /* 2^53: a coordinate m has the value m / 2^53 */

/* ---------------------------------------------------------------- CPU features and dispatch */
enum {
    LP_CPU_SSE2    = 1u << 0,
    LP_CPU_SSE41   = 1u << 1,
    LP_CPU_AVX2    = 1u << 2,                /* with FMA and BMI2: x86-64-v3 */
    LP_CPU_AVX512  = 1u << 3,                /* F, BW, VL, DQ: x86-64-v4 */
    LP_CPU_VNNI512 = 1u << 4,                /* AVX-512 VNNI */
    LP_CPU_AVXVNNI = 1u << 5,                /* AVX-VNNI (256-bit) */
    LP_CPU_AMX     = 1u << 6
};
LP_API uint32_t    lp_cpu_features(void);    /* what this CPU supports */
LP_API uint32_t    lp_cpu_active(void);      /* what the dispatcher uses (LAPLACE_ISA or configured ISA may lower it) */
LP_API const char *lp_cpu_describe(uint32_t features);
/* Process-level runtime configuration defaults supplied by a native or managed host.
 * When authoritative != 0 (explicit --config / LpEngineConfig), non-empty values take precedence over getenv();
 * when authoritative == 0 (auto-discovered config), explicit non-empty LAPLACE_* env vars still override.
 * Passing NULL leaves a slot unchanged; passing "" clears it. PostgreSQL backends never call these. */
LP_API void lp_configure_caches(const char *tier0_path, const char *flags_path,
                                const char *highway_path, const char *chess_path, int authoritative);
LP_API void lp_configure_branches(const char *tier0_branches, const char *highway_branches, int authoritative);
LP_API void lp_configure_isa(const char *isa, int authoritative);
/* Every Native operation measured on this machine, one line each on stdout (rate, ns per operation, bandwidth), each
 * SIMD kernel beside its scalar form; `laplace bench` prints it. */
LP_API void        lp_bench(void);

/* ---------------------------------------------------------------- memory: one way to grow, one allocator
 * Working memory (arrays, maps, buffers) comes from lp_realloc and goes back through lp_free, which a host may point at
 * its own allocator: the PostgreSQL extension points them at its memory contexts, so an error frees what a call held.
 * What lives as long as the process (the tables built over tier 0 and the highway) is never working memory. */
typedef void *(*lp_realloc_fn)(void *p, size_t n);
typedef void  (*lp_free_fn)(void *p);
LP_API void  lp_allocator(lp_realloc_fn grow, lp_free_fn release);   /* NULL, NULL: the C library's */
LP_API void *lp_realloc(void *p, size_t n);                          /* never NULL: an allocation that fails aborts */
LP_API void  lp_free(void *p);
static inline void *lp_alloc(size_t n){ return lp_realloc(NULL, n); }
static inline void *lp_zalloc(size_t n){ void *p = lp_realloc(NULL, n); memset(p, 0, n); return p; }
/* Room for at least need elements of size bytes in *p, whose room is *cap: doubled as it fills. Returns *p. */
LP_API void *lp_reserve(void **p, size_t *cap, size_t need, size_t size);

/* A growable array of any type, the one way an array grows in Laplace:
 *   lp_vec(lp_id) ids = { 0 };  lp_push(&ids, id);  ids.v[i] for i < ids.n;  lp_vec_free(&ids); */
#define lp_vec(T)            struct { T *v; size_t n, cap; }
#define lp_vec_reserve(a, k) lp_reserve((void **)&(a)->v, &(a)->cap, (k), sizeof *(a)->v)
#define lp_push(a, ...)      (lp_vec_reserve((a), (a)->n + 1), (a)->v[(a)->n++] = (__VA_ARGS__))
#define lp_vec_add(a)        (lp_vec_reserve((a), (a)->n + 1), memset(&(a)->v[(a)->n], 0, sizeof *(a)->v), &(a)->v[(a)->n++])
#define lp_vec_free(a)       (lp_free((a)->v), (a)->v = NULL, (a)->n = (a)->cap = 0)

/* Bytes as they are written for someone else to read: a file, the wire, a COPY stream. */
typedef struct { uint8_t *b; size_t n, cap; } lp_buf;
LP_API uint8_t *lp_buf_room(lp_buf *, size_t k);                    /* k more bytes at the end: where they go */
static inline void lp_buf_put(lp_buf *b, const void *p, size_t k){ if (k) memcpy(lp_buf_room(b, k), p, k); }
static inline void lp_buf_free(lp_buf *b){ lp_free(b->b); b->b = NULL; b->n = b->cap = 0; }
static inline void lp_buf_clear(lp_buf *b){ if (!b) return; b->n = 0; if (b->b) b->b[0] = 0; }
static inline void lp_buf_byte(lp_buf *b, uint8_t c){ *lp_buf_room(b, 1) = c; }
static inline void lp_buf_str(lp_buf *b, const char *s, size_t len){ if (s && len) lp_buf_put(b, s, len); }
static inline void lp_buf_cstr(lp_buf *b, const char *s){ if (s && *s) lp_buf_put(b, s, strlen(s)); }
LP_API char *lp_buf_take(lp_buf *b);
LP_API void lp_buf_i64(lp_buf *b, int64_t v);
LP_API void lp_buf_u64(lp_buf *b, uint64_t v);
LP_API void lp_buf_hex(lp_buf *b, const void *bytes, size_t n);
static inline size_t lp_buf_vfmt(lp_buf *b, const char *fmt, va_list ap){
    if (!b || !fmt) return 0;
    va_list copy; va_copy(copy, ap);
    int need = vsnprintf(NULL, 0, fmt, copy);
    va_end(copy);
    if (need <= 0) return 0;
    uint8_t *dst = lp_buf_room(b, (size_t)need + 1);
    vsnprintf((char *)dst, (size_t)need + 1, fmt, ap);
    b->n--;
    return (size_t)need;
}
static inline size_t lp_buf_fmt(lp_buf *b, const char *fmt, ...){
    va_list ap; va_start(ap, fmt);
    size_t n = lp_buf_vfmt(b, fmt, ap);
    va_end(ap);
    return n;
}

/* Big-endian, as the database writes and reads every binary value. */
static inline uint64_t lp_be(const void *p, int n){ const uint8_t *b = (const uint8_t *)p; uint64_t u = 0; for (int i = 0; i < n; i++) u = u << 8 | b[i]; return u; }
static inline double   lp_be_f64(const void *p){ uint64_t u = lp_be(p, 8); double d; memcpy(&d, &u, 8); return d; }
static inline void     lp_put_be(uint8_t *p, uint64_t v, int n){ for (int i = n - 1; i >= 0; i--) { p[i] = (uint8_t)v; v >>= 8; } }
static inline void     lp_buf_be(lp_buf *b, uint64_t v, int n){ lp_put_be(lp_buf_room(b, (size_t)n), v, n); }
static inline void     lp_buf_be_f64(lp_buf *b, double d){ uint64_t u; memcpy(&u, &d, 8); lp_buf_be(b, u, 8); }
static inline void     lp_buf_be_f32(lp_buf *b, float f){ uint32_t u; memcpy(&u, &f, 4); lp_buf_be(b, u, 4); }

/* Hexadecimal: 2n lowercase digits and a NUL; and back, false on anything but 2n hexadecimal digits. */
LP_API void lp_hex(const void *bytes, size_t n, char *out);
LP_API bool lp_unhex(const char *s, size_t n, void *out);

/* A whole file mapped read-only and shared (paths are UTF-8 on every platform), its size in *size when size is given;
 * NULL when it cannot be opened or mapped, is empty, or (want not 0) is not exactly want bytes. The one way a Laplace
 * program maps a file: tier 0, the highway, a model's tensors, a tablebase. */
LP_API const void *lp_map_file(const char *path, size_t want, size_t *size);
LP_API void        lp_unmap_file(const void *p, size_t size);

/* Sorting that gives the same order on every platform: stable, so what compares equal keeps the order it came in
 * (the C library's qsort promises neither, and differs between releases). */
LP_API void lp_sort(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *));

/* ---------------------------------------------------------------- identity */
typedef struct { uint8_t b[16]; } lp_id;
static inline bool lp_id_eq(const lp_id *a, const lp_id *b){ return !memcmp(a->b, b->b, 16); }
static inline int  lp_id_cmp(const void *a, const void *b){ return memcmp(a, b, 16); }      /* byte order: the database's */
static inline void lp_id_hex(const lp_id *id, char out[33]){ lp_hex(id->b, 16, out); }
static inline bool lp_id_unhex(const char *s, lp_id *out){ return lp_unhex(s, 16, out->b); }
LP_API void lp_buf_id_hex(lp_buf *b, const lp_id *id);

/* Raw bytes, including the empty input. Text identity uses lp_text_id. */
LP_API bool lp_blake3_128(const uint8_t *data, size_t len, lp_id *out);
/* A codepoint's ID: BLAKE3-128 of its UTF-8 bytes; surrogates are written in the generalized 3-byte form. */
LP_API void lp_id_codepoint(uint32_t cp, lp_id *out);
/* A composition's ID: BLAKE3-128 of its children's IDs in order, repeats included. One child is that child. */
LP_API void lp_id_compose(const lp_id *children, size_t n, lp_id *out);
/* The same identity from ordered runs, without an expanded child array or heap
 * allocation. reader returns 0 with (child, run), 1 at end, negative on failure.
 * count is the exact expanded count, including repeats; the reader must end
 * there. Zero runs, early/late end and byte-count overflow fail without changing
 * out. Empty input hashes the empty sequence; one child remains that child. */
typedef int (*lp_id_run_reader)(void *context, lp_id *child, uint64_t *run);
LP_API bool lp_id_compose_runs(size_t count, lp_id_run_reader reader, void *context, lp_id *out);
/* The ID of a UTF-8 string taken as one composition of its codepoints. Returns false on invalid UTF-8. */
LP_API bool lp_id_codepoints_utf8(const char *s, size_t len, lp_id *out);

/* Ordered occurrence pairs at each logical offset lo..hi (inclusive). Runs remain compressed: a callback receives the
 * number of equal pairs represented by an overlap. All runs must be positive and their sum fit uint64_t; lo must be
 * positive. Empty input or offsets beyond its length emit nothing. false means invalid input or the visitor stopped. */
typedef struct { lp_id id; uint64_t count; } lp_id_run;
typedef bool (*lp_id_pair_visit)(void *context, const lp_id *subject,
    const lp_id *object, uint64_t gap, uint64_t occurrences);
LP_API bool lp_id_run_pairs(const lp_id_run *runs, size_t n, uint64_t lo,
    uint64_t hi, lp_id_pair_visit visit, void *context);

/* Dependency depth of an in-memory DAG, independently of semantic tier. reader advances its cursor and returns 0 with
 * a child index and edge distance, 1 at end, negative on failure. A leaf has level 1; a parent is at least child level
 * + distance (distance 0 groups dependencies committed atomically in a shared wave). Iterative traversal uses a stack
 * bounded by graph depth. All nodes are checked before success so callers can reject cycles (ELOOP) or invalid args
 * (EINVAL) before publishing. levels holds n values and is usable only on success. */
typedef int (*lp_dag_child_reader)(void *context, size_t node, size_t *cursor, size_t *child, size_t *distance);
LP_API bool lp_dag_levels(size_t n, lp_dag_child_reader reader, void *context, size_t *levels);

/* How many times each node stands under top: counts[top] = 1 and every child accumulates parent count x edge times, in
 * topological order. reader advances its cursor and returns 0 with a child index and the edge's times (its run), 1 at
 * end, negative on failure. counts holds n values, usable only on success; a cycle is ELOOP, bad input EINVAL. One walk
 * for every reader that tallies testimony under a trunk (the Engine's replay and held, the extension's contained
 * series). */
typedef int (*lp_dag_edge_reader)(void *context, size_t node, size_t *cursor, size_t *child, uint64_t *times);
LP_API bool lp_dag_multiplicity(size_t n, lp_dag_edge_reader reader, void *context, size_t top, double *counts);
/* The same walk in two steps, for a reader that counts under many tops of one DAG: lp_dag_order writes a topological
 * order of all n nodes once (ELOOP on a cycle); lp_dag_count then counts under one top along it and allocates nothing,
 * so a reader interrupted mid-count leaks nothing. Each count is bit-identical to lp_dag_multiplicity's. */
LP_API bool lp_dag_order(size_t n, lp_dag_edge_reader reader, void *context, size_t *order);
LP_API bool lp_dag_count(size_t n, lp_dag_edge_reader reader, void *context, const size_t *order, size_t top, double *counts);
/* The same count under one top over the nodes it reaches alone, for a reader that counts under many tops of one large
 * DAG (each top's work is its own reach, never all n nodes). rank: each node's place in lp_dag_order's order (the
 * inverse of order). counts and mark: n entries, zero on entry; counts is left set on the reach (the caller reads them
 * and zeroes them, and mark, for the next top: lp_dag_reach_clear). reach: n entries of scratch, written with the nodes
 * top reaches in the order's order; stack: n entries of scratch. The count of the reach, or (size_t)-1 with errno set.
 * Each count is bit-identical to lp_dag_count's: a child adds its parents' counts in the same order. */
LP_API size_t lp_dag_count_reach(size_t n, lp_dag_edge_reader reader, void *context, const size_t *order, const size_t *rank,
                                 size_t top, double *counts, uint8_t *mark, size_t *reach, size_t *stack);
LP_API void lp_dag_reach_clear(const size_t *reach, size_t count, double *counts, uint8_t *mark);
/* The same count in exact whole numbers, for readers that report occurrences as integers; EOVERFLOW past 2^64-1. */
LP_API bool lp_dag_count_exact(size_t n, lp_dag_edge_reader reader, void *context, const size_t *order, size_t top, uint64_t *counts);

/* Strongly connected groups of a logical dependency graph using the same indexed child reader as lp_dag_levels. Every
 * node receives a component in [0,count), numbered with dependencies before their consumers; cycles form one component.
 * Iterative O(nodes+edges) work and O(nodes) workspace; errno reports malformed input or storage failure. */
LP_API bool lp_graph_components(size_t n, lp_dag_child_reader reader, void *context,
                                size_t *components, size_t *count);

/* ---------------------------------------------------------------- UTF-8 */
/* A codepoint's UTF-8 bytes; surrogates are written in the generalized 3-byte form. Returns the length, 1 to 4. */
LP_API size_t lp_utf8_put(uint32_t cp, uint8_t out[4]);
/* The codepoint at s[*i], advancing *i past it. Returns false without
 * advancing at or beyond the end of the span, on malformed sequences or
 * on values outside the codespace. */
LP_API bool lp_utf8_next(const uint8_t *s, size_t n, size_t *i, uint32_t *cp);
/* Largest prefix byte length <= max_bytes (and <= len) ending on a valid UTF-8 codepoint boundary. */
LP_API size_t lp_utf8_truncate(const char *s, size_t len, size_t max_bytes);

/* ---------------------------------------------------------------- fixed-point coordinates */
typedef struct { int64_t m[4]; } lp_coord;   /* value = m / 2^53 on each axis */

/* The exact integer average of n coordinates, truncated toward zero. */
LP_API void lp_coord_centroid(const lp_coord *c, size_t n, lp_coord *out);
/* The same average taken a coordinate at a time: four 128-bit sums, each divided once when the mean is asked for. Every
 * centroid in Laplace is this one. */
typedef struct { __int128 s[4]; uint64_t n; } lp_coord_sum;
static inline void lp_coord_add(lp_coord_sum *a, const int64_t m[4]){ for (int d = 0; d < 4; d++) a->s[d] += m[d]; a->n++; }
LP_API void lp_coord_mean(const lp_coord_sum *a, lp_coord *out);         /* 0 when nothing was added */
/* Inside the wall: m . m <= 2^106, exactly. */
LP_API bool lp_coord_inside(const lp_coord *c);
/* 4D Hilbert value on a 16-bit grid over [-1, 1]^4 (Skilling). */
LP_API uint64_t lp_hilbert4(const lp_coord *c);
LP_API uint64_t lp_hilbert4_grid(const uint32_t g[4]);
/* The grid coordinate lp_hilbert4 gives a real coordinate x: floor((x + 1) / 2 * 65536), clamped to [0, 65535]
 * (NaN to 0). */
LP_API uint32_t lp_hilbert4_axis(double x);
/* The grid cell of a Hilbert value: lp_hilbert4_grid's inverse. */
LP_API void lp_hilbert4_decode(uint64_t h, uint32_t g[4]);
/* The Hilbert values of the grid cells in the box lo..hi (inclusive on each axis), as ranges in ascending order with
 * adjacent ones merged, at most cap of them (cap >= 1). Exact when the box's exact cover takes at most LP_HRANGE_WORK
 * cells of work (the cells inside it plus the cells crossing its faces, over the whole 16-ary tree of Hilbert cells)
 * and the merged ranges fit cap. Otherwise the narrowest gaps between ranges are closed until they fit, and a box
 * beyond the work bound is covered a level at a time with crossing cells taken whole, so the ranges always cover the
 * box and may cover cells outside it (a query filters on the coordinates). A call decodes at most 16 LP_HRANGE_WORK
 * cells and holds about 128 KB. Returns the number written; 0 when lo > hi on an axis; without memory, the one range
 * of the whole space, which covers. */
#define LP_HRANGE_WORK 4096
typedef struct { uint64_t lo, hi; } lp_hrange;
LP_API size_t lp_hilbert4_ranges(const uint32_t lo[4], const uint32_t hi[4], lp_hrange *out, size_t cap);
/* Same as lp_hilbert4_ranges, pruned simultaneously against the unit 4-ball B^4_1 (||x||_2 <= 1, since 69.16% of
 * [-1,1]^4 is empty exterior space) and the exact Euclidean 4-ball ||x - center||_2 <= radius. Gap coalescing
 * weights each gap by its live B^4_1 overlap so exterior dead space merges at cost 0. */
LP_API size_t lp_hilbert4_ball_ranges(const lp_coord *center, double radius, lp_hrange *out, size_t cap);
/* The Hilbert value as it is stored: its top bit flipped, so bigint order is Hilbert order. */
LP_API int64_t lp_hilbert_key(uint64_t h);
/* A coordinate as the four doubles it is, m / 2^53; and back, false when a double is not on the fixed-point grid (or
 * outside [-1, 1]). */
static inline void lp_coord_xyzm(const lp_coord *c, double out[4]){ for (int d = 0; d < 4; d++) out[d] = (double)c->m[d] / LP_FIXED_ONE; }
LP_API bool lp_coord_of_xyzm(const double x[4], lp_coord *out);
/* A coordinate from doubles that need not lie on the grid: each truncated toward zero onto it, held to [-1, 1]. */
LP_API void lp_coord_trunc(const double x[4], lp_coord *out);

/* ---------------------------------------------------------------- IDs written into geometry */
/* An ID's 128 bits go into the X, Y, Z mantissas (43 + 43 + 42 bits) with exponent -2, so the three values lie in
 * [0.25, 0.5), inside the 4-ball. */
LP_API void lp_id_to_xyz(const lp_id *id, double xyz[3]);
LP_API void lp_xyz_to_id(const double xyz[3], lp_id *out);

/* EWKB for a physicality path: a POINT ZM when there is one run, else a LINESTRING ZM, one vertex per run of
 * identical children with the run length in M. Returns the bytes written, or the bytes needed if cap is too small. */
LP_API size_t lp_ewkb_path(const lp_id *children, size_t n, uint8_t *out, size_t cap);
/* The same path from runs already collapsed: vertex i is ids[i] repeated runs[i] times. */
LP_API size_t lp_ewkb_runs(const lp_id *ids, const uint64_t *m, size_t nv, uint8_t *out, size_t cap);   /* m: each vertex's M bits as written (lp_m_of) */
/* The same, each vertex carrying a value in its spare bits (spare[i]; 0 is none; NULL: none at all). */
LP_API size_t lp_ewkb_runs_spare(const lp_id *ids, const uint64_t *m, const uint32_t *spare, size_t nv, uint8_t *out, size_t cap);
/* A vertex's spare bits (Identity: the 28 bits of X, Y and Z the 128-bit ID leaves; values from known lists, a small
 * tag saying which layout): bits 0-3 the layout's tag, 4-27 its payload; 0 is no value. The ID is read through its own
 * bits only (lp_xyz_id_mask), so a value never changes which entity a vertex is. */
#define LP_SPARE_BITS     28
#define LP_SPARE_TAG_BITS 4
static inline uint32_t lp_spare_of(uint32_t tag, uint32_t payload){ return (tag & 0xF) | (payload << LP_SPARE_TAG_BITS); }
static inline uint32_t lp_spare_tag(uint32_t v){ return v & 0xF; }
static inline uint32_t lp_spare_payload(uint32_t v){ return v >> LP_SPARE_TAG_BITS; }
LP_API extern const uint64_t lp_xyz_id_mask[3];
LP_API uint32_t lp_xyz_spare(const double xyz[3]);
LP_API void lp_xyz_spare_set(double xyz[3], uint32_t v);
/* A POINT ZM of real 4D coordinates, as EWKB (37 bytes). */
LP_API size_t lp_ewkb_point4(const double xyzm[4], uint8_t *out, size_t cap);
static inline size_t lp_ewkb_coord(const lp_coord *c, uint8_t *out, size_t cap){ double x[4]; lp_coord_xyzm(c, x); return lp_ewkb_point4(x, out, cap); }
/* Read a contiguous POINT ZM / LINESTRING ZM body in native byte order (optional SRID). For polygons, collections
 * and other byte orders use geometry.h's span visitor. Returns the vertex count and points
 * *vertices at the first vertex (32 bytes each: X, Y, Z, M), or 0 on malformed input. */
LP_API size_t lp_ewkb_vertices(const uint8_t *ewkb, size_t len, const uint8_t **vertices);

/* ---------------------------------------------------------------- trajectory matching */
/* Every place the phrase occurs as a run inside the path (vertices expanded by run length), the ID of the vertex
 * that follows it. Matching compares raw vertex bytes; only continuations are decoded. Returns the number of
 * continuations found; at most cap are written. */
LP_API size_t lp_follows(const uint8_t *ewkb, size_t len, const lp_id *phrase, size_t np, lp_id *out, size_t cap);
/* The same matches, the ID of the constituent that stands before each: within a run its own constituent, before the
 * run's first copy the vertex before it. Never crosses a component boundary. */
LP_API size_t lp_precedes(const uint8_t *ewkb, size_t len, const lp_id *phrase, size_t np, lp_id *out, size_t cap);

/* ---------------------------------------------------------------- paths, as every reader meets them
 * A path is its vertex block: n vertices of 32 bytes, X, Y, Z (a constituent's ID, packed) and M (its run, and what it
 * is said to be). EWKB carries the block after a header; PostGIS's own serialization carries the same block, so a
 * reader inside the database hands it over as it lies, and nothing is copied to be read. Every operation on a path's
 * constituents is one of these, for the engine, the extension and every tool alike. */
typedef struct { const uint8_t *v; size_t n; } lp_path;
typedef struct { lp_id id; uint32_t run, said, spare, outcome, position; } lp_vertex;   /* spare: the value its spare bits carry, 0 none; outcome, position: how a claim vertex was said (lp_m_outcome) */
LP_API lp_path lp_path_of(const uint8_t *ewkb, size_t len);                  /* n = 0 when it is no path */
static inline lp_path lp_path_block(const void *xyzm, size_t n){ lp_path p = { (const uint8_t *)xyzm, n }; return p; }
LP_API lp_id    lp_path_id(lp_path, size_t i);                               /* vertex i's ID */
LP_API uint32_t lp_path_run(lp_path, size_t i);                              /* how many times vertex i stands */
LP_API size_t   lp_path_len(lp_path);                                        /* its constituents, each run written out */
/* Its constituents in order, each run written out: returns how many there are; at most cap are written. */
LP_API size_t lp_path_expand(lp_path, lp_id *out, size_t cap);
/* Single-pass RLE expansion of both constituent IDs and per-vertex said roles (either output may be NULL).
 * Returns total expanded count, or 0 with errno=EOVERFLOW on length overflow. */
LP_API size_t lp_path_expand_saids(lp_path, lp_id *ids, uint32_t *saids, size_t cap);
/* First and last constituent IDs of a non-empty path (either pointer may be NULL). Returns false if empty. */
LP_API bool   lp_path_endpoints(lp_path, lp_id *first, lp_id *last);
/* True when any vertex carries a said role whose bit (1u << said) is set in said_bitmask. */
LP_API bool   lp_path_has_role_mask(lp_path, uint32_t said_bitmask);
/* Its vertices as stored: ID, run, what each is said to be, and its spare bits' value. Returns the vertex count; at most cap are written. */
LP_API size_t lp_path_decode(lp_path, lp_vertex *out, size_t cap);
/* Merge optional said annotations over the same ordered constituent sequence.
 * An absent annotation may become known; distinct nonzero annotations, scores,
 * outcomes or positions conflict. Identity and run counts never change.
 * Returns the EWKB size (also when out is NULL), or zero for a conflict. */
LP_API size_t lp_ewkb_enrich_path(lp_path recorded, lp_path incoming, uint8_t *out, size_t cap);
/* The distinct IDs it holds, in byte order (the keys of the container index): out holds n; returns how many. */
LP_API size_t lp_path_keys(lp_path, lp_id *out);
/* Whether it holds every one of ids (all) or any of them. */
LP_API bool   lp_path_holds(lp_path, const lp_id *ids, size_t n, bool all);
/* How many times it holds each of ids, runs counted: ids sorted and distinct (lp_ids_unique); times[i] for ids[i]. */
LP_API void   lp_path_times(lp_path, const lp_id *ids, size_t n, uint64_t *times);
/* Whether any of ids stands between its first constituent and its last, runs counted as what they repeat: the place a
 * claim's predicate takes. */
LP_API bool   lp_path_middle_any(lp_path, const lp_id *ids, size_t n);
/* What vertex i is said to be within the path (LP_SAID_*), 0 none. */
LP_API uint32_t lp_path_said(lp_path, size_t i);

/* Every place the phrase occurs as a run inside it, the ID of the constituent that follows: lp_follows on a path. */
LP_API size_t lp_path_follows(lp_path, const lp_id *phrase, size_t np, lp_id *out, size_t cap);
/* Every place the phrase occurs as a run inside it, the ID of the constituent before it: lp_precedes on a path. */
LP_API size_t lp_path_precedes(lp_path, const lp_id *phrase, size_t np, lp_id *out, size_t cap);
/* Separator-aware continuations and antecedents over a path: skips vertices matching skip(skip_ctx, &id)
 * (when skip != NULL) before taking the neighbor, and reports via *reaches_end / *reaches_start whether any
 * occurrence ended at the boundary of the path. */
typedef bool (*lp_id_skip_fn)(void *context, const lp_id *id);
LP_API size_t lp_path_follows_ex(lp_path, const lp_id *phrase, size_t np, lp_id_skip_fn skip, void *skip_ctx,
                                 lp_id *out, size_t cap, bool *reaches_end);
LP_API size_t lp_path_precedes_ex(lp_path, const lp_id *phrase, size_t np, lp_id_skip_fn skip, void *skip_ctx,
                                  lp_id *out, size_t cap, bool *reaches_start);

/* The same, from EWKB as the database sends it. */
LP_API size_t lp_path_ids(const uint8_t *ewkb, size_t len, lp_id *out, size_t cap);
LP_API size_t lp_path_vertices(const uint8_t *ewkb, size_t len, lp_vertex *out, size_t cap);

/* IDs sorted in byte order and each kept once, in place: returns how many are left. */
LP_API size_t lp_ids_unique(lp_id *ids, size_t n);

/* ---------------------------------------------------------------- tuples: what a claim's parts are
 * A claim is a tuple of entities: its first part and its last are what it ties together, and what stands between them
 * names the tie. */
/* The other end of a tuple from `at`: the last part's index when at is the first, the first's when at is the last; -1
 * when at is neither end, or both ends are at. */
LP_API int  lp_tuple_other(const lp_id *part, size_t n, const lp_id *at);
/* Whether any of ids stands between the first part and the last. */
LP_API bool lp_tuple_middle_any(const lp_id *part, size_t n, const lp_id *ids, size_t nids);
/* Canonical RLE-aware claim decoder (subject, optional relation at logical index 1, object at logical end).
 * Returns false when the expanded path has fewer than 2 constituents. For arity 2, has_relation is false. */
typedef struct {
    lp_id    subj;
    lp_id    rel;
    lp_id    obj;
    uint32_t arity;
    bool     has_relation;
} lp_claim_parts;
LP_API bool lp_claim_decode(lp_path p, lp_claim_parts *out);

/* ---------------------------------------------------------------- maps keyed by ID
 * One open-addressing table for every set or map of IDs: an ID is a BLAKE3 hash, so its own bits are the hash (bytes 8
 * to 15, which nothing shards or partitions by). Entries keep the order they were added in, keys side by side, each
 * with a value of the size the map was made for, zeroed when it is added. */
typedef struct lp_idmap lp_idmap;
LP_API lp_idmap    *lp_idmap_new(void);                                      /* a 32-bit value per ID */
LP_API lp_idmap    *lp_idmap_sized(size_t value_bytes);                      /* any value: a count, a sum, a struct */
LP_API void         lp_idmap_free(lp_idmap *);
LP_API void         lp_idmap_clear(lp_idmap *);                              /* empty, its room kept */
LP_API size_t       lp_idmap_put(lp_idmap *, const lp_id *id, bool *fresh);  /* the entry's index; fresh: it was added */
LP_API int64_t      lp_idmap_find(const lp_idmap *, const lp_id *id);        /* the entry's index, or -1 */
LP_API size_t       lp_idmap_count(const lp_idmap *);
LP_API const lp_id *lp_idmap_key(const lp_idmap *, size_t i);
LP_API const lp_id *lp_idmap_keys(const lp_idmap *);                         /* every key, in the order added */
LP_API void        *lp_idmap_at(lp_idmap *, size_t i);                       /* entry i's value */
LP_API uint32_t    *lp_idmap_value(lp_idmap *, size_t i);                    /* entry i's value, in a map of 32-bit values */
/* An ID's value, added (zeroed) when it is new: *fresh, when given, says which. */
static inline void *lp_idmap_get(lp_idmap *m, const lp_id *id, bool *fresh){ return lp_idmap_at(m, lp_idmap_put(m, id, fresh)); }
static inline void *lp_idmap_lookup(lp_idmap *m, const lp_id *id){ int64_t i = lp_idmap_find(m, id); return i < 0 ? NULL : lp_idmap_at(m, (size_t)i); }

/* An index over records that hold their own IDs (tier 0, the highway): only their places are kept, never a copy. The
 * ID is at the start of each record of stride bytes. find gives the records with this ID one by one: *probe starts at
 * 0 and is advanced; -1 when there are no more. */
typedef struct lp_idindex lp_idindex;
LP_API lp_idindex *lp_idindex_build(const void *records, size_t n, size_t stride);
LP_API void        lp_idindex_free(lp_idindex *);
LP_API int64_t     lp_idindex_find(const lp_idindex *, const lp_id *id, uint64_t *probe);

/* A map keyed by bytes (a name, a source's key), each key kept once: the same table as lp_idmap, the key hashed. */
typedef struct lp_strmap lp_strmap;
LP_API lp_strmap   *lp_strmap_sized(size_t value_bytes);
LP_API void         lp_strmap_free(lp_strmap *);
LP_API size_t       lp_strmap_put(lp_strmap *, const void *key, size_t len, bool *fresh);
LP_API int64_t      lp_strmap_find(const lp_strmap *, const void *key, size_t len);
LP_API size_t       lp_strmap_count(const lp_strmap *);
LP_API const char  *lp_strmap_key(const lp_strmap *, size_t i, size_t *len);  /* NUL-terminated as well */
LP_API void        *lp_strmap_at(lp_strmap *, size_t i);
static inline void *lp_strmap_get(lp_strmap *m, const void *k, size_t len, bool *fresh){ return lp_strmap_at(m, lp_strmap_put(m, k, len, fresh)); }
static inline void *lp_strmap_lookup(lp_strmap *m, const void *k, size_t len){ int64_t i = lp_strmap_find(m, k, len); return i < 0 ? NULL : lp_strmap_at(m, (size_t)i); }
LP_API uint64_t     lp_hash_bytes(const void *p, size_t n);                  /* FNV-1a, 64 bits */

/* ---------------------------------------------------------------- PostgreSQL's binary forms, as bytes
 * What a client sends the database and reads back in binary: arrays of IDs, and COPY streams. Pure bytes, no libpq, so
 * every client writes them one way. */
/* An array of IDs (blake3[]) of the element type elem_oid. */
LP_API void   lp_pg_ids(lp_buf *, uint32_t elem_oid, const lp_id *ids, size_t n);
/* An array's header; its n elements follow, each lp_pg_elem (or a NULL, length -1). */
LP_API void   lp_pg_array(lp_buf *, uint32_t elem_oid, size_t n);
static inline void lp_pg_elem(lp_buf *b, const void *p, uint32_t len){ lp_buf_be(b, len, 4); lp_buf_put(b, p, len); }
/* The IDs of a blake3[] as the database sends it: returns how many it holds; at most cap are written. */
LP_API size_t lp_pg_ids_read(const uint8_t *a, size_t len, lp_id *out, size_t cap);

/* A binary COPY stream: rows go into the buffer and out through flush (PQputCopyData, or a file) whenever it holds
 * flush_at bytes. lp_copy_start writes the header, lp_copy_end the trailer and the last flush; flush returns 0 on
 * failure, and lp_copy_end returns whether every flush succeeded. */
typedef int (*lp_copy_flush_fn)(void *ctx, const uint8_t *bytes, size_t n);
typedef struct { lp_buf buf; size_t flush_at; lp_copy_flush_fn flush; void *ctx; uint64_t rows, bytes; bool failed; } lp_copy;
LP_API void lp_copy_start(lp_copy *, size_t flush_at, lp_copy_flush_fn, void *ctx);
LP_API void lp_copy_row(lp_copy *, uint16_t fields);                         /* a row of this many fields begins */
LP_API void lp_copy_field(lp_copy *, const void *p, uint32_t len);
LP_API bool lp_copy_end(lp_copy *);
static inline void lp_copy_null(lp_copy *c){ lp_buf_be(&c->buf, 0xFFFFFFFFu, 4); }
static inline void lp_copy_id(lp_copy *c, const lp_id *id){ lp_copy_field(c, id->b, 16); }
static inline void lp_copy_i16(lp_copy *c, int16_t v){ lp_buf_be(&c->buf, 2, 4); lp_buf_be(&c->buf, (uint16_t)v, 2); }
static inline void lp_copy_i32(lp_copy *c, int32_t v){ lp_buf_be(&c->buf, 4, 4); lp_buf_be(&c->buf, (uint32_t)v, 4); }
static inline void lp_copy_i64(lp_copy *c, int64_t v){ lp_buf_be(&c->buf, 8, 4); lp_buf_be(&c->buf, (uint64_t)v, 8); }
static inline void lp_copy_f32(lp_copy *c, float v){ lp_buf_be(&c->buf, 4, 4); lp_buf_be_f32(&c->buf, v); }
static inline void lp_copy_f64(lp_copy *c, double v){ lp_buf_be(&c->buf, 8, 4); lp_buf_be_f64(&c->buf, v); }

/* ---------------------------------------------------------------- 4D geometry on real coordinates */
LP_API double lp_distance4(const double a[4], const double b[4]);

/* Shape measures between 4D vertex sequences (n x 4 doubles each), each for its purpose:
 *   Fréchet            the largest gap along the best walk of both: one stray vertex sets the distance
 *   Fréchet, k out     the same, with up to k interior vertices of each sequence skipped
 *   DTW                the sum of gaps along the best walk: a stray vertex adds its distance once; repeats are absorbed
 *   EDR                the number of edits between them, vertices within eps of each other counting as equal: a stray
 *                      vertex costs one edit, and so does a repeat
 *   Hausdorff          the farthest any vertex of either lies from the other's vertices: order is ignored, so a
 *                      reversal or a reordering is nothing, and one stray vertex sets it */
LP_API double lp_frechet4(const double *a, size_t na, const double *b, size_t nb);
/* Sub-trajectory discrete Fréchet: min_{0 <= s <= e < nb} d_F(a, b[s..e]), setting *match_start = s and *match_end = e
 * (either pointer may be NULL; ties prefer earliest end, then latest start, for the tightest container window). */
LP_API double lp_frechet4_sub(const double *a, size_t na, const double *b, size_t nb, size_t *match_start, size_t *match_end);
LP_API double lp_frechet4_outliers(const double *a, size_t na, const double *b, size_t nb, unsigned k);
LP_API double lp_dtw4(const double *a, size_t na, const double *b, size_t nb, size_t *steps);   /* steps: the walk's length */
LP_API size_t lp_edr4(const double *a, size_t na, const double *b, size_t nb, double eps);
LP_API double lp_hausdorff4(const double *a, size_t na, const double *b, size_t nb);
/* Unified 4D trajectory distance dispatcher across all canonical shape measures.
 * param: k for FRECHET_OUTLIERS, eps for EDR, unused otherwise.
 * match_start / match_end: matched window for FRECHET_SUB (or [0, steps] for DTW); either may be NULL. */
typedef enum {
    LP_CURVE_FRECHET          = 0,
    LP_CURVE_FRECHET_SUB      = 1,
    LP_CURVE_FRECHET_OUTLIERS = 2,
    LP_CURVE_DTW              = 3,
    LP_CURVE_EDR              = 4,
    LP_CURVE_HAUSDORFF        = 5
} lp_curve_mode;
LP_API double lp_curve_distance4(lp_curve_mode mode, double param, const double *a, size_t na,
                                 const double *b, size_t nb, size_t *match_start, size_t *match_end);
/* Exact centroid of points whose coordinates are fixed-point values m / 2^53; false if any is not. */
LP_API bool lp_centroid4_exact(const double *points, size_t n, double out[4]);

/* ---------------------------------------------------------------- S^3: directions as unit 4-vectors
 * Points on S^3, not rotations: p and -p are different points (opposite), never identified, except by
 * lp_eigen_centroid4. Dot products and squared lengths are summed ((x + y) + z) + m, as lp_distance4 sums.
 *
 * The angle between the directions of a and b, in radians in [0, pi]: each divided by its length, then
 * 2 asin(min(chord / 2, 1)). Laplace-postgres's <=>, bit for bit. A zero vector has no direction: NaN. */
LP_API double lp_angle4(const double a[4], const double b[4]);
/* out[i] = lp_angle4(q, pts + 4i) for i < n, bit for bit on every ISA. */
LP_API void lp_angle4_batch(const double q[4], const double *pts, size_t n, double *out);
/* For unit base and p. The log map: the tangent at base pointing along the geodesic to p, its length the angle
 * atan2(|p - (base.p) base|, base.p). Zero when p is base, and zero when p is -base (no single geodesic). */
LP_API void lp_s3_log(const double base[4], const double p[4], double out[4]);
/* The exp map, its inverse: walk |v| radians from unit base along tangent v (v orthogonal to base). The result is
 * divided by its length so repeated steps do not drift off the sphere. v = 0 gives base exactly. */
LP_API void lp_s3_exp(const double base[4], const double v[4], double out[4]);
/* Spherical interpolation along the geodesic from unit a to unit b (no short-way flip): t = 0 gives a and t = 1 gives
 * b, exactly. When b is a or -a there is no single geodesic, and the result is a. */
LP_API void lp_slerp4(const double a[4], const double b[4], double t, double out[4]);
/* The Karcher (Fréchet) mean of n unit points: the point that minimises the summed squared angles, by gradient steps
 * through lp_s3_log/lp_s3_exp from the normalised Euclidean mean. Points are visited in one canonical order
 * (numeric, component by component), so any permutation of them gives the same bits. Converged when a step is under
 * 1e-12 radians, within 128 steps; false otherwise, or for n = 0 or no memory (out then holds the last estimate). */
LP_API bool lp_karcher_mean4(const double *pts, size_t n, double out[4]);
/* Markley's average: the dominant eigenvector of sum p p^T (summed in the canonical order above), by cyclic Jacobi;
 * unit length, its first nonzero component positive. p and -p count alike. NaN for n = 0 or no memory. */
LP_API void lp_eigen_centroid4(const double *pts, size_t n, double out[4]);

/* ---------------------------------------------------------------- quantized rows */
/* The int8 dot product of a and b: the sum of a[i] * b[i] modulo 2^32, which is exact while n <= 131071. Integer
 * arithmetic, so the same value at every dispatch level (AVX-512 VNNI, AVX-VNNI, AVX-512, AVX2, scalar). */
LP_API int32_t lp_dot_i8(const int8_t *a, const int8_t *b, size_t n);
/* One query against nrows rows of n bytes, stride bytes apart: out[r] = lp_dot_i8(q, rows + r * stride, n). */
LP_API void lp_dot_i8_batch(const int8_t *q, const int8_t *rows, size_t nrows, size_t n, size_t stride, int32_t *out);

/* ---------------------------------------------------------------- b beats c given a */
typedef struct { uint32_t row, col; float score, z; } lp_rowsig_hit;
typedef struct { uint64_t rows, candidates, above[3], rows_without; double flops; } lp_rowsig_stats;   /* above z = zmin, 4, 5 */
/* For each row a of A (m x r): scores against every row of B (n x r), scaled; the row's mean and spread over all n; and
 * the candidates above mean + zmin * sd (at most cap per row, highest first). Returns the hits written. Needs MKL. */
LP_API size_t lp_rowsig(const float *A, size_t m, const float *B, size_t n, size_t r, float scale, float zmin, uint32_t cap,
                        lp_rowsig_hit *out, size_t out_cap, lp_rowsig_stats *stats);
/* Pins MKL to one reproducible code path (CNR: AVX2, strict), the same bits on every machine; lp_rowsig calls it.
 * Anything else that calls MKL calls it first, before any MKL function. Returns false if MKL refused. Needs MKL. */
LP_API int lp_mkl_reproducible(void);
/* Exact k nearest neighbours by squared Euclidean distance, summed in double in dimension order.
 * Results are ordered by (distance, base-row index), independent of the OpenMP thread count.
 * Returns 0, -1 for invalid pointers/dimensions/size overflow, or -2 for allocation failure. Needs MKL.
 * The caller's MKL thread setting is restored before return. */
LP_API int lp_knn_exact(const float *queries, size_t nq, const float *base, size_t nb, size_t dim, size_t k,
                       uint32_t *out_idx, float *out_dist);
LP_API int lp_knn_exact_d(const double *queries, size_t nq, const double *base, size_t nb, size_t dim, size_t k,
                         uint32_t *out_idx, double *out_dist);

/* ---------------------------------------------------------------- consensus: Glicko-2 */
typedef struct { double rating, deviation, volatility; } lp_rating;

#define LP_GLICKO_SCALE      173.7178
#define LP_GLICKO_RATING     1500.0       /* the anchor, and where the unrated enter */
#define LP_GLICKO_DEVIATION  350.0        /* the unrated's deviation */
#define LP_GLICKO_VOLATILITY 0.06         /* the unrated's volatility, and every witness's */
#define LP_ATTEST_TAU        0.5          /* the system constant every attestation is played with */
#define LP_ATTEST_FLOOR      30.0         /* the least deviation a standing keeps, and a witness enters with */
static inline lp_rating lp_rating_stock(void){ lp_rating r = { LP_GLICKO_RATING, LP_GLICKO_DEVIATION, LP_GLICKO_VOLATILITY }; return r; }
/* The deviation a claim enters with when a witness of trust t brings it: the deviation that trust plays with, never
 * below the floor; the unrated's when the witness says nothing (trust 0). */
LP_API double lp_entry_deviation(double trust);

/* One rating period against n opponents (Glickman's Glicko-2, steps 1-8). tau: system constant. */
LP_API void lp_glicko2(lp_rating *r, const lp_rating *opponents, const double *scores, size_t n, double tau);
/* The trust classes (manifest/trust_classes.toml): a witness's class is the only statement of its trust, and the
 * class's prior is the trust its claims are played at. Append-only, in the manifest's order; a label the manifest
 * does not declare is no class (NULL). */
typedef struct { const char *label; double prior; } lp_trust_class;
LP_API size_t lp_trust_class_count(void);
LP_API const lp_trust_class *lp_trust_class_at(size_t i);
LP_API const lp_trust_class *lp_trust_class_named(const char *label);
/* The deviation a witness of trust |t| plays with: its weight g(phi) equals |t|. Trust 1 plays with deviation 0. */
LP_API double lp_trust_deviation(double trust);
/* One attestation as one matchup: the witness plays at rating opponent_rating with the deviation its trust gives;
 * a negative trust flips the outcome; trust 0 changes nothing. The deviation never falls below floor. */
LP_API void lp_attest(lp_rating *r, double trust, double score, double opponent_rating, double tau, double floor);
/* A witness's series of games on one claim, played once as one update (no rating period, no linearized step): games
 * games whose mean outcome is score, from a witness of trust t. Each outcome is pulled toward a draw by the witness's
 * trust, s_eff = 0.5 + |t| (score - 0.5) (a negative trust flips the outcome first), and played against the anchor
 * (LP_GLICKO_RATING, weight g = 1). The rating moves to the mode of the claim's standing (the prior) times the games,
 * found by bisection on the slope of the log posterior (concave, so it always converges), at a cost independent of
 * games; no repetition takes a claim past its witness's ceiling, the rating where E = s_eff (trust 0.9: 2011.5, trust
 * 0.2: 1570.4), and refutation mirrors affirmation about the anchor. The deviation is from the information,
 * 1 / phi'^2 = 1 / phi^2 + games E (1 - E) at the mode, but one witness alone can make a claim no more certain than the
 * witness is trusted: never below lp_series_floor(t, floor), and never above the deviation the claim had (a deviation
 * other witnesses took below that floor stays where it is). The volatility is left as it was. Trust 0 or no games
 * changes nothing. */
LP_API void lp_attest_series(lp_rating *r, double trust, uint32_t games, double score, double floor);
/* The least deviation one witness of trust t can bring a claim to: the deviation its trust plays with
 * (lp_trust_deviation), never below floor and never above the unrated's LP_GLICKO_DEVIATION (trust 0.95: 103.6,
 * 0.9: 152.6, 0.85: 195.3; trust 0.669 or less: 350, a witness that is noted and adds no certainty). */
LP_API double lp_series_floor(double trust, double floor);
/* One matchup, played as it arrives. There are no rating periods: no time passes between matchups, so a standing's
 * deviation is never widened for a period gone by; it changes only by what the matchup tells. */
LP_API void lp_matchup(lp_rating *r, const lp_rating *opponent, double score, double tau);

/* How hard a strand tugs back: the chance its claim beats the anchor (rating 1500), taken k deviations below its
 * rating, so a claim few have witnessed counts for less than its rating alone says. */
LP_API double lp_confidence(const lp_rating *r, double k);
/* The cost of crossing a claim: -ln(confidence) + per_hop. Costs add, so the cheapest chain is the one whose
 * confidences multiply to the most; per_hop prefers short chains. */
LP_API double lp_cost(const lp_rating *r, double k, double per_hop);

/* ---------------------------------------------------------------- tier 0 */
typedef struct { lp_id id; int64_t m[4]; uint64_t hilbert; uint32_t rank, pad; } lp_tier0_record;   /* 64 bytes */

/* Where tier 0 is: $LAPLACE_TIER0, or the path the library was built with. */
LP_API const char *lp_tier0_path(void);
/* Memory-map 1,114,112 ID-sorted Unicode codepoint records; NULL or "" maps lp_tier0_path().
 * Missing, malformed, unsorted and incomplete tables are rejected. Codepoint lookup is
 * lp_tier0_at() from laplace/tier0.h; a codepoint is never an offset into this file. */
LP_API const lp_tier0_record *lp_tier0_map(const char *path);
/* The codepoint with this ID, or -1: O(1), from a table built on first use. */
LP_API int64_t lp_tier0_codepoint(const lp_tier0_record *t0, const lp_id *id);
/* The fingerprint of a tier 0: BLAKE3-256 of the table. Two installs with one fingerprint give the same coordinates
 * to the same content. */
LP_API void lp_tier0_fingerprint(const lp_tier0_record *t0, uint8_t out[32]);
/* Extract the ordered 4D S^3 scalar trajectory (4 doubles per codepoint) of a UTF-8 string directly from Tier-0.
 * Writes up to cap 4D points into out (may be NULL to count); returns total codepoints, or 0 on invalid UTF-8. */
LP_API size_t lp_text_scalar_curve(const lp_tier0_record *t0, const uint8_t *utf8, size_t len, double *out, size_t cap);

/* ---------------------------------------------------------------- realization: an entity back to its text
 * One walk for every reader that turns a Merkle DAG back into bytes: the engine's reader, the extension's text and
 * labels, and every tool. The caller owns the fetch; Native owns the law. The walk is iterative (DAG height takes no
 * C stack), checks cycles on the active path (ELOOP), and allocates nothing per node beyond a workspace the caller
 * keeps across calls.
 *
 * A node is read through the caller's reader: a tier-0 codepoint never is (it is UTF-8, lp_utf8_put); any other ID is
 * known with its children in order, pending (not fetched yet: skipped, counted, so the caller fetches every pending
 * node at once and walks again), or absent (no content). A known node's children stay where the reader put them until
 * lp_realize returns.
 *
 * LP_REALIZE_TEXT, exact text: every child written out run times, in order. What a record says, its claims and the
 * voices that say them (LP_SAID_CLAIM, LP_SAID_VOICE), is no part of its content: they are left out, so a record reads
 * as its thing. Absent and pending nodes write nothing.
 * LP_REALIZE_LABELS, a display: a node whose whole surface is text is its text; a tuple, or an opaque node with
 * children, whose surface is not, is "[" its children joined by " · " "]", a run shown once with " × n"; anything else
 * (an opaque leaf, an absent node) is its ID in hex. Whether a surface is text is remembered in the workspace until
 * lp_realizer_forget, while the reader's answers stay the same. */
typedef struct { lp_id id; uint32_t run, said; } lp_realize_child;          /* said: LP_SAID_* of the vertex, 0 none */
#define LP_REALIZE_TUPLE  1u    /* things that together name one thing */
#define LP_REALIZE_OPAQUE 2u    /* a record, a file, a claim: shown by its structure, never read as a text surface */
#define LP_REALIZE_SCALAR 4u    /* every child is a codepoint: a tuple whose surface is still text */
typedef struct { const lp_realize_child *child; size_t n; uint32_t flags; } lp_realize_node;
#define LP_REALIZE_KNOWN   0
#define LP_REALIZE_PENDING 1
#define LP_REALIZE_ABSENT  2
/* One of LP_REALIZE_KNOWN (node filled), _PENDING or _ABSENT. */
typedef int (*lp_realize_reader)(void *context, const lp_id *id, lp_realize_node *node);
/* Bytes out, in order; nonzero stops the walk (a byte limit). */
typedef int (*lp_realize_sink)(void *context, const uint8_t *bytes, size_t n);
#define LP_REALIZE_TEXT   0u
#define LP_REALIZE_LABELS 1u
typedef struct lp_realizer lp_realizer;
LP_API lp_realizer *lp_realizer_new(void);
LP_API void         lp_realizer_free(lp_realizer *);
LP_API void         lp_realizer_forget(lp_realizer *);                       /* what it remembers of surfaces */
/* pending: the pending nodes met (each once per run it stands in); stopped: the sink stopped the walk; cycle: the
 * node met again on its own active path, on ELOOP. */
typedef struct { size_t pending; bool stopped; lp_id cycle; } lp_realize_result;
#define LP_SAID_SKIP_DEFAULT ((1u << LP_SAID_CLAIM) | (1u << LP_SAID_VOICE))
/* Walk root in mode, writing to sink. False with errno ELOOP on a cycle or EINVAL on bad arguments; what was written
 * before stays written. */
LP_API bool lp_realize(lp_realizer *, const lp_tier0_record *t0, const lp_id *root, uint32_t mode,
                       lp_realize_reader reader, lp_realize_sink sink, void *context, lp_realize_result *result);
/* Same walk with an explicit bitmask of LP_SAID_* vertex roles excluded from text surfaces (bit 1u << said). */
LP_API bool lp_realize_masked(lp_realizer *, const lp_tier0_record *t0, const lp_id *root, uint32_t mode,
                              uint32_t said_skip_mask, lp_realize_reader reader, lp_realize_sink sink,
                              void *context, lp_realize_result *result);

/* ---------------------------------------------------------------- the flags that go with tier 0
 * One 256-bit record per codepoint: a bit for each binary property and a field for each enumerated property of the
 * Unicode Standard, in the standard's own order, a field holding its value's place in the standard's own list. The
 * layout is a file beside the records; laplace flags (Laplace-Engine) generates both. */
typedef struct { uint8_t b[32]; } lp_flags;
typedef struct { char name[32], say[64]; uint16_t bit, width, nvalues; uint32_t first; } lp_field;   /* first: its first value in the layout's values */
typedef struct { char name[48], say[64]; } lp_value;
typedef struct { const lp_flags *flags; lp_field *field; size_t nfields; lp_value *value; size_t nvalues; } lp_layout;

/* Where the flags are: $LAPLACE_FLAGS, or tier 0's path with .flags in place of its ending. */
LP_API const char *lp_flags_path(void);
/* Memory-map the flags and read their layout (path.layout); NULL or "" maps lp_flags_path(). NULL if either is missing. */
LP_API const lp_layout *lp_flags_map(const char *path);
/* A field by the property's name, short or as it is said, by the standard's matching rule; NULL if there is none. */
LP_API const lp_field *lp_flags_field(const lp_layout *, const char *property);
/* What a codepoint's field holds: 0 or 1 for a binary property, a value's place in its list for an enumerated one. */
LP_API uint32_t lp_flags_get(const lp_layout *, uint32_t cp, const lp_field *);
/* A value's place in a field's list by its name, short or as it is said; -1 if the list does not hold it. */
LP_API int32_t lp_flags_value(const lp_layout *, const lp_field *, const char *value);
/* The standard's rule for matching names (UAX #44, LM3): case, spaces, underscores and hyphens do not count. */
LP_API bool lp_name_same(const char *a, size_t al, const char *b, size_t bl);
/* True when cp is a Unicode separator, punctuation, or control character (uses mapped UCD flags when non-NULL). */
LP_API bool lp_is_separator_cp(const lp_layout *flags, uint32_t cp);
/* True when utf8[0..len) is valid non-empty UTF-8 containing at least one word-bearing (Letter/Number/Mark) codepoint. */
LP_API bool lp_flags_is_word(const lp_layout *flags, const char *utf8, size_t len);

/* ---------------------------------------------------------------- the highway: the types, as a perf-cache
 * What a curated resource says in its enumerations is a type, not content (Semantics: Claims). Each list of types is
 * the resource's own, in the order it writes it: UD's parts of speech and relations, WordNet's lexicographer files,
 * CILI's concepts, VerbNet's classes, FrameNet's frames, PropBank's rolesets, and so on. A type's record is the ID
 * and real coordinate of its identifier text (NOUN, i46360), never a prose definition, in the
 * form of a tier-0 record with its slot as the rank; and the mappings the highway sources draw between lists are
 * edges, pairs of slots. laplace highway (Laplace-Engine) generates highway.bin and its layout beside it. */
typedef struct { char name[32], say[64]; uint32_t first, count; } lp_list;          /* first: its first record; count: how many */
typedef struct { uint32_t from, to; } lp_edge;
typedef struct { char a[32], b[32]; uint32_t first, count; } lp_edges;              /* edges from list a to list b, sorted by from */
typedef struct { char name[32], group[16], carrier[16]; uint16_t width; const lp_list *list;
                 uint16_t offset; bool flags; } lp_bank;
typedef struct { const lp_tier0_record *rec; size_t nrec; lp_list *list; size_t nlists; const lp_edge *edge; size_t nedges; lp_edges *edges; size_t nedgelists;
                 lp_bank *bank; size_t nbanks; lp_idindex *by_id; char path[4096]; lp_strmap *keys; } lp_highway;
/* manifest/banks.tsv assigns disjoint fields in one 64-bit carrier. Flag banks (kind, upos) store one
 * true/false bit per slot (OR-combinable, GIN-indexed); closed enums encode slot+1, reserving zero for absence. */
#define LP_KIND_CLAIM    0
#define LP_KIND_RECORD   1
#define LP_KIND_TUPLE    2
#define LP_KIND_FILE     3
#define LP_MASK_BITS     64
#define LP_MASK256_BITS  256
#define LP_MASK256_WORDS 4
typedef struct { uint64_t w[LP_MASK256_WORDS]; } lp_mask256;
/* Where the highway is: $LAPLACE_HIGHWAY, or tier 0's path with .highway in place of its ending. */
LP_API const char *lp_highway_path(void);
/* Memory-map the highway and read its layout (path.layout); NULL or "" maps lp_highway_path(). NULL if either is missing. */
LP_API const lp_highway *lp_highway_map(const char *path);
/* A list by its name, short or as it is said; NULL if there is none. */
LP_API const lp_list *lp_highway_list(const lp_highway *, const char *name);
/* The record of a slot of a list: its content's ID, coordinate and Hilbert value; NULL past the list's end. */
LP_API const lp_tier0_record *lp_highway_at(const lp_highway *, const lp_list *, uint32_t slot);
/* The slot in a list whose content has this ID, or -1: O(1), from a table built on first use. */
LP_API int64_t lp_highway_slot(const lp_highway *, const lp_list *, const lp_id *id);
/* The slots of list b that a slot of list a maps to: a pointer into the edges and how many; 0 when none. */
LP_API size_t lp_highway_edges(const lp_highway *, const char *a, uint32_t slot, const char *b, const lp_edge **out);
/* The fingerprint of a highway: BLAKE3-256 of its records and edges. */
LP_API void lp_highway_fingerprint(const lp_highway *, uint8_t out[32]);
/* A bank by its name; NULL if there is none. */
LP_API const lp_bank *lp_highway_bank(const lp_highway *, const char *name);
/* The bank a type is a value of, by its content's ID, and its frozen slot; NULL when the ID is no type
 * or its list is no bank. O(1). */
LP_API const lp_bank *lp_highway_bank_of(const lp_highway *, const lp_id *id, int32_t *bit);
/* The slot of a list a source's own key points at (CILI's i46360, PropBank's abandon.01, a VerbNet class number):
 * from the keys beside the highway (path.keys: list, key, slot), read once; -1 when none. Keys are how a resource
 * points at its types, resolved here and recorded nowhere. */
LP_API int64_t lp_highway_key(const lp_highway *, const lp_list *, const char *key);

/* ---------------------------------------------------------------- composition */
/* An entity as it is composed: its ID, its real coordinate, and its tier. */
/* said, outcome, position, spare: what it is within the path it is put in (LP_SAID_*), and, a claim, how its record said
 * it (lp_m_full): metadata of its vertex there, never part of its ID. Zero is none. */
typedef struct { lp_id id; lp_coord c; uint8_t tier; uint8_t said; uint8_t outcome; uint32_t position, spare; } lp_ref;

/* M of a path's vertex is that vertex's metadata, as bits: a double holds 53 of them exactly (Storage: Physicality).
 * The low 30 are how many times the vertex is repeated. The 3 above them say what the vertex is within the path it is
 * put in: a claim, said by the record the path is; a record, holding the claims it says (or a claim said alone, its
 * own record); a tuple, things that together name one thing; the metadata of what the path is (a file's, beside its
 * content); a part of a content tree that holds records below it (a block of them, a file's content), so a walk down
 * from a trunk to what its records assert never descends into content that asserts nothing; or who in a record says
 * the claim after it. */
#define LP_SAID_CLAIM  1u
#define LP_SAID_RECORD 2u
#define LP_SAID_TUPLE  3u      /* the vertex is a path of things that together name one thing: not text, and not a claim */
#define LP_SAID_METADATA 4u    /* the vertex is the metadata of what the path is: a file's, beside its content */
#define LP_SAID_HOLDS  5u      /* the vertex is a part of a content tree with records below it */
#define LP_SAID_VOICE  6u      /* the vertex is who, within a record, says the claim right after it (a speaker, an annotator): content of the record */
#define LP_M_RUN_BITS  30
#define LP_M_SAID_BITS 3
#define LP_M_SAID_MASK ((1ull << LP_M_SAID_BITS) - 1)
static inline uint64_t lp_m_bits(double m){ return m >= 1 && m < 0x1p64 ? (uint64_t)m : 1ull; }
static inline uint32_t lp_m_run(double m){ uint32_t r = (uint32_t)(lp_m_bits(m) & ((1ull << LP_M_RUN_BITS) - 1)); return r ? r : 1u; }
static inline uint32_t lp_m_said(double m){ return (uint32_t)((lp_m_bits(m) >> LP_M_RUN_BITS) & LP_M_SAID_MASK); }
/* M as it is written for a vertex repeated run times that is said to be what said names. */
static inline double lp_m_of(uint32_t run, uint32_t said){ return (double)(((uint64_t)(said & LP_M_SAID_MASK) << LP_M_RUN_BITS) | (run ? run : 1u)); }

/* Provenance by containment (Semantics: Attestations, Witnesses and Outcomes): a record is a path over the claims it
 * asserts, each a vertex whose run is how many times the record says it, and whose M says, above what it is said to be,
 * how the record said it:
 *   outcome   2 bits: a win (0, an affirmation, and every vertex that is no claim), a draw, a loss, or a score,
 *             which the vertex's spare bits carry (LP_SPARE_SCORE)
 *   position  18 bits: its place among the claims its record says together, as the source gave them; 0 none
 * Neither is part of any ID: the same claim said by another record, or otherwise, is the same entity. */
#define LP_M_OUTCOME_SHIFT  33
#define LP_M_OUTCOME_BITS   2
#define LP_M_POSITION_SHIFT 35
#define LP_M_POSITION_BITS  18
#define LP_M_POSITION_MAX   ((1u << LP_M_POSITION_BITS) - 1)
#define LP_OUTCOME_WIN   0u
#define LP_OUTCOME_DRAW  1u
#define LP_OUTCOME_LOSS  2u
#define LP_OUTCOME_SCORE 3u
#define LP_SPARE_SCORE   1u    /* the spare bits' tag for a score: the payload is the score times 2^24, the score in (0, 1) */
#define LP_SCORE_ONE     (1u << 24)
static inline uint32_t lp_m_outcome(double m){ return (uint32_t)((lp_m_bits(m) >> LP_M_OUTCOME_SHIFT) & ((1u << LP_M_OUTCOME_BITS) - 1)); }
static inline uint32_t lp_m_position(double m){ return (uint32_t)((lp_m_bits(m) >> LP_M_POSITION_SHIFT) & LP_M_POSITION_MAX); }
/* M with all of it: a position past what 18 bits hold is written as the most they hold. */
static inline uint64_t lp_m_full(uint32_t run, uint32_t said, uint32_t outcome, uint32_t position){
    return ((uint64_t)(position > LP_M_POSITION_MAX ? LP_M_POSITION_MAX : position) << LP_M_POSITION_SHIFT)
         | ((uint64_t)(outcome & ((1u << LP_M_OUTCOME_BITS) - 1)) << LP_M_OUTCOME_SHIFT)
         | ((uint64_t)(said & LP_M_SAID_MASK) << LP_M_RUN_BITS) | (run ? run : 1u);
}
/* A score in [0, 1] (a loss at 0, a draw at 1/2, a win at 1) as the outcome it is written with, and the spare bits that
 * carry it when it is none of the three: the score times 2^24, to the nearest (exact for every float at or above 1/2). */
static inline uint32_t lp_outcome_of(double score, uint32_t *spare){
    *spare = 0;
    if (!(score < 1.0)) return LP_OUTCOME_WIN;
    if (score == 0.5) return LP_OUTCOME_DRAW;
    if (!(score > 0.0)) return LP_OUTCOME_LOSS;
    uint32_t p = (uint32_t)(score * (double)LP_SCORE_ONE + 0.5); if (p >= LP_SCORE_ONE) p = LP_SCORE_ONE - 1; if (!p) p = 1;
    *spare = lp_spare_of(LP_SPARE_SCORE, p); return LP_OUTCOME_SCORE;
}
/* The score an outcome and its spare bits say. */
static inline double lp_outcome_score(uint32_t outcome, uint32_t spare){
    if (outcome == LP_OUTCOME_WIN) return 1.0;
    if (outcome == LP_OUTCOME_DRAW) return 0.5;
    if (outcome == LP_OUTCOME_LOSS) return 0.0;
    return lp_spare_tag(spare) == LP_SPARE_SCORE ? (double)lp_spare_payload(spare) / (double)LP_SCORE_ONE : 1.0;
}
/* A score as the outcome would carry it: what a record's vertex says, read back. */
static inline double lp_score_carried(double score){ uint32_t sp, o = lp_outcome_of(score, &sp); return lp_outcome_score(o, sp); }

LP_API lp_ref lp_ref_atom(const lp_tier0_record *t0, uint32_t cp);
/* The composition of n children in order: its ID from theirs, its coordinate the exact average of theirs. One child
 * is that child. */
LP_API lp_ref lp_ref_compose(const lp_ref *children, size_t n, uint8_t tier);
/* Compose ordered run-length children without expanding their references.
 * Positive runs weight both the repeated ID bytes and the exact centroid.
 * The result equals ordinary composition of the expanded sequence, including
 * single-child collapse. False clears out for invalid pointers, zero runs or
 * an overflowing logical byte count. Empty input is valid; out may alias a child. */
LP_API bool lp_ref_compose_runs(const lp_ref *children, const uint64_t *runs,
                               size_t n, uint8_t tier, lp_ref *out);
/* The tier a composition of these children takes at the least: one above the highest of them. */
static inline uint8_t lp_tier_above(const lp_ref *r, size_t n){ uint8_t t = 0; for (size_t i = 0; i < n; i++) if (r[i].tier > t) t = r[i].tier; return (uint8_t)(t < 255 ? t + 1 : 255); }
/* UTF-8 taken as one composition of its codepoints, with no tier between (lp_id_codepoints_utf8's ID): its ID and
 * coordinate from tier 0, its tier one above them; one codepoint is that codepoint. ok is false on invalid UTF-8 or an
 * empty string. */
LP_API lp_ref lp_ref_codepoints(const lp_tier0_record *t0, const uint8_t *s, size_t n, bool *ok);

/* What receives every composition as it is made, and returns it (a table that records it, or nothing at all).
 * NULL composes without recording. */
typedef lp_ref (*lp_compose_fn)(void *sink, const lp_ref *children, uint32_t n, uint8_t tier);

/* Repeats within a composition, factored from the content alone (Storage: Compositions, Repeats). A block of two or
 * more constituents repeated adjacently becomes one entity, composed through compose/sink at one tier above its
 * highest constituent, and stands in the sequence once per repeat (the path writer makes the run); leftmost, the
 * shortest period, recursive, so the same content always factors the same way. A repeated single constituent is a run already and is
 * left as it is. out holds at most n; the count written is returned. */
LP_API size_t lp_factor(const lp_ref *children, size_t n, lp_ref *out, lp_compose_fn compose, void *sink);

/* ---------------------------------------------------------------- text (liblaplace_text; needs ICU)
 * UAX #29: codepoint -> grapheme -> word segment -> sentence -> paragraph -> text. These are roles, not tiers: a node's tier is
 * its height (1 + its highest constituent's, a single constituent being that constituent), so [H,e,l,l,o] is tier 1 as
 * a word and as a sentence of one word. Nothing is dropped:
 * whitespace and punctuation are constituents like everything else, so the text recomposes byte for byte. A single line
 * break inside a paragraph is read as a space for segmentation only; what is recorded is the original. One lp_text
 * per thread. */
typedef struct lp_text lp_text;
LP_API lp_text *lp_text_new(const lp_tier0_record *t0);
LP_API void     lp_text_free(lp_text *);
/* Canonical UAX #29 tree identity, using the same decomposer as the Engine recording callback. Context belongs
 * to the calling thread. Empty or noncanonical generalized UTF-8 is rejected before decomposition. */
LP_API bool lp_text_id(lp_text *context, const char *utf8, size_t len, lp_id *out);
LP_API lp_ref   lp_text_decompose(lp_text *, const uint8_t *s, size_t n, lp_compose_fn compose, void *sink);
/* Visit the decomposer's actual word segments in source order, including
 * punctuation and whitespace. Input must be valid nonempty UTF-8, as for
 * lp_text_decompose. The callback must not reuse this same context. */
typedef void (*lp_text_segment_fn)(void *sink, size_t offset, size_t length, const lp_ref *value);
/* Exclusive UTF-8 sentence ends of the last decomposition, including
 * trailing separators as assigned by ICU. Returns the full count even
 * when capacity is smaller. Read before reusing the text context. */
LP_API size_t lp_text_sentence_ends(const lp_text *, size_t *ends, size_t capacity);
LP_API lp_ref lp_text_segments(lp_text *, const uint8_t *s, size_t n, lp_text_segment_fn, void *sink);
/* All segment handles and original UTF-8 byte spans, with the canonical
 * trunk from the same pass. NULL output with zero capacity measures.
 * A short buffer returns false (ERANGE) and reports the required count. */
typedef struct { lp_id id; uint32_t offset, length; } lp_text_span;
LP_API bool lp_text_segment_batch(lp_text *context, const uint8_t *utf8, size_t len,
                                  lp_text_span *out, size_t capacity, size_t *count, lp_id *root);
/* Iterate exact code-key byte ranges in source order. Start with end=0.
 * Returns 1 for [begin,end), 0 at exhaustion and -1 for invalid input. */
LP_API int lp_text_next_code_span(const uint8_t *s, size_t n, size_t *begin, size_t *end);
/* Whole source identifiers, including connectors. Each key is the ordinary
 * text trunk of the exact source span. Symbol-only queries retain segments. */
LP_API bool lp_text_code_keys(lp_text *, const uint8_t *s, size_t n, lp_text_segment_fn, void *sink);
/* Record compositions and visit their word segments in the same decomposition.
 * A tier is Merkle DAG height (1 + max(child.tier)), not a lexical category;
 * singleton levels reuse their child without wrapper nodes. Consumers must use
 * these actual segment boundaries rather than infer word occurrences from tier. */
LP_API lp_ref lp_text_decompose_segments(lp_text *, const uint8_t *s, size_t n,
    lp_compose_fn, void *compose_sink, lp_text_segment_fn, void *segment_sink);
/* The same, also giving the trunk's own constituents in order, repeats included (at most cap are written; the count
 * is returned in *nparts). A trunk that is one codepoint has itself as its only part. */
LP_API lp_ref   lp_text_parts(lp_text *, const uint8_t *s, size_t n, lp_ref *parts, size_t cap, size_t *nparts);

/* ---------------------------------------------------------------- the pull: search over rated claims
 * The open set of a best-first search (Dijkstra, A*): entities by ID, each with the cost of the cheapest chain found
 * to it, the estimate that orders it, and the entity and claim it was reached through. */
typedef struct lp_frontier lp_frontier;
typedef struct { lp_id id, from, claim; double cost, order; uint32_t hops; bool closed; } lp_reached;

LP_API lp_frontier *lp_frontier_new(void);
LP_API void         lp_frontier_free(lp_frontier *);
/* Reach id at this cost through claim from `from`; estimate is the remaining cost's lower bound (0 for Dijkstra).
 * Reopen on lower cost, or on equal cost with fewer hops. Returns true when queued. */
LP_API bool lp_frontier_reach(lp_frontier *, const lp_id *id, const lp_id *from, const lp_id *claim, double cost,
                              double estimate, uint32_t hops);
/* Pop the least open entry, or NULL if empty. A later relaxation may reopen it. */
LP_API const lp_reached *lp_frontier_next(lp_frontier *);
/* The least order among open entities, or infinity when none is open. */
LP_API double lp_frontier_least(lp_frontier *);
LP_API const lp_reached *lp_frontier_find(const lp_frontier *, const lp_id *id);
LP_API size_t lp_frontier_count(const lp_frontier *);

/* Universal compositional decimal scalars: identical Merkle structure to UAX #29 without ICU. */
typedef struct lp_scalars lp_scalars;
LP_API size_t lp_decimal_u64(uint64_t v, char *out, size_t cap);
LP_API size_t lp_decimal_i64(int64_t v, char *out, size_t cap);
LP_API size_t lp_decimal_u32(uint32_t v, char *out, size_t cap);
LP_API size_t lp_decimal_i32(int32_t v, char *out, size_t cap);
LP_API lp_ref lp_ref_u64(const lp_tier0_record *t0, uint64_t v, lp_compose_fn compose, void *sink);
LP_API lp_ref lp_ref_i64(const lp_tier0_record *t0, int64_t v, lp_compose_fn compose, void *sink);
LP_API bool   lp_id_u64(const lp_tier0_record *t0, uint64_t v, lp_id *out);
LP_API bool   lp_id_i64(const lp_tier0_record *t0, int64_t v, lp_id *out);
LP_API lp_scalars *lp_scalars_of(const lp_tier0_record *t0, lp_compose_fn compose, void *sink);
LP_API void   lp_scalars_free(lp_scalars *s);
LP_API lp_ref lp_scalar_u8(const lp_scalars *s, uint8_t v);
LP_API lp_ref lp_scalar_u16(const lp_scalars *s, uint16_t v);
LP_API lp_ref lp_scalar_i16(const lp_scalars *s, int16_t v);

#ifdef __cplusplus
}
#endif
#endif

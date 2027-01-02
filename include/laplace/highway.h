#ifndef LAPLACE_HIGHWAY_H
#define LAPLACE_HIGHWAY_H
#include "laplace.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef uint64_t lp_mask;
#define LP_HIGHWAY_RETIRED UINT32_MAX

/* Carrier classes declared in manifest/banks.tsv (bitmask for carrier-checked mask operations). */
typedef enum {
    LP_CARRIER_NONE        = 0u,
    LP_CARRIER_ROW         = 1u << 0, /* kind (shared row-role bits on entity/physicality word 0) */
    LP_CARRIER_ENTITY      = 1u << 1, /* upos, lexfile, wnframe (entity.mask only) */
    LP_CARRIER_PHYSICALITY = 1u << 2, /* chess_*, math_* (physicality.mask words 1..3) */
    LP_CARRIER_OCCURRENCE  = 1u << 3  /* deprel, vnrole (occurrence/vertex metadata, never row masks) */
} lp_carrier;

LP_API uint32_t lp_bank_carrier(const lp_bank *bank);

/* Modular Highway domain shards:
 *   CORE    (bit 0): Frozen mask banks (kind, upos, deprel, lexfile, vnrole, wnframe) + ISO 639 language
 *                    + part-of-speech tagsets crosswalked to upos (brown, ptb, wordnet-pos, webster-pos)
 *   WORDNET (bit 1): CILI concepts (ili), WordNet synsets (Synset), and sentence templates (wnsentence)
 *   FRAMES  (bit 2): PropBank (pbroleset), VerbNet (vnclass), FrameNet (fnframe, fnfe, fnlu), VerbAtlas (vaframe) */
typedef enum {
    LP_HIGHWAY_SHARD_CORE    = 0,
    LP_HIGHWAY_SHARD_WORDNET = 1,
    LP_HIGHWAY_SHARD_FRAMES  = 2,
    LP_HIGHWAY_SHARD_COUNT   = 3
} lp_highway_shard;

enum {
    LP_HIGHWAY_BRANCH_CORE    = 1u << LP_HIGHWAY_SHARD_CORE,
    LP_HIGHWAY_BRANCH_WORDNET = (1u << LP_HIGHWAY_SHARD_CORE) | (1u << LP_HIGHWAY_SHARD_WORDNET),
    LP_HIGHWAY_BRANCH_FRAMES  = (1u << LP_HIGHWAY_SHARD_CORE) | (1u << LP_HIGHWAY_SHARD_FRAMES),
    LP_HIGHWAY_BRANCH_ALL     = (1u << LP_HIGHWAY_SHARD_COUNT) - 1u
};

LP_API lp_highway_shard lp_highway_list_shard(const char *list_name);
LP_API uint32_t lp_highway_parse_branches(const char *spec);
LP_API const lp_highway *lp_highway_map_branches(const char *path, uint32_t branches);
LP_API uint32_t lp_highway_active_branches(const lp_highway *highway);

/* Canonical semantic & structural authority strata across governed highway lists:
 *   INTERLINGUAL (1): CILI `ili` + ISO 639 `language` — universal cross-lingual / standards spine
 *   FRAME        (2): `pbroleset`, `vnclass`, `fnframe`, `vaframe`, `fnfe`, `fnlu` — predicate-argument event/role spine
 *   SYNSET       (3): `Synset` — language-specific lexicalized concept spine
 *   LEXICAL_BANK (4): `upos`, `lexfile`, `wnframe`, `math_*`, `chess_*` — intrinsic entity/domain feature banks
 *   SYNTAX_ROLE  (5): `deprel`, `vnrole` — occurrence/clause binding operators (internal banks)
 *   LEGACY_TAG   (6): `brown`, `ptb`, `wordnet-pos`, `webster-pos`, `wnsentence`, `kind` — crosswalk-only / template lists */
typedef enum {
    LP_STRATUM_UNCLASSIFIED = 0,
    LP_STRATUM_INTERLINGUAL = 1,
    LP_STRATUM_FRAME        = 2,
    LP_STRATUM_SYNSET       = 3,
    LP_STRATUM_LEXICAL_BANK = 4,
    LP_STRATUM_SYNTAX_ROLE  = 5,
    LP_STRATUM_LEGACY_TAG   = 6
} lp_highway_stratum;

LP_API int32_t lp_highway_list_stratum(const char *list_name);
LP_API int32_t lp_highway_id_stratum(const lp_highway *highway, const lp_id *id);
LP_API double  lp_highway_stratum_weight(int32_t stratum);

/* Versioned, checksummed, single-file cache. All descriptors, textual lookup
 * keys, identifier bytes and crosswalk edges travel with the mapped records.
 * layout/keys are tab-separated descriptor rows, parsed only at map time.
 * A key is list, source key, local slot. A cross-list reference is source
 * namespace, source key, target list, target slot; it names the existing target
 * record without adding slots or changing content identity. A namespace/key
 * may name multiple targets; all are retained. Such rows select envelope
 * version 3; version 2 files remain readable. Earlier version 3 readers reject
 * multiple distinct targets rather than selecting one.
 * identifiers contains nrec entries: a little-endian uint32 part count followed
 * by that many nonempty NUL-terminated UTF-8 text components. One component is
 * an identifier string; multiple components compose an ordered identifier
 * tuple (a FrameNet frame and FE/LU name). Zero parts denotes a retired slot.
 * The caller publishes the completed file atomically. No side files are used. */
LP_API bool lp_highway_write(const char *path,
    const lp_tier0_record *records, size_t nrec, const lp_edge *edges, size_t nedges,
    const char *layout, size_t layout_bytes, const char *keys, size_t key_bytes,
    const char *identifiers, size_t identifier_bytes);
/* Display text, owned by the mapping; NULL outside the list. A tuple's display
 * is not its decomposition: use its ordered components below for identity. */
LP_API const char *lp_highway_identifier(const lp_highway *, const lp_list *, uint32_t slot);
/* Ordered identifier components, owned by the mapping. Decompose each with
 * Tier-0, then compose the resulting refs when the count exceeds one. */
LP_API size_t lp_highway_identifier_parts(const lp_highway *, const lp_list *, uint32_t slot, const char *const **parts);
/* The same canonical components, resolved by content ID through the mapped
 * index. No namespace guess, list scan, allocation or database lookup. */
LP_API size_t lp_highway_identifier_parts_for_id(const lp_highway *, const lp_id *, const char *const **parts);
/* Resolve the canonical form from mapped identifier components with Native's
 * shared decomposer. Verify ID and fixed-point coordinates against the mapped
 * record. Tier comes from the current modality rules; record.pad remains the
 * selected artifact's metadata. Optional sink records the same composition
 * tree. Parts follow lp_text_parts' bounded-output/count contract. No database. */
LP_API bool lp_highway_decompose(const lp_highway *, lp_text *, const lp_id *,
    lp_compose_fn, void *sink, lp_ref *root, lp_ref *parts, size_t cap, size_t *nparts);

/* Membership in any list, through the cache's map-time ID index. No lookup
 * allocation, name scan, coordinate computation or database call. */
LP_API bool lp_highway_contains(const lp_highway *highway, const lp_id *id);
/* Canonical coordinates and tier for any active identifier or cached closure
 * entity. The immutable mapping owns the record; NULL means absent. */
LP_API const lp_tier0_record *lp_highway_find(const lp_highway *highway, const lp_id *id);
/* Resolve a source's key, including release-specific pointer namespaces. The
 * mapping owns the existing target record; no composition or allocation is
 * performed. A namespace need not be a mask list. NULL means absent or
 * ambiguous: a singular lookup never selects one of several targets. */
LP_API const lp_tier0_record *lp_highway_resolve(const lp_highway *, const char *source_namespace, const char *key);
/* Enumerate every distinct canonical target without lookup allocation. Start
 * cursor at zero and keep it for this namespace/key until NULL is returned.
 * The mapping owns the records. No target is ranked or merged with another. */
LP_API const lp_tier0_record *lp_highway_resolve_next(const lp_highway *, const char *source_namespace, const char *key, uint32_t *cursor);

/* Field bits in the one 64-bit carrier; zero for an invalid descriptor. */
LP_API lp_mask lp_mask_field(const lp_bank *bank);
/* Set an enum's slot, or add a row-role flag. Invalid slots leave the mask unchanged. */
LP_API bool lp_mask_put(lp_mask *mask, const lp_bank *bank, uint32_t slot);
LP_API bool lp_mask_has(lp_mask mask, const lp_bank *bank, uint32_t slot);
/* The enum slot, or the only set flag. -1 means absent/invalid, -2 means multiple flags. */
LP_API int64_t lp_mask_get(lp_mask mask, const lp_bank *bank);
LP_API bool lp_mask_clear(lp_mask *mask, const lp_bank *bank);
/* Merge two carriers, rejecting conflicting enum values and unknown/reserved bits.
 * Flags are unioned. Failure leaves out unchanged. */
LP_API bool lp_mask_merge(const lp_highway *highway, lp_mask a, lp_mask b, lp_mask *out);
LP_API bool lp_mask_merge_carrier(const lp_highway *highway, uint32_t allowed_carriers, lp_mask a, lp_mask b, lp_mask *out);
LP_API bool lp_mask_put_carrier(lp_mask *mask, const lp_bank *bank, uint32_t slot, uint32_t allowed_carriers);
/* Add the frozen slot identified by id, without allocating or minting an entity.
 * A different enum value already present is a conflict and leaves mask unchanged. */
LP_API bool lp_mask_add_id(const lp_highway *highway, lp_mask *mask, const lp_id *id);

/* Fixed-width 256-bit inline multi-bank carrier (4 x uint64_t, 32 bytes, zero arrays).
 * Word 0 (bits 0..63) is identical to lp_mask; Words 1..3 (bits 64..255) hold governed
 * structural form banks (each bank stays strictly inside one 64-bit word). */
LP_API uint32_t lp_bank_word(const lp_bank *bank);
LP_API uint64_t lp_bank_word_field(const lp_bank *bank);
LP_API void     lp_mask256_zero(lp_mask256 *out);
LP_API void     lp_mask256_from64(lp_mask m, lp_mask256 *out);
LP_API uint64_t lp_mask256_word(const lp_mask256 *mask, uint32_t word);
LP_API bool     lp_mask256_has_bit(const lp_mask256 *mask, uint32_t bit);
LP_API bool     lp_mask256_set_bit(lp_mask256 *mask, uint32_t bit);
LP_API void     lp_mask256_and(const lp_mask256 *a, const lp_mask256 *b, lp_mask256 *out);
LP_API void     lp_mask256_or(const lp_mask256 *a, const lp_mask256 *b, lp_mask256 *out);
LP_API void     lp_mask256_andnot(const lp_mask256 *a, const lp_mask256 *b, lp_mask256 *out);
LP_API bool     lp_mask256_intersects(const lp_mask256 *a, const lp_mask256 *b);
LP_API bool     lp_mask256_contains_all(const lp_mask256 *mask, const lp_mask256 *required);
LP_API uint32_t lp_mask256_popcount(const lp_mask256 *mask);
LP_API bool     lp_mask256_put(lp_mask256 *mask, const lp_bank *bank, uint32_t slot);
LP_API bool     lp_mask256_put_carrier(lp_mask256 *mask, const lp_bank *bank, uint32_t slot, uint32_t allowed_carriers);
LP_API bool     lp_mask256_has(const lp_mask256 *mask, const lp_bank *bank, uint32_t slot);
LP_API int64_t  lp_mask256_get(const lp_mask256 *mask, const lp_bank *bank);
LP_API bool     lp_mask256_clear(lp_mask256 *mask, const lp_bank *bank);
LP_API bool     lp_mask256_merge(const lp_highway *highway, const lp_mask256 *a, const lp_mask256 *b, lp_mask256 *out);
LP_API bool     lp_mask256_merge_carrier(const lp_highway *highway, uint32_t allowed_carriers, const lp_mask256 *a, const lp_mask256 *b, lp_mask256 *out);
LP_API bool     lp_mask256_add_id(const lp_highway *highway, lp_mask256 *mask, const lp_id *id);

#ifdef __cplusplus
}
#endif
#endif

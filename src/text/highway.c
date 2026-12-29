/* A single immutable mapping owns records, identifiers, banks, keys and edges. */
#include "laplace/laplace.h"
#include "laplace/highway.h"
#include "internal.h"
#include "blake3.h"
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *lp_highway_path(void){ static _Thread_local char path[4096]; return lp_tier0_sibling("LAPLACE_HIGHWAY", ".highway", path, sizeof path); }

lp_highway_shard lp_highway_list_shard(const char *list_name){
    if (!list_name || !*list_name) return LP_HIGHWAY_SHARD_CORE;
    if (!strcmp(list_name, "kind") || !strcmp(list_name, "upos") || !strcmp(list_name, "deprel")
        || !strcmp(list_name, "lexfile") || !strcmp(list_name, "vnrole") || !strcmp(list_name, "wnframe")
        || !strcmp(list_name, "language") || !strcmp(list_name, "brown") || !strcmp(list_name, "ptb")
        || !strcmp(list_name, "wordnet-pos") || !strcmp(list_name, "webster-pos")
        || !strcmp(list_name, "chess_phase") || !strcmp(list_name, "chess_state")
        || !strcmp(list_name, "chess_white") || !strcmp(list_name, "chess_black")
        || !strcmp(list_name, "chess_variant") || !strcmp(list_name, "chess_termination")
        || !strcmp(list_name, "chess_speed") || !strcmp(list_name, "chess_strength")
        || !strcmp(list_name, "chess_game")
        || !strcmp(list_name, "math_class") || !strcmp(list_name, "math_kind")
        || !strcmp(list_name, "math_form") || !strcmp(list_name, "math_domain")
        || !strcmp(list_name, "math_proof"))
        return LP_HIGHWAY_SHARD_CORE;
    if (!strcmp(list_name, "ili") || !strcmp(list_name, "Synset") || !strcmp(list_name, "wnsentence"))
        return LP_HIGHWAY_SHARD_WORDNET;
    return LP_HIGHWAY_SHARD_FRAMES;
}

int32_t lp_highway_list_stratum(const char *list_name){
    if (!list_name || !*list_name) return LP_STRATUM_UNCLASSIFIED;
    if (!strcmp(list_name, "ili") || !strcmp(list_name, "language"))
        return LP_STRATUM_INTERLINGUAL;
    if (!strcmp(list_name, "pbroleset") || !strcmp(list_name, "vnclass")
        || !strcmp(list_name, "fnframe") || !strcmp(list_name, "vaframe")
        || !strcmp(list_name, "fnfe") || !strcmp(list_name, "fnlu"))
        return LP_STRATUM_FRAME;
    if (!strcmp(list_name, "Synset"))
        return LP_STRATUM_SYNSET;
    if (!strcmp(list_name, "deprel") || !strcmp(list_name, "vnrole"))
        return LP_STRATUM_SYNTAX_ROLE;
    if (!strcmp(list_name, "brown") || !strcmp(list_name, "ptb")
        || !strcmp(list_name, "wordnet-pos") || !strcmp(list_name, "webster-pos")
        || !strcmp(list_name, "wnsentence") || !strcmp(list_name, "kind"))
        return LP_STRATUM_LEGACY_TAG;
    if (!strcmp(list_name, "upos") || !strcmp(list_name, "lexfile") || !strcmp(list_name, "wnframe")
        || !strncmp(list_name, "math_", 5) || !strncmp(list_name, "chess_", 6))
        return LP_STRATUM_LEXICAL_BANK;
    return LP_STRATUM_UNCLASSIFIED;
}

double lp_highway_stratum_weight(int32_t stratum){
    switch (stratum) {
        case LP_STRATUM_INTERLINGUAL: return 1.00;
        case LP_STRATUM_FRAME:        return 0.96;
        case LP_STRATUM_SYNSET:       return 0.93;
        case LP_STRATUM_LEXICAL_BANK: return 0.88;
        case LP_STRATUM_SYNTAX_ROLE:  return 0.25;
        case LP_STRATUM_LEGACY_TAG:   return 0.15;
        default:                      return 0.85;
    }
}

static bool hw_token_eq(const char *s, size_t n, const char *lit){
    size_t m = strlen(lit);
    if (n != m) return false;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        if (c != lit[i]) return false;
    }
    return true;
}

uint32_t lp_highway_parse_branches(const char *spec){
    if (!spec) return LP_HIGHWAY_BRANCH_ALL;
    while (*spec == ' ' || *spec == '\t') spec++;
    if (!*spec) return LP_HIGHWAY_BRANCH_ALL;
    uint32_t mask = 0;
    const char *p = spec;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '+' || *p == ',' || *p == '|' || *p == ':') p++;
        if (!*p) break;
        const char *start = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '+' && *p != ',' && *p != '|' && *p != ':') p++;
        size_t n = (size_t)(p - start);
        if (hw_token_eq(start, n, "core") || hw_token_eq(start, n, "banks"))
            mask |= LP_HIGHWAY_BRANCH_CORE;
        else if (hw_token_eq(start, n, "wordnet") || hw_token_eq(start, n, "ili"))
            mask |= LP_HIGHWAY_BRANCH_WORDNET;
        else if (hw_token_eq(start, n, "frames") || hw_token_eq(start, n, "roles"))
            mask |= LP_HIGHWAY_BRANCH_FRAMES;
        else if (hw_token_eq(start, n, "lexical") || hw_token_eq(start, n, "full") || hw_token_eq(start, n, "all"))
            mask |= LP_HIGHWAY_BRANCH_ALL;
        else
            return 0u;
    }
    return mask;
}

/* The layout: "records N", "edges-count N", "list NAME SAY FIRST COUNT",
 * "bank NAME LIST GROUP CARRIER WIDTH OFFSET ENCODING" and
 * "edges A B FIRST COUNT" lines; the records are the file, and the edges follow them as 8-byte pairs. A bank names its
 * list as it is read: the layout writes the banks after the lists. */
typedef struct { lp_highway *h; size_t lc, ec; uint64_t nrec, nedges; bool bad; } Reading;
static bool number(const char *text, uint64_t limit, uint64_t *out){
    if (!text || !*text) return false;
    uint64_t n = 0;
    for (; *text; text++) {
        if (*text < '0' || *text > '9') return false;
        unsigned digit = (unsigned)(*text - '0');
        if (digit > limit || n > (limit - digit) / 10) return false;
        n = 10 * n + digit;
    }
    *out = n; return true;
}
static void layout_line(void *ctx, char **f, int n){
    Reading *r = ctx; lp_highway *h = r->h; const char *kind = f[0];
    if (r->bad) return;
    if (!strcmp(kind, "records")) r->bad = n != 2 || !number(f[1], SIZE_MAX / sizeof(lp_tier0_record), &r->nrec);
    else if (!strcmp(kind, "edges-count")) r->bad = n != 2 || !number(f[1], SIZE_MAX / sizeof(lp_edge), &r->nedges);
    else if (!strcmp(kind, "list")) {
        if (n != 5) { r->bad = true; return; }
        if (h->nbanks) { r->bad = true; return; } /* banks keep pointers into the completed list array */
        uint64_t first, count;
        if (strlen(f[1]) >= sizeof h->list[0].name || strlen(f[2]) >= sizeof h->list[0].say
            || !number(f[3], UINT32_MAX, &first) || !number(f[4], UINT32_MAX, &count)) { r->bad = true; return; }
        if (h->nlists == r->lc) {
            size_t cap = r->lc ? r->lc * 2 : 32; lp_list *lists = realloc(h->list, cap * sizeof *lists);
            if (!lists) { r->bad = true; return; } h->list = lists; r->lc = cap;
        }
        lp_list *x = &h->list[h->nlists++]; memset(x, 0, sizeof *x);
        snprintf(x->name, sizeof x->name, "%s", f[1]); snprintf(x->say, sizeof x->say, "%s", f[2]); x->first = (uint32_t)first; x->count = (uint32_t)count;
    }
    else if (!strcmp(kind, "bank")) {
        uint64_t width, offset;
        if (n != 8 || strlen(f[1]) >= sizeof h->bank[0].name || strlen(f[3]) >= sizeof h->bank[0].group
            || strlen(f[4]) >= sizeof h->bank[0].carrier || !number(f[5], 64, &width) || !width
            || !number(f[6], LP_MASK256_BITS - 1, &offset) || (offset & 63u) + width > 64u
            || (strcmp(f[7], "enum") && strcmp(f[7], "flags"))) { r->bad = true; return; }
        lp_bank *banks = realloc(h->bank, (h->nbanks + 1) * sizeof *banks);
        if (!banks) { r->bad = true; return; } h->bank = banks;
        lp_bank *x = &h->bank[h->nbanks]; memset(x, 0, sizeof *x);
        snprintf(x->name, sizeof x->name, "%s", f[1]); snprintf(x->group, sizeof x->group, "%s", f[3]); snprintf(x->carrier, sizeof x->carrier, "%s", f[4]);
        x->width = (uint16_t)width; x->offset = (uint16_t)offset; x->flags = !strcmp(f[7], "flags");
        for (size_t i = 0; i < h->nlists; i++) if (!strcmp(h->list[i].name, f[2])) x->list = &h->list[i];
        uint32_t xw = lp_bank_word(x);
        uint64_t xf = lp_bank_word_field(x);
        if (!x->list || !x->list->count || xw >= LP_MASK256_WORDS || !xf
            || (x->flags ? x->list->count > width
                : (uint64_t)x->list->count > (xf >> (offset & 63u)))) { r->bad = true; return; }
        for (size_t i = 0; i < h->nbanks; i++)
            if (!strcmp(x->name, h->bank[i].name)
                || (lp_bank_word(h->bank + i) == xw && (xf & lp_bank_word_field(h->bank + i)))) { r->bad = true; return; }
        h->nbanks++;
    }
    else if (!strcmp(kind, "edges")) {
        if (n != 5) { r->bad = true; return; }
        uint64_t first, count;
        if (strlen(f[1]) >= sizeof h->edges[0].a || strlen(f[2]) >= sizeof h->edges[0].b
            || !number(f[3], UINT32_MAX, &first) || !number(f[4], UINT32_MAX, &count)) { r->bad = true; return; }
        if (h->nedgelists == r->ec) {
            size_t cap = r->ec ? r->ec * 2 : 32; lp_edges *edges = realloc(h->edges, cap * sizeof *edges);
            if (!edges) { r->bad = true; return; } h->edges = edges; r->ec = cap;
        }
        lp_edges *x = &h->edges[h->nedgelists++]; memset(x, 0, sizeof *x);
        snprintf(x->a, sizeof x->a, "%s", f[1]); snprintf(x->b, sizeof x->b, "%s", f[2]); x->first = (uint32_t)first; x->count = (uint32_t)count;
    }
    else r->bad = true;
}
/* All integers in the envelope are little endian. The existing fixed-width
 * scalar-cache records and edge pairs use that same on-disk representation. */
enum { HW_HEADER = 96 };
typedef struct { const char *display; const char **part; uint32_t count; } Identifier;
typedef struct { uint32_t at, more; } KeyTarget;
typedef struct {
    lp_highway public; const uint8_t *mapping; size_t size; Identifier *identifier;
    const char **parts; char *labels;
    uint8_t fingerprint[32]; lp_strmap *lists,*relations; uint32_t **row;
    lp_vec(KeyTarget) extra_keys;
    uint32_t branches;
    uint8_t *list_active;
} Highway;

static inline bool record_active(const Highway *mapped, size_t at){
    if (mapped->branches == LP_HIGHWAY_BRANCH_ALL) return true;
    const lp_highway *h = &mapped->public;
    for (size_t i = 0; i < h->nlists; i++) {
        if ((size_t)h->list[i].first <= at && at < (size_t)h->list[i].first + h->list[i].count)
            return mapped->list_active[i] != 0;
    }
    return false;
}

static uint64_t read64(const uint8_t *p){
    uint64_t n = 0; for (unsigned i = 0; i < 8; i++) n |= (uint64_t)p[i] << (8 * i); return n;
}
static uint32_t read32(const uint8_t *p){
    uint32_t n=0; for (unsigned i=0; i<4; i++) n|=(uint32_t)p[i]<<(8*i); return n;
}
static void write64(uint8_t *p, uint64_t n){ for (unsigned i = 0; i < 8; i++) p[i] = (uint8_t)(n >> (8 * i)); }
static bool bytes_add(size_t *total, size_t count, size_t stride){
    if (count > (SIZE_MAX - *total) / stride) return false;
    *total += count * stride; return true;
}
static void digest(const uint8_t *header, const void *body, size_t bytes, uint8_t out[32]){
    blake3_hasher hash; blake3_hasher_init(&hash);
    blake3_hasher_update(&hash, header, 64); blake3_hasher_update(&hash, body, bytes);
    blake3_hasher_finalize(&hash, out, 32);
}
bool lp_highway_write(const char *path, const lp_tier0_record *records, size_t nrec,
    const lp_edge *edges, size_t nedges, const char *layout, size_t nl,
    const char *keys_text, size_t nk, const char *identifiers, size_t ni){
    size_t size = HW_HEADER;
    if (!path || !records || !nrec || nrec > UINT32_MAX || nedges > UINT32_MAX
        || (nedges && !edges) || !layout || !nl || (nk && !keys_text) || !identifiers || !ni
        || !bytes_add(&size,nrec,sizeof *records) || !bytes_add(&size,nedges,sizeof *edges)
        || !bytes_add(&size,nl,1) || !bytes_add(&size,nk,1) || !bytes_add(&size,ni,1)) return false;
    bool references=false,comment=nk && keys_text[0]=='#'; unsigned tabs=0;
    for (size_t i=0; i<nk; i++) {
        if (keys_text[i]=='\t') { if (++tabs==3 && !comment) references=true; }
        else if (keys_text[i]=='\n') { tabs=0; comment=i+1<nk && keys_text[i+1]=='#'; }
    }
    uint8_t header[HW_HEADER] = {0}; memcpy(header,references ? "LPHW0003" : "LPHW0002",8);
    write64(header+16,nrec); write64(header+24,nedges); write64(header+32,nl);
    write64(header+40,nk); write64(header+48,ni); write64(header+56,size);
    blake3_hasher hash; blake3_hasher_init(&hash); blake3_hasher_update(&hash,header,64);
    blake3_hasher_update(&hash,records,nrec*sizeof *records);
    blake3_hasher_update(&hash,edges,nedges*sizeof *edges);
    blake3_hasher_update(&hash,layout,nl); blake3_hasher_update(&hash,keys_text,nk);
    blake3_hasher_update(&hash,identifiers,ni); blake3_hasher_finalize(&hash,header+64,32);
    FILE *file = fopen(path,"wb"); if (!file) return false;
    bool ok = fwrite(header,1,sizeof header,file)==sizeof header
        && fwrite(records,sizeof *records,nrec,file)==nrec
        && (!nedges || fwrite(edges,sizeof *edges,nedges,file)==nedges)
        && fwrite(layout,1,nl,file)==nl && (!nk || fwrite(keys_text,1,nk,file)==nk)
        && fwrite(identifiers,1,ni,file)==ni;
    if (fclose(file)) ok = false;
    if (!ok) remove(path);
    return ok;
}
static bool lines(const char *bytes, size_t size, int fields, void (*visit)(void *,char **,int), void *ctx){
    if (!size) return true;
    if (bytes[size-1]!='\n' || memchr(bytes,0,size)) return false;
    char *copy = malloc(size+1); if (!copy) return false; memcpy(copy,bytes,size); copy[size]=0;
    char *line = copy;
    while (*line) {
        char *end = strchr(line,'\n'); if (!end) { free(copy); return false; } *end=0;
        if (end>line && end[-1]=='\r') end[-1]=0;
        if (*line && *line!='#') {
            char *f[9]; int n=0; f[n++]=line;
            for (char *p=line; *p; p++) if (*p=='\t') { *p=0; if (n==fields) { free(copy); return false; } f[n++]=p+1; }
            visit(ctx,f,n);
        }
        line=end+1;
    }
    free(copy); return true;
}
static size_t key_bytes(const char *space,const char *text,char out[1032]){
    if (!space || !text || !*space || !*text) return 0;
    size_t ns=strlen(space),nt=strlen(text);
    if (ns>=sizeof(((lp_list *)0)->name) || nt>1000) return 0;
    memcpy(out,space,ns); out[ns]='\t'; memcpy(out+ns+1,text,nt);
    return ns+1+nt;
}
static bool number_n(const char *text, size_t len, uint64_t limit, uint64_t *out){
    if (!text || !len) return false;
    uint64_t n = 0;
    for (size_t i = 0; i < len; i++) {
        char c = text[i];
        if (c < '0' || c > '9') return false;
        unsigned digit = (unsigned)(c - '0');
        if (digit > limit || n > (limit - digit) / 10) return false;
        n = 10 * n + digit;
    }
    *out = n; return true;
}
typedef struct {
    char key[1032];
    size_t klen;
    uint64_t hash;
    uint32_t at;
    int nf;
} KeyBatchItem;

static bool keys_flush(Highway *mapped, const KeyBatchItem *items, size_t nb){
    lp_highway *h = &mapped->public;
    for (size_t j = 0; j < nb; j++) lp_strmap_prefetch(h->keys, items[j].hash);
    for (size_t j = 0; j < nb; j++) {
        bool fresh = false;
        size_t idx = lp_strmap_put_hashed(h->keys, items[j].key, items[j].klen, items[j].hash, &fresh);
        KeyTarget *value = lp_strmap_at(h->keys, idx);
        uint32_t at = items[j].at;
        if (fresh) {
            *value = (KeyTarget){ at, 0 };
        } else {
            bool dup = false;
            for (const KeyTarget *kt = value; kt; kt = kt->more ? mapped->extra_keys.v + kt->more - 1 : NULL)
                if (lp_id_eq(&h->rec[kt->at].id, &h->rec[at].id)) { dup = true; break; }
            if (!dup) {
                if (items[j].nf != 4 || mapped->extra_keys.n >= UINT32_MAX - 1) return false;
                KeyTarget extra = { at, value->more };
                lp_push(&mapped->extra_keys, extra);
                value->more = (uint32_t)mapped->extra_keys.n;
            }
        }
    }
    return true;
}

static bool keys_read(Highway *mapped, const char *bytes, size_t size, bool references){
    if (!size) return true;
    if (bytes[size - 1] != '\n' || memchr(bytes, 0, size)) return false;
    lp_highway *h = &mapped->public;
    size_t est_entries = size / 32 + 64;
    lp_strmap_reserve(h->keys, est_entries, size);
    const char *p = bytes, *end = bytes + size;
    uint32_t last_li = UINT32_MAX;
    size_t last_tlen = 0;
    const char *last_tname = NULL;
    KeyBatchItem batch[16];
    size_t nb = 0;
    while (p < end) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        if (!nl) return false;
        const char *le = (nl > p && nl[-1] == '\r') ? nl - 1 : nl;
        if (le > p && *p != '#') {
            const char *f[4]; size_t fl[4]; int nf = 0;
            const char *cur = p;
            for (;;) {
                const char *tab = memchr(cur, '\t', (size_t)(le - cur));
                if (!tab) { f[nf] = cur; fl[nf] = (size_t)(le - cur); nf++; break; }
                f[nf] = cur; fl[nf] = (size_t)(tab - cur); nf++;
                if (nf == 4) return false;
                cur = tab + 1;
            }
            if (nf != 3 && !(references && nf == 4)) return false;
            const char *target = nf == 4 ? f[2] : f[0]; size_t tlen = nf == 4 ? fl[2] : fl[0];
            const char *ord_s  = nf == 4 ? f[3] : f[2]; size_t olen = nf == 4 ? fl[3] : fl[2];
            uint32_t li = UINT32_MAX;
            if (last_tname && tlen == last_tlen && !memcmp(target, last_tname, tlen)) {
                li = last_li;
            } else {
                const uint32_t *found = lp_strmap_lookup(mapped->lists, target, tlen);
                if (found && strlen(h->list[*found].name) == tlen && !memcmp(h->list[*found].name, target, tlen)) {
                    li = *found;
                } else {
                    for (uint32_t k = 0; k < h->nlists; k++)
                        if (strlen(h->list[k].name) == tlen && !memcmp(h->list[k].name, target, tlen)) { li = k; break; }
                }
                if (li < h->nlists) { last_li = li; last_tname = h->list[li].name; last_tlen = tlen; }
            }
            uint64_t slot = 0;
            if (li >= h->nlists || !number_n(ord_s, olen, UINT32_MAX, &slot) || slot >= h->list[li].count) return false;
            if (mapped->list_active[li]) {
                size_t ns = fl[0], nt = fl[1];
                if (!ns || !nt || ns >= sizeof(((lp_list *)0)->name) || nt > 1000) return false;
                uint32_t at = h->list[li].first + (uint32_t)slot;
                if (h->rec[at].pad == LP_HIGHWAY_RETIRED) return false;
                KeyBatchItem *it = batch + nb++;
                memcpy(it->key, f[0], ns); it->key[ns] = '\t'; memcpy(it->key + ns + 1, f[1], nt);
                it->klen = ns + 1 + nt;
                it->hash = lp_hash_bytes(it->key, it->klen);
                it->at = at;
                it->nf = nf;
                if (nb == 16) {
                    if (!keys_flush(mapped, batch, nb)) return false;
                    nb = 0;
                }
            }
        }
        p = nl + 1;
    }
    if (nb && !keys_flush(mapped, batch, nb)) return false;
    return true;
}
static bool identifiers_read(Highway *mapped,const uint8_t *bytes,size_t size,size_t count){
    const uint8_t *at=bytes,*end=bytes+size; size_t nparts=0,label_bytes=0;
    for (size_t i=0; i<count; i++) {
        if ((size_t)(end-at)<4) return false;
        uint32_t n=read32(at); at+=4;
        if ((!n)!=(mapped->public.rec[i].pad==LP_HIGHWAY_RETIRED) || n>(size_t)(end-at)/2
            || !bytes_add(&nparts,n,1) || !bytes_add(&label_bytes,1,3)) return false;
        for (uint32_t j=0; j<n; j++) {
            const uint8_t *zero=memchr(at,0,(size_t)(end-at));
            if (!zero || zero==at || !bytes_add(&label_bytes,(size_t)(zero-at),1)
                || !bytes_add(&label_bytes,1,2)) return false;
            at=zero+1;
        }
    }
    if (at!=end || nparts>SIZE_MAX/sizeof *mapped->parts) return false;
    mapped->identifier=calloc(count,sizeof *mapped->identifier);
    mapped->parts=calloc(nparts ? nparts : 1,sizeof *mapped->parts);
    mapped->labels=malloc(label_bytes ? label_bytes : 1);
    if (!mapped->identifier || !mapped->parts || !mapped->labels) return false;
    at=bytes; const char **part=mapped->parts; char *label=mapped->labels;
    for (size_t i=0; i<count; i++) {
        Identifier *id=mapped->identifier+i; id->count=read32(at); at+=4; id->part=part;
        for (uint32_t j=0; j<id->count; j++) { *part++=(const char *)at; at+=strlen((const char *)at)+1; }
        if (id->count==1) id->display=id->part[0];
        else if (id->count) {
            id->display=label; *label++='[';
            for (uint32_t j=0; j<id->count; j++) {
                if (j) { *label++=','; *label++=' '; }
                size_t n=strlen(id->part[j]); memcpy(label,id->part[j],n); label+=n;
            }
            *label++=']'; *label++=0;
        }
    }
    return true;
}
static const void *highway_open(const char *spec){
    char path[4096];
    uint32_t branches = LP_HIGHWAY_BRANCH_ALL;
    const char *at_sep = lp_profile_suffix(spec);
    if (at_sep && at_sep > spec) {
        size_t len = (size_t)(at_sep - spec);
        if (len >= sizeof path) return NULL;
        memcpy(path, spec, len);
        path[len] = 0;
        char *end = NULL;
        unsigned long num = strtoul(at_sep + 1, &end, 10);
        branches = (end && end > at_sep + 1 && !*end)
            ? ((uint32_t)num & LP_HIGHWAY_BRANCH_ALL)
            : lp_highway_parse_branches(at_sep + 1);
        if (!branches) return NULL;
    } else {
        if (strlen(spec) >= sizeof path) return NULL;
        memcpy(path, spec, strlen(spec) + 1);
    }
    size_t size; const uint8_t *m=lp_map_file(path,0,&size); if (!m) return NULL;
    bool references=size>=HW_HEADER && !memcmp(m,"LPHW0003",8);
    Highway *mapped=NULL; bool ok=size>=HW_HEADER && (references || !memcmp(m,"LPHW0002",8)) && !read64(m+8);
    uint64_t nr=0,ne=0,nl=0,nk=0,ni=0; size_t expected=HW_HEADER; uint8_t fp[32];
    if (ok) {
        nr=read64(m+16); ne=read64(m+24); nl=read64(m+32); nk=read64(m+40); ni=read64(m+48);
        ok=nr && nr<=UINT32_MAX && ne<=UINT32_MAX && nl && ni && nl<=SIZE_MAX && nk<=SIZE_MAX && ni<=SIZE_MAX
            && bytes_add(&expected,(size_t)nr,sizeof(lp_tier0_record)) && bytes_add(&expected,(size_t)ne,sizeof(lp_edge))
            && bytes_add(&expected,(size_t)nl,1) && bytes_add(&expected,(size_t)nk,1) && bytes_add(&expected,(size_t)ni,1)
            && expected==size && read64(m+56)==size;
    }
    if (ok) { digest(m,m+HW_HEADER,size-HW_HEADER,fp); ok=!memcmp(fp,m+64,32); }
    if (ok) { mapped=calloc(1,sizeof *mapped); ok=mapped!=NULL; }
    lp_highway *h=mapped ? &mapped->public : NULL;
    if (ok) {
        mapped->mapping=m; mapped->size=size; memcpy(mapped->fingerprint,fp,32);
        mapped->branches = branches;
        h->rec=(const lp_tier0_record *)(m+HW_HEADER); h->nrec=(size_t)nr;
        h->edge=(const lp_edge *)(h->rec+nr); h->nedges=(size_t)ne;
        const char *layout=(const char *)(h->edge+ne);
        Reading r={.h=h}; ok=lines(layout,(size_t)nl,8,layout_line,&r) && !r.bad && r.nrec==nr && r.nedges==ne;
        size_t covered=0;
        for (size_t i=0; ok && i<h->nlists; i++) {
            const lp_list *list=h->list+i;
            ok=list->count && list->first==covered && list->count<=nr-covered;
            for (size_t j=0; ok && j<i; j++) ok=strcmp(list->name,h->list[j].name)!=0;
            for (uint32_t j=0; ok && j<list->count; j++) ok=h->rec[covered+j].rank==j;
            covered+=list->count;
        }
        ok=ok && covered==nr; covered=0;
        if (ok) {
            mapped->list_active=calloc(h->nlists ? h->nlists : 1,1);
            mapped->lists=lp_strmap_lasting(sizeof(uint32_t));
            mapped->relations=lp_strmap_lasting(sizeof(uint32_t));
            mapped->row=calloc(h->nedgelists+1,sizeof *mapped->row);
            ok=mapped->list_active!=NULL && mapped->row!=NULL;
            for (size_t i=0; ok && i<h->nlists; i++) {
                const lp_list *list=h->list+i; bool fresh;
                lp_highway_shard sh = lp_highway_list_shard(list->name);
                mapped->list_active[i] = (uint8_t)((branches & (1u << sh)) != 0);
                uint32_t *at=lp_strmap_get(mapped->lists,list->name,strlen(list->name),&fresh);
                if (!fresh && *at!=i) { ok=false; break; } *at=(uint32_t)i;
                at=lp_strmap_get(mapped->lists,list->say,strlen(list->say),&fresh);
                if (!fresh && *at!=i) { ok=false; break; } *at=(uint32_t)i;
            }
        }
        for (size_t i=0; ok && i<h->nedgelists; i++) {
            const lp_edges *e=h->edges+i;
            const uint32_t *ia=lp_strmap_lookup(mapped->lists,e->a,strlen(e->a));
            const uint32_t *ib=lp_strmap_lookup(mapped->lists,e->b,strlen(e->b));
            const lp_list *a=ia ? h->list+*ia : NULL, *b=ib ? h->list+*ib : NULL;
            ok=a && b && e->count && e->first==covered && e->count<=ne-covered;
            for (size_t j=0; ok && j<i; j++) ok=strcmp(e->a,h->edges[j].a) || strcmp(e->b,h->edges[j].b);
            for (size_t j=0; ok && j<e->count; j++) {
                const lp_edge *edge=h->edge+covered+j;
                ok=edge->from<a->count && edge->to<b->count
                    && (!j || edge[-1].from<edge->from || (edge[-1].from==edge->from && edge[-1].to<edge->to));
            }
            if (ok && mapped->list_active[*ia] && mapped->list_active[*ib]) {
                mapped->row[i]=calloc((size_t)a->count+1,sizeof(uint32_t)); ok=mapped->row[i]!=NULL;
                if (ok) {
                    for (size_t j=0; j<e->count; j++) mapped->row[i][h->edge[covered+j].from+1]++;
                    for (size_t j=1; j<=a->count; j++) mapped->row[i][j]+=mapped->row[i][j-1];
                    char key[65]; size_t na=strlen(e->a),nb=strlen(e->b); memcpy(key,e->a,na); key[na]='\t'; memcpy(key+na+1,e->b,nb);
                    bool fresh; uint32_t *at=lp_strmap_get(mapped->relations,key,na+1+nb,&fresh);
                    if (!fresh) ok=false; *at=(uint32_t)i;
                }
            }
            covered+=e->count;
        }
        ok=ok && covered==ne;
        if (ok) {
            h->keys=lp_strmap_lasting(sizeof(KeyTarget));
            ok=keys_read(mapped,layout+nl,(size_t)nk,references);
        }
        if (ok) ok=identifiers_read(mapped,(const uint8_t *)(layout+nl+nk),(size_t)ni,(size_t)nr);
        if (ok) { h->by_id=lp_idindex_build(h->rec,h->nrec,sizeof *h->rec); ok=h->by_id!=NULL; }
    }
    if (!ok) {
        if (h) {
            if (mapped->row) for (size_t i=0; i<h->nedgelists; i++) free(mapped->row[i]);
            free(mapped->row); free(mapped->list_active); lp_vec_free(&mapped->extra_keys); lp_strmap_free(mapped->lists); lp_strmap_free(mapped->relations);
            free(h->list); free(h->bank); free(h->edges); lp_strmap_free(h->keys); lp_idindex_free(h->by_id);
            free(mapped->identifier); free(mapped->parts); free(mapped->labels); free(mapped);
        }
        lp_unmap_file(m,size); return NULL;
    }
    snprintf(h->path,sizeof h->path,"%s",path); return h;
}
const char *lp_highway_identifier(const lp_highway *h,const lp_list *list,uint32_t slot){
    if (!h || !list || list<h->list || list>=h->list+h->nlists || slot>=list->count) return NULL;
    return ((const Highway *)h)->identifier[(size_t)list->first+slot].display;
}
size_t lp_highway_identifier_parts(const lp_highway *h,const lp_list *list,uint32_t slot,const char *const **parts){
    if (parts) *parts=NULL;
    if (!h || !list || list<h->list || list>=h->list+h->nlists || slot>=list->count) return 0;
    const Identifier *id=((const Highway *)h)->identifier+(size_t)list->first+slot;
    if (parts && id->count) *parts=id->part;
    return id->count;
}
size_t lp_highway_identifier_parts_for_id(const lp_highway *h,const lp_id *id,const char *const **parts){
    if(parts)*parts=NULL;
    if(!h || !id)return 0;
    const Highway *mapped=(const Highway *)h;
    uint64_t probe=0;
    for(int64_t at;(at=lp_idindex_find(h->by_id,id,&probe))>=0;){
        if(h->rec[at].pad==LP_HIGHWAY_RETIRED || !record_active(mapped,(size_t)at))continue;
        const Identifier *identifier=mapped->identifier+at;
        if(parts)*parts=identifier->part;
        return identifier->count;
    }
    return 0;
}

const lp_highway *lp_highway_map_branches(const char *path, uint32_t branches){
    const char *raw = path && *path ? path : lp_highway_path();
    if (!branches) {
        const char *env = lp_cfg_branch_slot(1);
        branches = env && *env ? lp_highway_parse_branches(env) : LP_HIGHWAY_BRANCH_ALL;
        if (!branches) return NULL;
    }
    if (!branches || (branches & ~LP_HIGHWAY_BRANCH_ALL) || strlen(raw) >= 4096) return NULL;
    char key[4200];
    if (branches == LP_HIGHWAY_BRANCH_ALL) snprintf(key, sizeof key, "%s", raw);
    else snprintf(key, sizeof key, "%s@%u", raw, branches);
    return lp_cached("highway", key, highway_open);
}

const lp_highway *lp_highway_map(const char *path){
    const char *raw = path && *path ? path : lp_highway_path();
    const char *at = lp_profile_suffix(raw);
    if (at && at > raw) {
        char base[4096];
        size_t len = (size_t)(at - raw);
        if (len >= sizeof base) return NULL;
        memcpy(base, raw, len);
        base[len] = 0;
        uint32_t mask = lp_highway_parse_branches(at + 1);
        return mask ? lp_highway_map_branches(base, mask) : NULL;
    }
    return lp_highway_map_branches(raw, 0);
}

uint32_t lp_highway_active_branches(const lp_highway *h){
    return h ? ((const Highway *)h)->branches : 0u;
}

const lp_tier0_record *lp_highway_find(const lp_highway *h, const lp_id *id){
    if (!h || !id) return NULL;
    const Highway *mapped = (const Highway *)h;
    uint64_t probe = 0;
    for (int64_t at; (at=lp_idindex_find(h->by_id,id,&probe))>=0; )
        if (h->rec[at].pad!=LP_HIGHWAY_RETIRED && record_active(mapped, (size_t)at)) return h->rec+at;
    return NULL;
}
bool lp_highway_contains(const lp_highway *h, const lp_id *id){ return lp_highway_find(h,id)!=NULL; }

int32_t lp_highway_id_stratum(const lp_highway *h, const lp_id *id){
    if (!h || !id || !h->by_id) return LP_STRATUM_UNCLASSIFIED;
    const Highway *mapped = (const Highway *)h;
    uint64_t probe = 0;
    int32_t best = LP_STRATUM_UNCLASSIFIED;
    for (int64_t at; (at = lp_idindex_find(h->by_id, id, &probe)) >= 0; ) {
        if (h->rec[at].pad == LP_HIGHWAY_RETIRED) continue;
        for (size_t i = 0; i < h->nlists; i++) {
            if ((size_t)h->list[i].first <= (size_t)at &&
                (size_t)at < (size_t)h->list[i].first + h->list[i].count) {
                if (mapped->branches != LP_HIGHWAY_BRANCH_ALL && !mapped->list_active[i]) break;
                int32_t s = lp_highway_list_stratum(h->list[i].name);
                if (s != LP_STRATUM_UNCLASSIFIED && (best == LP_STRATUM_UNCLASSIFIED || s < best))
                    best = s;
                break;
            }
        }
    }
    return best;
}

const lp_list *lp_highway_list(const lp_highway *h, const char *name){
    if (!h || !name) return NULL;
    const Highway *mapped = (const Highway *)h;
    const uint32_t *at=lp_strmap_lookup(mapped->lists,name,strlen(name));
    if (!at || !mapped->list_active[*at]) return NULL;
    return h->list+*at;
}
const lp_tier0_record *lp_highway_at(const lp_highway *h, const lp_list *l, uint32_t slot){
    if (!l || slot >= l->count || (size_t)l->first + slot >= h->nrec) return NULL;
    const lp_tier0_record *record=&h->rec[l->first+slot];
    return record->pad==LP_HIGHWAY_RETIRED ? NULL : record;
}

/* Published mappings already own their immutable ID index. Queries never
 * allocate or take an initialization lock while record workers are running. */
static const lp_idindex *by_id(const lp_highway *h){ return h->by_id; }

/* The record's place among all the highway's records, in list l (any list when l is NULL), or -1. */
static int64_t record_of(const lp_highway *h, const lp_list *l, const lp_id *id){
    const Highway *mapped = (const Highway *)h;
    const lp_idindex *x = by_id(h); uint64_t probe = 0;
    for (int64_t i; (i = lp_idindex_find(x, id, &probe)) >= 0; )
        if (h->rec[i].pad!=LP_HIGHWAY_RETIRED && record_active(mapped, (size_t)i)
            && (!l || ((size_t)i >= l->first && (size_t)i < (size_t)l->first + l->count))) return i;
    return -1;
}
int64_t lp_highway_slot(const lp_highway *h, const lp_list *l, const lp_id *id){
    int64_t i = record_of(h, l, id); return i < 0 ? -1 : i - (l ? (int64_t)l->first : 0);
}
size_t lp_highway_edges(const lp_highway *h, const char *a, uint32_t slot, const char *b, const lp_edge **out){
    if (!out) return 0; *out=NULL;
    if (!h || !a || !b) return 0;
    size_t na=strlen(a),nb=strlen(b); if (na>=32 || nb>=32) return 0;
    char key[65]; memcpy(key,a,na); key[na]='\t'; memcpy(key+na+1,b,nb);
    const Highway *mapped=(const Highway *)h;
    const uint32_t *at=lp_strmap_lookup(mapped->relations,key,na+1+nb);
    if (!at || !mapped->row[*at]) return 0;
    const lp_list *list=lp_highway_list(h,a); if (!list || slot>=list->count) return 0;
    const uint32_t *row=mapped->row[*at];
    *out=h->edge+h->edges[*at].first+row[slot]; return row[slot+1]-row[slot];
}
void lp_highway_fingerprint(const lp_highway *h, uint8_t out[32]){
    memcpy(out, ((const Highway *)h)->fingerprint, 32);
}

const lp_bank *lp_highway_bank(const lp_highway *h, const char *name){
    if (!h || !name) return NULL;
    for (size_t i = 0; i < h->nbanks; i++) if (!strcmp(h->bank[i].name, name)) return &h->bank[i];
    return NULL;
}
const lp_bank *lp_highway_bank_of(const lp_highway *h, const lp_id *id, int32_t *bit){
    if (bit) *bit = -1;
    if (!h || !id) return NULL;
    const Highway *mapped = (const Highway *)h;
    const lp_idindex *index = by_id(h); uint64_t probe = 0;
    for (int64_t i; (i = lp_idindex_find(index, id, &probe)) >= 0; ) {
        if (h->rec[i].pad == LP_HIGHWAY_RETIRED || !record_active(mapped, (size_t)i)) continue;
        for (size_t k = 0; k < h->nbanks; k++) { const lp_list *l = h->bank[k].list; if (!l) continue;
            if ((size_t)i >= l->first && (size_t)i < (size_t)l->first + l->count) { uint32_t slot = (uint32_t)i - l->first;
                const lp_bank *bank = h->bank + k;
                uint64_t bf = lp_bank_word_field(bank);
                if (!bf || (bank->flags ? slot >= bank->width : (uint64_t)slot + 1 > (bf >> (bank->offset & 63u)))) continue;
                if (bit) *bit = (int32_t)slot; return bank; } }
    }
    return NULL;
}

/* The immutable textual-key index is built and validated before publication. */
const lp_tier0_record *lp_highway_resolve(const lp_highway *h,const char *space,const char *text){
    uint32_t cursor=0;
    const lp_tier0_record *first=lp_highway_resolve_next(h,space,text,&cursor);
    return first && !lp_highway_resolve_next(h,space,text,&cursor) ? first : NULL;
}
const lp_tier0_record *lp_highway_resolve_next(const lp_highway *h,const char *space,const char *text,uint32_t *cursor){
    if (!h || !h->keys || !cursor || *cursor==UINT32_MAX) return NULL;
    const Highway *mapped=(const Highway *)h; const KeyTarget *target=NULL;
    if (!*cursor) {
        char key[1032]; size_t len=key_bytes(space,text,key);
        if (len) target=lp_strmap_lookup(h->keys,key,len);
    } else if (*cursor<=mapped->extra_keys.n) target=mapped->extra_keys.v+*cursor-1;
    *cursor=target && target->more ? target->more : UINT32_MAX;
    return target && target->at<h->nrec ? h->rec+target->at : NULL;
}
int64_t lp_highway_key(const lp_highway *h,const lp_list *l,const char *key){
    if (!h || !l || l<h->list || l>=h->list+h->nlists) return -1;
    const lp_tier0_record *record=lp_highway_resolve(h,l->name,key);
    if (!record) return -1;
    size_t at=(size_t)(record-h->rec);
    if (at>=l->first && at-l->first<l->count) return (int64_t)(at-l->first);
    return lp_highway_slot(h,l,&record->id);
}

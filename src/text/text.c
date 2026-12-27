/* UAX #29 text: codepoint -> grapheme -> word segment -> sentence -> paragraph -> text. Nothing is dropped: whitespace
 * and punctuation are constituents like everything else, so the text recomposes byte for byte. A single line break
 * inside a paragraph is read as a space for segmentation only; the bytes recorded are the original ones.
 *
 * Tailored at the word tier: a separator separates. The default rules keep a MidLetter, MidNum, MidNumLet,
 * ExtendNumLet or quote inside a segment between letters or digits (WB6, WB7, WB11, WB12, WB13a, WB13b: "e.g.",
 * "3.14", "word_1", "can't"); here each such codepoint is its own segment, so microsoft.com is [microsoft] [.] [com]
 * and the codepoint is the one entity it is wherever it stands. The sentence and grapheme rules are the standard's.
 * UAX boundaries select the constituents. Within each composition, at every tier, a block of two or more constituents
 * repeated adjacently is one entity, factored from the content alone (lp_factor: leftmost, shortest period, recursive),
 * and stands once per repeat, so the path writer makes the run: banana is [b, [a,n], [a,n], a], abcabcx is
 * [[a,b,c], [a,b,c], x]. One constituent repeated is a run already (aaaa is [a,a,a,a], one vertex of run 4).
 *
 * This is the one decomposition of text in Laplace. The engine records what it composes; the database composes without
 * recording, to compute the ID and coordinate of a text in place. */
#include "laplace/laplace.h"
#include "laplace/highway.h"
#include "laplace/consensus.h"
#include <unicode/ubrk.h>
#include <unicode/utext.h>
#include <unicode/uchar.h>
#include <stdlib.h>
#include <string.h>

typedef struct { int32_t *b; size_t n, cap; } Bounds;
typedef struct { lp_ref *v; size_t n, cap; } Refs;
struct lp_text {
    const lp_tier0_record *t0;
    UBreakIterator *brk[3];                          /* sentence, word, character: opened once */
    Bounds sb, wb, gb;
    Refs cps, g, segs, sents, paras, identifiers;
    uint8_t *cpy; size_t ccap;
    lp_compose_fn compose; void *sink;
    lp_text_segment_fn segment; void *segment_sink;
    lp_ref *parts; size_t pcap, pn; lp_id parts_of; int want_parts;   /* the constituents of the last composition made */
    lp_ref *f; size_t fcap;                                                /* a composition's factored constituents */
};

static void *grow(void *p, size_t n){ p = realloc(p, n ? n : 1); if (!p) abort(); return p; }   /* an lp_text lasts as long as its thread: never working memory */
static void push(Refs *r, lp_ref x){ if (r->n == r->cap) { r->cap = r->cap ? r->cap * 2 : 256; r->v = grow(r->v, r->cap * sizeof(lp_ref)); } r->v[r->n++] = x; }

lp_text *lp_text_new(const lp_tier0_record *t0){
    lp_text *c = calloc(1, sizeof *c); if (!c) return NULL;
    UErrorCode e = U_ZERO_ERROR; c->t0 = t0;
    c->brk[0] = ubrk_open(UBRK_SENTENCE, "", NULL, 0, &e);
    c->brk[1] = ubrk_open(UBRK_WORD, "", NULL, 0, &e);
    c->brk[2] = ubrk_open(UBRK_CHARACTER, "", NULL, 0, &e);
    if (U_FAILURE(e)) { lp_text_free(c); return NULL; }
    return c;
}
void lp_text_free(lp_text *c){
    if (!c) return;
    for (int i = 0; i < 3; i++) if (c->brk[i]) ubrk_close(c->brk[i]);
    free(c->sb.b); free(c->wb.b); free(c->gb.b); free(c->cps.v); free(c->g.v); free(c->segs.v); free(c->sents.v); free(c->paras.v);
    free(c->cpy); free(c->parts); free(c->identifiers.v); free(c->f); free(c);
}
static int codepoint_boundary(const uint8_t *src, size_t n, size_t at){
    if (!at || at >= n || (src[at] & 0xc0u) != 0x80u) return 1;
    size_t first = at;
    while (first && at - first < 3 && (src[first] & 0xc0u) == 0x80u) first--;
    size_t after = first; uint32_t cp;
    return !lp_utf8_next(src, n, &after, &cp) || after <= at;
}
static void bounds_of(UBreakIterator *bi, UText *ut, Bounds *out, const uint8_t *src, size_t n){
    UErrorCode e = U_ZERO_ERROR; ubrk_setUText(bi, ut, &e); out->n = 0;
    for (int32_t p = ubrk_first(bi); p != UBRK_DONE; p = ubrk_next(bi)) {
        /* ICU treats a generalized UTF-8 surrogate as replacement characters.
         * Its byte boundaries cannot split a codepoint admitted by Native. */
        if (!codepoint_boundary(src, n, (size_t)p)) continue;
        if (out->n == out->cap) { out->cap = out->cap ? out->cap * 2 : 1024; out->b = grow(out->b, out->cap * 4); }
        out->b[out->n++] = p;
    }
}

/* The word tier tailored: a codepoint the default rules would keep inside a segment as a joiner (WB6, WB7, WB11, WB12,
 * WB13a, WB13b) is a segment of its own, so what is left on either side of it is too. */
static int joiner(uint32_t cp){
    switch (u_getIntPropertyValue((UChar32)cp, UCHAR_WORD_BREAK)) {
        case U_WB_MIDLETTER: case U_WB_MIDNUM: case U_WB_MIDNUMLET: case U_WB_EXTENDNUMLET: case U_WB_SINGLE_QUOTE: case U_WB_DOUBLE_QUOTE: return 1;
        default: return 0;
    }
}
static void separators(const uint8_t *src, size_t n, Bounds *wb){
    Bounds o = { 0 };
    for (size_t k = 0; k + 1 < wb->n; k++) {
        int32_t a = wb->b[k], b = wb->b[k + 1]; if (o.n == o.cap) { o.cap = o.cap ? o.cap * 2 : 1024; o.b = grow(o.b, o.cap * 4); } o.b[o.n++] = a;
        size_t i = (size_t)a; while (i < (size_t)b) {
            size_t at = i; uint32_t cp; if (!lp_utf8_next(src, n, &i, &cp)) { i = at + 1; continue; }
            if (!joiner(cp) || (at == (size_t)a && i == (size_t)b)) continue;                     /* not a joiner, or the segment is only it */
            if (o.n + 2 > o.cap) { o.cap = o.cap * 2 + 4; o.b = grow(o.b, o.cap * 4); }
            if ((int32_t)at != o.b[o.n - 1]) o.b[o.n++] = (int32_t)at;
            if ((int32_t)i != b) o.b[o.n++] = (int32_t)i;
        }
    }
    if (wb->n) { if (o.n == o.cap) { o.cap = o.cap * 2 + 4; o.b = grow(o.b, o.cap * 4); } o.b[o.n++] = wb->b[wb->n - 1]; }
    free(wb->b); *wb = o;
}
static lp_ref made(lp_text *c, const lp_ref *ch, size_t n){
    if (n == 1) return ch[0];
    if (n >= 4) {                                   /* a repeated block needs two copies of at least two constituents */
        if (n > c->fcap) { c->fcap = n * 2; c->f = grow(c->f, c->fcap * sizeof(lp_ref)); }
        size_t m = lp_factor(ch, n, c->f, c->compose, c->sink);   /* each block is composed (and recorded) here */
        if (m != n) { ch = c->f; n = m; }
    }
    /* UAX boundaries determine composition, while tier measures the resulting
     * Merkle DAG height (1 + max(child.tier)). Singleton levels reuse their
     * child directly and never mint a wrapper entity. */
    uint8_t tier = lp_tier_above(ch, n);
    lp_ref r = c->compose ? c->compose(c->sink, ch, (uint32_t)n, tier) : lp_ref_compose(ch, n, tier);
    if (c->want_parts) {                            /* the trunk is the last composition of more than one child */
        if (n > c->pcap) { c->pcap = n * 2; c->parts = grow(c->parts, c->pcap * sizeof(lp_ref)); }
        memcpy(c->parts, ch, n * sizeof(lp_ref)); c->pn = n; c->parts_of = r.id;
    }
    return r;
}

lp_ref lp_text_decompose(lp_text *c, const uint8_t *src, size_t n, lp_compose_fn compose, void *sink){
    c->compose = compose; c->sink = sink;
    if (n + 1 > c->ccap) { c->ccap = (n + 1) * 2; c->cpy = grow(c->cpy, c->ccap); }
    uint8_t *cpy = c->cpy; memcpy(cpy, src, n);
    for (size_t i = 0; i < n; ) {                                   /* a lone line break inside a paragraph: a space */
        if (src[i] != '\n' && src[i] != '\r') { i++; continue; }
        size_t s0 = i, e0 = i + ((src[i] == '\r' && i + 1 < n && src[i + 1] == '\n') ? 2 : 1), j = e0;
        while (j < n && (src[j] == ' ' || src[j] == '\t')) j++;
        int next_blank = (j < n && (src[j] == '\n' || src[j] == '\r'));
        size_t k = s0; while (k > 0 && (src[k - 1] == ' ' || src[k - 1] == '\t')) k--;
        int prev_blank = (k == 0 || src[k - 1] == '\n' || src[k - 1] == '\r');
        if (!next_blank && !prev_blank) for (size_t z = s0; z < e0; z++) cpy[z] = ' ';
        i = e0;
    }
    UErrorCode e = U_ZERO_ERROR; UText *ut = utext_openUTF8(NULL, (const char *)cpy, (int64_t)n, &e);
    bounds_of(c->brk[0], ut, &c->sb, src, n); bounds_of(c->brk[1], ut, &c->wb, src, n); bounds_of(c->brk[2], ut, &c->gb, src, n);
    separators(src, n, &c->wb);
    c->paras.n = 0; c->sents.n = 0; size_t wi = 0, gi = 0;
    for (size_t si = 0; si + 1 < c->sb.n; si++) {
        int32_t s0 = c->sb.b[si], s1 = c->sb.b[si + 1], w0 = s0; c->segs.n = 0;
        while (w0 < s1) {
            while (wi < c->wb.n && c->wb.b[wi] <= w0) wi++;
            int32_t w1 = (wi < c->wb.n && c->wb.b[wi] < s1) ? c->wb.b[wi] : s1, g0 = w0; c->g.n = 0;
            while (g0 < w1) {
                while (gi < c->gb.n && c->gb.b[gi] <= g0) gi++;
                int32_t g1 = (gi < c->gb.n && c->gb.b[gi] < w1) ? c->gb.b[gi] : w1; size_t i = (size_t)g0; uint32_t cp; c->cps.n = 0;
                while (i < (size_t)g1) { if (!lp_utf8_next(src, n, &i, &cp)) { cp = 0xFFFD; i++; } push(&c->cps, lp_ref_atom(c->t0, cp)); }
                push(&c->g, made(c, c->cps.v, c->cps.n)); g0 = g1;
            }
            lp_ref segment = made(c, c->g.v, c->g.n);
            push(&c->segs, segment);
            if (c->segment) c->segment(c->segment_sink, (size_t)w0, (size_t)(w1 - w0), &segment);
            w0 = w1;
        }
        push(&c->sents, made(c, c->segs.v, c->segs.n));
        int end_para = (si + 2 == c->sb.n);
        for (int32_t z = s1 - 1; z >= s0 && !end_para; z--) {
            if (src[z] != '\n' && src[z] != '\r' && src[z] != ' ' && src[z] != '\t') break;
            if ((src[z] == '\n' || src[z] == '\r') && cpy[z] != ' ') end_para = 1;
        }
        if (end_para) { push(&c->paras, made(c, c->sents.v, c->sents.n)); c->sents.n = 0; }
    }
    if (c->sents.n) push(&c->paras, made(c, c->sents.v, c->sents.n));
    utext_close(ut);
    return made(c, c->paras.v, c->paras.n);
}

size_t lp_text_sentence_ends(const lp_text *c,size_t *ends,size_t capacity){
    size_t count = c && c->sb.n ? c->sb.n - 1 : 0;
    if (ends) for (size_t i=0; i<count && i<capacity; i++) ends[i]=(size_t)c->sb.b[i+1];
    return count;
}

lp_ref lp_text_segments(lp_text *c, const uint8_t *s, size_t n, lp_text_segment_fn visit, void *sink){
    return lp_text_decompose_segments(c, s, n, NULL, NULL, visit, sink);
}

int lp_text_next_code_span(const uint8_t *s,size_t n,size_t *begin,size_t *end){
    if(!s || !begin || !end || *end>n || n>INT32_MAX)return -1;
    /* Use the continuation class at the start too, retaining numeric keys.
     * Both syntax composition and search consume these exact boundaries. */
    size_t start=*end,at=start;
    while(at<n){
        size_t prev=at;
        uint32_t cp;
        if(!lp_utf8_next(s,n,&at,&cp))return -1;
        if(u_hasBinaryProperty((UChar32)cp,UCHAR_XID_CONTINUE))continue;
        if(start<prev){at=prev;break;}
        start=at;
    }
    *begin=start;*end=at;
    return start<at;
}

bool lp_text_code_keys(lp_text *c,const uint8_t *s,size_t n,lp_text_segment_fn visit,void *sink){
    if(!c || !visit)return false;
    size_t begin,end=0;
    bool emitted=false;
    int status;
    while((status=lp_text_next_code_span(s,n,&begin,&end))>0){
        lp_ref root=lp_text_decompose(c,s+begin,end-begin,NULL,NULL);
        visit(sink,begin,end-begin,&root);
        emitted=true;
    }
    if(status<0)return false;
    if(n && !emitted)lp_text_segments(c,s,n,visit,sink);
    return true;
}

lp_ref lp_text_decompose_segments(lp_text *c, const uint8_t *s, size_t n,
    lp_compose_fn compose, void *compose_sink, lp_text_segment_fn visit, void *segment_sink){
    c->segment = visit; c->segment_sink = segment_sink;
    lp_ref root = lp_text_decompose(c, s, n, compose, compose_sink);
    c->segment = NULL; c->segment_sink = NULL;
    return root;
}

lp_ref lp_text_parts(lp_text *c, const uint8_t *s, size_t n, lp_ref *parts, size_t cap, size_t *nparts){
    if (!c->parts) { c->pcap = 64; c->parts = grow(NULL, c->pcap * sizeof(lp_ref)); }
    c->pn = 0; c->want_parts = 1;
    lp_ref trunk = lp_text_decompose(c, s, n, NULL, NULL);
    c->want_parts = 0;
    if (!c->pn || memcmp(c->parts_of.b, trunk.id.b, 16)) { c->parts[0] = trunk; c->pn = 1; }     /* one codepoint */
    for (size_t i = 0; i < c->pn && i < cap; i++) parts[i] = c->parts[i];
    *nparts = c->pn;
    return trunk;
}

bool lp_highway_decompose(const lp_highway *highway,lp_text *text,const lp_id *id,
    lp_compose_fn compose,void *sink,lp_ref *root,lp_ref *parts,size_t cap,size_t *nparts){
    if(nparts)*nparts=0;
    if(!text || !id || !root || (cap && !parts))return false;
    lp_id expected=*id;
    const lp_tier0_record *record=lp_highway_find(highway,&expected);
    const char *const *components;size_t count=lp_highway_identifier_parts_for_id(highway,&expected,&components);
    if(!record || !count)return false;
    lp_ref value;const lp_ref *children;size_t amount;
    if(count==1){
        if(!text->parts){text->pcap=64;text->parts=grow(NULL,text->pcap*sizeof *text->parts);}
        text->pn=0;text->want_parts=1;
        value=lp_text_decompose(text,(const uint8_t *)components[0],strlen(components[0]),compose,sink);
        text->want_parts=0;
        if(!text->pn || !lp_id_eq(&text->parts_of,&value.id)){text->parts[0]=value;text->pn=1;}
        children=text->parts;amount=text->pn;
    }else{
        text->identifiers.n=0;
        for(size_t i=0;i<count;i++)push(&text->identifiers,lp_text_decompose(text,(const uint8_t *)components[i],strlen(components[i]),compose,sink));
        children=text->identifiers.v;amount=count;uint8_t tier=lp_tier_above(children,count);
        value=compose?compose(sink,children,(uint32_t)count,tier):lp_ref_compose(children,count,tier);
    }
    if(!lp_id_eq(&value.id,&expected) || memcmp(value.c.m,record->m,sizeof value.c.m))return false;
    for(size_t i=0;i<amount && i<cap;i++)parts[i]=children[i];
    *root=value;if(nparts)*nparts=amount;return true;
}

const lp_trust_class *lp_trust_class_for_id(lp_text *text,const lp_id *id){
    if (!text || !id) return NULL;
    for (size_t i=0; i<lp_trust_class_count(); i++) {
        const lp_trust_class *c=lp_trust_class_at(i); lp_id key;
        if (lp_text_id(text,c->label,strlen(c->label),&key) && lp_id_eq(&key,id)) return c;
    }
    return NULL;
}

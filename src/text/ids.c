/* Text identities are the UAX #29 decomposition's trunk, never a flat hash of a string's codepoint sequence. */
#include "laplace/tier0.h"
#include <errno.h>
#include <limits.h>

static bool valid_input(lp_text *context, const uint8_t *bytes, size_t len, lp_id *out){
    if (!context || !bytes || !len || !out || len > INT32_MAX) { errno = EINVAL; return false; }
    for (size_t i = 0; i < len; ) {
        size_t start = i; uint32_t cp; uint8_t canonical[4];
        if (!lp_utf8_next(bytes, len, &i, &cp)) { errno = EILSEQ; return false; }
        size_t n = lp_utf8_put(cp, canonical);
        if (i - start != n || memcmp(bytes + start, canonical, n)) { errno = EILSEQ; return false; }
    }
    return true;
}

bool lp_text_id(lp_text *context, const char *utf8, size_t len, lp_id *out){
    const uint8_t *bytes = (const uint8_t *)utf8;
    if (!valid_input(context, bytes, len, out)) return false;
    lp_ref trunk = lp_text_decompose(context, bytes, len, NULL, NULL);
    *out = trunk.id;
    return true;
}

typedef struct { lp_text_span *out; size_t capacity, count; } SpanBatch;

static void collect_span(void *ctx, size_t offset, size_t length, const lp_ref *value){
    SpanBatch *batch = ctx;
    if (batch->count < batch->capacity)
        batch->out[batch->count] = (lp_text_span){value->id, (uint32_t)offset, (uint32_t)length};
    batch->count++;
}

bool lp_text_segment_batch(lp_text *context, const uint8_t *utf8, size_t len,
                           lp_text_span *out, size_t capacity, size_t *count, lp_id *root){
    if (!count || (!out && capacity)) { errno = EINVAL; return false; }
    *count = 0;
    if (!valid_input(context, utf8, len, root)) return false;
    SpanBatch batch = {out, capacity, 0};
    lp_ref trunk = lp_text_segments(context, utf8, len, collect_span, &batch);
    *count = batch.count;
    if (out && batch.count > capacity) { errno = ERANGE; return false; }
    *root = trunk.id;
    return true;
}

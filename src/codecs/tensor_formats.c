/* Tensor data types, deterministic float/block-quant decoders, zero-copy Safetensors/GGUF readers,
 * and HF-to-GGML canonical tensor naming. */
#include "laplace/tensor.h"
#include "laplace/json.h"
#include "internal.h"
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint16_t u16_le(const uint8_t *p){
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}
static uint32_t u32_le(const uint8_t *p){
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint64_t u64_le(const uint8_t *p){
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= (uint64_t)p[i] << (8 * i);
    return v;
}
static int16_t i16_le(const uint8_t *p){ return (int16_t)u16_le(p); }
static int32_t i32_le(const uint8_t *p){ return (int32_t)u32_le(p); }
static int64_t i64_le(const uint8_t *p){ return (int64_t)u64_le(p); }
static float f32_le(const uint8_t *p){ uint32_t u = u32_le(p); float f; memcpy(&f, &u, 4); return f; }
static double f64_le(const uint8_t *p){ uint64_t u = u64_le(p); double d; memcpy(&d, &u, 8); return d; }

/* ---- Safetensors reader --------------------------------------------------- */

typedef struct {
    char *name;
    size_t name_len;
    lp_dtype dtype;
    uint32_t ndim;
    uint64_t dims[LP_TENSOR_MAX_DIMS];
    uint64_t data_start;
    uint64_t data_end;
} StTensor;

struct lp_safetensors {
    uint64_t data_offset;
    bool has_metadata;
    char *metadata_json;
    size_t metadata_len;
    StTensor *tensors;
    size_t count;
};

static int st_tensor_cmp(const void *a, const void *b){
    const StTensor *x = a, *y = b;
    if (x->data_start != y->data_start) return x->data_start < y->data_start ? -1 : 1;
    return 0;
}

static bool st_json_u64(const lp_json *j, uint32_t node, uint64_t *out){
    int64_t v = 0;
    if (!lp_json_integer(j, node, &v) || v < 0) return false;
    *out = (uint64_t)v;
    return true;
}

lp_safetensors *lp_safetensors_open(const void *bytes, size_t len){
    if (!bytes || len < 8u) { errno = EINVAL; return NULL; }
    const uint8_t *raw = (const uint8_t *)bytes;
    uint64_t jlen = u64_le(raw);
    if (jlen == 0 || jlen > 256ull * 1024ull * 1024ull || (uint64_t)len < 8ull + jlen) {
        errno = EINVAL; return NULL;
    }
    lp_json *j = lp_json_parse((const char *)raw + 8, (size_t)jlen);
    if (!j || lp_json_kind(j, LP_JSON_ROOT) != LP_JSON_OBJECT) {
        lp_json_free(j);
        errno = EINVAL;
        return NULL;
    }

    lp_safetensors *st = lp_zalloc(sizeof *st);
    st->data_offset = 8ull + jlen;
    lp_strmap *seen = lp_strmap_sized(0);
    size_t cap = 0;
    uint32_t nmembers = lp_json_count(j, LP_JSON_ROOT);
    for (uint32_t mi = 0; mi < nmembers; mi++) {
        const char *k = lp_json_key(j, LP_JSON_ROOT, mi);
        uint32_t vnode = lp_json_item(j, LP_JSON_ROOT, mi);
        if (!k) goto fail;
        size_t klen = strlen(k);
        if (klen == 12 && !strcmp(k, "__metadata__")) {
            size_t mlen = 0;
            const char *mraw = lp_json_text(j, vnode, &mlen);
            if (!mraw) goto fail;
            lp_free(st->metadata_json);
            st->metadata_json = lp_alloc(mlen + 1);
            memcpy(st->metadata_json, mraw, mlen);
            st->metadata_json[mlen] = 0;
            st->metadata_len = mlen;
            st->has_metadata = true;
            continue;
        }
        bool fresh = false;
        lp_strmap_put(seen, k, klen, &fresh);
        if (!fresh) goto fail;
        if (lp_json_kind(j, vnode) != LP_JSON_OBJECT) goto fail;

        StTensor t; memset(&t, 0, sizeof t);
        t.dtype = LP_DTYPE_UNKNOWN;
        t.name = lp_alloc(klen + 1);
        memcpy(t.name, k, klen + 1);
        t.name_len = klen;

        uint32_t dt_node = lp_json_get(j, vnode, "dtype");
        uint32_t sh_node = lp_json_get(j, vnode, "shape");
        uint32_t off_node = lp_json_get(j, vnode, "data_offsets");
        const char *dt_str = lp_json_string(j, dt_node, NULL);
        if (!dt_str || lp_json_kind(j, sh_node) != LP_JSON_ARRAY || lp_json_kind(j, off_node) != LP_JSON_ARRAY) {
            lp_free(t.name); goto fail;
        }
        t.dtype = lp_dtype_from_name(dt_str);

        uint32_t ndim = lp_json_count(j, sh_node);
        if (ndim > LP_TENSOR_MAX_DIMS) { lp_free(t.name); goto fail; }
        for (uint32_t di = 0; di < ndim; di++) {
            if (!st_json_u64(j, lp_json_item(j, sh_node, di), &t.dims[di])) { lp_free(t.name); goto fail; }
        }
        t.ndim = ndim;

        if (lp_json_count(j, off_node) != 2u ||
            !st_json_u64(j, lp_json_item(j, off_node, 0), &t.data_start) ||
            !st_json_u64(j, lp_json_item(j, off_node, 1), &t.data_end) ||
            t.data_end < t.data_start || st->data_offset > len ||
            t.data_end > (uint64_t)(len - st->data_offset)) {
            lp_free(t.name); goto fail;
        }
        if (st->count == cap) lp_reserve((void **)&st->tensors, &cap, st->count + 1, sizeof *st->tensors);
        st->tensors[st->count++] = t;
    }

    lp_strmap_free(seen);
    lp_json_free(j);
    if (st->count > 1) lp_sort(st->tensors, st->count, sizeof *st->tensors, st_tensor_cmp);
    return st;

fail:
    lp_strmap_free(seen);
    lp_json_free(j);
    lp_safetensors_close(st);
    errno = EINVAL;
    return NULL;
}

void lp_safetensors_close(lp_safetensors *st){
    if (!st) return;
    for (size_t i = 0; i < st->count; i++) lp_free(st->tensors[i].name);
    lp_free(st->tensors);
    lp_free(st->metadata_json);
    lp_free(st);
}
uint64_t lp_safetensors_data_offset(const lp_safetensors *st){ return st ? st->data_offset : 0; }
size_t lp_safetensors_count(const lp_safetensors *st){ return st ? st->count : 0; }
bool lp_safetensors_has_metadata(const lp_safetensors *st){ return st && st->has_metadata; }
const char *lp_safetensors_metadata_json(const lp_safetensors *st, size_t *len){
    if (!st || !st->metadata_json) { if (len) *len = 0; return NULL; }
    if (len) *len = st->metadata_len;
    return st->metadata_json;
}
const char *lp_safetensors_name(const lp_safetensors *st, size_t index, size_t *len){
    if (!st || index >= st->count) { if (len) *len = 0; return NULL; }
    if (len) *len = st->tensors[index].name_len;
    return st->tensors[index].name;
}
lp_dtype lp_safetensors_dtype(const lp_safetensors *st, size_t index){
    return (st && index < st->count) ? st->tensors[index].dtype : LP_DTYPE_UNKNOWN;
}
uint32_t lp_safetensors_dims(const lp_safetensors *st, size_t index, uint64_t *dims_out, uint32_t cap){
    if (!st || index >= st->count) return 0;
    uint32_t n = st->tensors[index].ndim;
    if (dims_out) for (uint32_t i = 0; i < n && i < cap; i++) dims_out[i] = st->tensors[index].dims[i];
    return n;
}
bool lp_safetensors_span(const lp_safetensors *st, size_t index, uint64_t *data_start, uint64_t *data_end){
    if (!st || index >= st->count) return false;
    if (data_start) *data_start = st->tensors[index].data_start;
    if (data_end) *data_end = st->tensors[index].data_end;
    return true;
}
int64_t lp_safetensors_find(const lp_safetensors *st, const char *name){
    if (!st || !name) return -1;
    for (size_t i = 0; i < st->count; i++) if (!strcmp(st->tensors[i].name, name)) return (int64_t)i;
    return -1;
}

/* ---- GGUF v2/v3 zero-copy reader ----------------------------------------- */

typedef struct {
    char *key;
    size_t key_len;
    uint32_t type;
    const uint8_t *val;
    uint32_t arr_type;
    size_t arr_len;
    const uint8_t **arr_elems; /* populated for ARRAY strings or variable-sized elements */
    size_t str_len;
} GgufKV;

typedef struct {
    char *name;
    size_t name_len;
    uint32_t ndim;
    uint64_t dims[LP_TENSOR_MAX_DIMS];
    lp_dtype dtype;
    uint64_t offset;
    size_t bytes;
} GgufTensor;

struct lp_gguf {
    const uint8_t *base;
    size_t len;
    uint32_t version;
    uint32_t alignment;
    uint64_t data_offset;
    GgufKV *kvs;
    size_t kv_count;
    GgufTensor *tensors;
    size_t tensor_count;
};

static bool g_need(size_t pos, size_t len, size_t k){
    return pos <= len && k <= len - pos;
}
static bool g_str(const uint8_t *base, size_t len, size_t *pos, const char **out, size_t *slen){
    if (!g_need(*pos, len, 8)) return false;
    uint64_t n64 = u64_le(base + *pos);
    *pos += 8;
    if (n64 > len - *pos) return false;
    *out = (const char *)(base + *pos);
    *slen = (size_t)n64;
    *pos += (size_t)n64;
    return true;
}
static size_t g_scalar_size(uint32_t t){
    switch (t) {
    case LP_GGUF_TYPE_UINT8: case LP_GGUF_TYPE_INT8: case LP_GGUF_TYPE_BOOL: return 1u;
    case LP_GGUF_TYPE_UINT16: case LP_GGUF_TYPE_INT16: return 2u;
    case LP_GGUF_TYPE_UINT32: case LP_GGUF_TYPE_INT32: case LP_GGUF_TYPE_FLOAT32: return 4u;
    case LP_GGUF_TYPE_UINT64: case LP_GGUF_TYPE_INT64: case LP_GGUF_TYPE_FLOAT64: return 8u;
    default: return 0;
    }
}
static bool g_skip_val(const uint8_t *base, size_t len, size_t *pos, uint32_t t, int depth){
    if (depth > 32) return false;
    size_t sz = g_scalar_size(t);
    if (sz) {
        if (!g_need(*pos, len, sz)) return false;
        *pos += sz;
        return true;
    }
    if (t == LP_GGUF_TYPE_STRING) {
        const char *s; size_t sn;
        return g_str(base, len, pos, &s, &sn);
    }
    if (t == LP_GGUF_TYPE_ARRAY) {
        if (!g_need(*pos, len, 12)) return false;
        uint32_t et = u32_le(base + *pos);
        uint64_t cnt = u64_le(base + *pos + 4);
        *pos += 12;
        size_t esz = g_scalar_size(et);
        if (esz) {
            if (cnt > (len - *pos) / esz) return false;
            *pos += (size_t)cnt * esz;
            return true;
        }
        for (uint64_t i = 0; i < cnt; i++) if (!g_skip_val(base, len, pos, et, depth + 1)) return false;
        return true;
    }
    return false;
}

lp_gguf *lp_gguf_open(const void *bytes, size_t len){
    if (!bytes || len < 24u) { errno = EINVAL; return NULL; }
    const uint8_t *raw = (const uint8_t *)bytes;
    if (u32_le(raw) != 0x46554747u) { errno = EINVAL; return NULL; } /* "GGUF" */
    uint32_t ver = u32_le(raw + 4);
    if (ver < 2u || ver > 3u) { errno = EINVAL; return NULL; }
    uint64_t tc64 = u64_le(raw + 8);
    uint64_t kc64 = u64_le(raw + 16);
    if (tc64 > len / 8u || kc64 > len / 8u) { errno = EINVAL; return NULL; }

    lp_gguf *g = lp_zalloc(sizeof *g);
    g->base = raw;
    g->len = len;
    g->version = ver;
    g->alignment = 32u;
    g->kv_count = (size_t)kc64;
    g->tensor_count = (size_t)tc64;
    if (g->kv_count) g->kvs = lp_zalloc(g->kv_count * sizeof *g->kvs);
    if (g->tensor_count) g->tensors = lp_zalloc(g->tensor_count * sizeof *g->tensors);

    size_t pos = 24u;
    for (size_t i = 0; i < g->kv_count; i++) {
        const char *kptr; size_t klen;
        if (!g_str(raw, len, &pos, &kptr, &klen) || !g_need(pos, len, 4)) goto fail;
        uint32_t vt = u32_le(raw + pos);
        pos += 4;
        GgufKV *kv = &g->kvs[i];
        kv->key = lp_alloc(klen + 1);
        memcpy(kv->key, kptr, klen);
        kv->key[klen] = 0;
        kv->key_len = klen;
        kv->type = vt;
        kv->val = raw + pos;
        if (vt == LP_GGUF_TYPE_STRING) {
            const char *sptr; size_t slen;
            if (!g_str(raw, len, &pos, &sptr, &slen)) goto fail;
            kv->val = (const uint8_t *)sptr;
            kv->str_len = slen;
        } else if (vt == LP_GGUF_TYPE_ARRAY) {
            if (!g_need(pos, len, 12)) goto fail;
            uint32_t et = u32_le(raw + pos);
            uint64_t cnt64 = u64_le(raw + pos + 4);
            pos += 12;
            kv->arr_type = et;
            size_t esz = g_scalar_size(et);
            if (esz) {
                if (cnt64 > (len - pos) / esz) goto fail;
                kv->arr_len = (size_t)cnt64;
                kv->val = raw + pos;
                pos += (size_t)cnt64 * esz;
            } else if (et == LP_GGUF_TYPE_STRING) {
                if (cnt64 > (len - pos) / 8u) goto fail;
                kv->arr_len = (size_t)cnt64;
                kv->arr_elems = kv->arr_len ? lp_alloc(kv->arr_len * sizeof(uint8_t *)) : NULL;
                for (size_t j = 0; j < kv->arr_len; j++) {
                    kv->arr_elems[j] = raw + pos;
                    const char *sptr; size_t slen;
                    if (!g_str(raw, len, &pos, &sptr, &slen)) goto fail;
                }
            } else {
                kv->arr_len = (size_t)cnt64;
                for (uint64_t j = 0; j < cnt64; j++) if (!g_skip_val(raw, len, &pos, et, 1)) goto fail;
            }
        } else {
            if (!g_skip_val(raw, len, &pos, vt, 0)) goto fail;
            if (!strcmp(kv->key, "general.alignment")) {
                uint64_t a = 0;
                if (vt == LP_GGUF_TYPE_UINT32) a = u32_le(kv->val);
                else if (vt == LP_GGUF_TYPE_INT32 && i32_le(kv->val) > 0) a = (uint64_t)i32_le(kv->val);
                else if (vt == LP_GGUF_TYPE_UINT64) a = u64_le(kv->val);
                if (a >= 1 && a <= 65536u && (a & (a - 1u)) == 0) g->alignment = (uint32_t)a;
            }
        }
    }

    for (size_t i = 0; i < g->tensor_count; i++) {
        const char *nptr; size_t nlen;
        if (!g_str(raw, len, &pos, &nptr, &nlen) || !g_need(pos, len, 4)) goto fail;
        uint32_t ndim = u32_le(raw + pos);
        pos += 4;
        if (ndim > LP_TENSOR_MAX_DIMS || !g_need(pos, len, (size_t)ndim * 8u + 12u)) goto fail;
        GgufTensor *t = &g->tensors[i];
        t->name = lp_alloc(nlen + 1);
        memcpy(t->name, nptr, nlen);
        t->name[nlen] = 0;
        t->name_len = nlen;
        t->ndim = ndim;
        size_t nel = 1u;
        for (uint32_t d = 0; d < ndim; d++) {
            t->dims[d] = u64_le(raw + pos);
            pos += 8;
            if (t->dims[d] > SIZE_MAX / (nel ? nel : 1u)) nel = 0;
            else nel *= (size_t)t->dims[d];
        }
        uint32_t gtype = u32_le(raw + pos);
        pos += 4;
        t->dtype = lp_dtype_from_ggml(gtype);
        t->offset = u64_le(raw + pos);
        pos += 8;
        t->bytes = (ndim == 0) ? 0 : lp_tensor_nbytes(t->dtype, nel);
    }

    size_t align = g->alignment;
    if (pos > SIZE_MAX - (align - 1u)) goto fail;
    g->data_offset = (uint64_t)((pos + align - 1u) & ~(align - 1u));
    if (g->data_offset > (uint64_t)len) goto fail;
    uint64_t payload_len = (uint64_t)len - g->data_offset;
    for (size_t i = 0; i < g->tensor_count; i++) {
        const GgufTensor *t = &g->tensors[i];
        if (t->offset > payload_len || (uint64_t)t->bytes > payload_len - t->offset) goto fail;
    }
    return g;

fail:
    lp_gguf_close(g);
    errno = EINVAL;
    return NULL;
}

void lp_gguf_close(lp_gguf *g){
    if (!g) return;
    for (size_t i = 0; i < g->kv_count; i++) {
        lp_free(g->kvs[i].key);
        lp_free(g->kvs[i].arr_elems);
    }
    for (size_t i = 0; i < g->tensor_count; i++) lp_free(g->tensors[i].name);
    lp_free(g->kvs);
    lp_free(g->tensors);
    lp_free(g);
}

uint32_t lp_gguf_version(const lp_gguf *g){ return g ? g->version : 0; }
uint32_t lp_gguf_alignment(const lp_gguf *g){ return g ? g->alignment : 0; }
uint64_t lp_gguf_data_offset(const lp_gguf *g){ return g ? g->data_offset : 0; }
size_t lp_gguf_kv_count(const lp_gguf *g){ return g ? g->kv_count : 0; }

int64_t lp_gguf_find_kv(const lp_gguf *g, const char *key){
    if (!g || !key) return -1;
    for (size_t i = 0; i < g->kv_count; i++) if (!strcmp(g->kvs[i].key, key)) return (int64_t)i;
    return -1;
}
const char *lp_gguf_kv_key(const lp_gguf *g, size_t index, size_t *len){
    if (!g || index >= g->kv_count) { if (len) *len = 0; return NULL; }
    if (len) *len = g->kvs[index].key_len;
    return g->kvs[index].key;
}
uint32_t lp_gguf_kv_type(const lp_gguf *g, size_t index){
    return (g && index < g->kv_count) ? g->kvs[index].type : 0xFFFFFFFFu;
}
bool lp_gguf_kv_u64(const lp_gguf *g, size_t index, uint64_t *out){
    if (!g || !out || index >= g->kv_count) return false;
    const GgufKV *kv = &g->kvs[index];
    switch (kv->type) {
    case LP_GGUF_TYPE_UINT8: *out = kv->val[0]; return true;
    case LP_GGUF_TYPE_UINT16: *out = u16_le(kv->val); return true;
    case LP_GGUF_TYPE_UINT32: *out = u32_le(kv->val); return true;
    case LP_GGUF_TYPE_UINT64: *out = u64_le(kv->val); return true;
    case LP_GGUF_TYPE_INT8: if ((int8_t)kv->val[0] < 0) return false; *out = (uint64_t)(int8_t)kv->val[0]; return true;
    case LP_GGUF_TYPE_INT16: if (i16_le(kv->val) < 0) return false; *out = (uint64_t)i16_le(kv->val); return true;
    case LP_GGUF_TYPE_INT32: if (i32_le(kv->val) < 0) return false; *out = (uint64_t)i32_le(kv->val); return true;
    case LP_GGUF_TYPE_INT64: if (i64_le(kv->val) < 0) return false; *out = (uint64_t)i64_le(kv->val); return true;
    default: return false;
    }
}
bool lp_gguf_kv_i64(const lp_gguf *g, size_t index, int64_t *out){
    if (!g || !out || index >= g->kv_count) return false;
    const GgufKV *kv = &g->kvs[index];
    switch (kv->type) {
    case LP_GGUF_TYPE_INT8: *out = (int8_t)kv->val[0]; return true;
    case LP_GGUF_TYPE_INT16: *out = i16_le(kv->val); return true;
    case LP_GGUF_TYPE_INT32: *out = i32_le(kv->val); return true;
    case LP_GGUF_TYPE_INT64: *out = i64_le(kv->val); return true;
    case LP_GGUF_TYPE_UINT8: *out = kv->val[0]; return true;
    case LP_GGUF_TYPE_UINT16: *out = u16_le(kv->val); return true;
    case LP_GGUF_TYPE_UINT32: *out = (int64_t)u32_le(kv->val); return true;
    case LP_GGUF_TYPE_UINT64: {
        uint64_t u = u64_le(kv->val);
        if (u > (uint64_t)INT64_MAX) return false;
        *out = (int64_t)u;
        return true;
    }
    default: return false;
    }
}
bool lp_gguf_kv_f64(const lp_gguf *g, size_t index, double *out){
    if (!g || !out || index >= g->kv_count) return false;
    const GgufKV *kv = &g->kvs[index];
    if (kv->type == LP_GGUF_TYPE_FLOAT32) { *out = (double)f32_le(kv->val); return true; }
    if (kv->type == LP_GGUF_TYPE_FLOAT64) { *out = f64_le(kv->val); return true; }
    return false;
}
bool lp_gguf_kv_bool(const lp_gguf *g, size_t index, bool *out){
    if (!g || !out || index >= g->kv_count) return false;
    if (g->kvs[index].type != LP_GGUF_TYPE_BOOL) return false;
    *out = g->kvs[index].val[0] != 0;
    return true;
}
const char *lp_gguf_kv_str(const lp_gguf *g, size_t index, size_t *len){
    if (!g || index >= g->kv_count || g->kvs[index].type != LP_GGUF_TYPE_STRING) {
        if (len) *len = 0;
        return NULL;
    }
    if (len) *len = g->kvs[index].str_len;
    return (const char *)g->kvs[index].val;
}
size_t lp_gguf_kv_array_len(const lp_gguf *g, size_t index){
    if (!g || index >= g->kv_count || g->kvs[index].type != LP_GGUF_TYPE_ARRAY) return 0;
    return g->kvs[index].arr_len;
}
uint32_t lp_gguf_kv_array_type(const lp_gguf *g, size_t index){
    if (!g || index >= g->kv_count || g->kvs[index].type != LP_GGUF_TYPE_ARRAY) return 0xFFFFFFFFu;
    return g->kvs[index].arr_type;
}
const char *lp_gguf_kv_array_str(const lp_gguf *g, size_t index, size_t elem, size_t *len){
    if (!g || index >= g->kv_count) { if (len) *len = 0; return NULL; }
    const GgufKV *kv = &g->kvs[index];
    if (kv->type != LP_GGUF_TYPE_ARRAY || kv->arr_type != LP_GGUF_TYPE_STRING
        || !kv->arr_elems || elem >= kv->arr_len) {
        if (len) *len = 0;
        return NULL;
    }
    const uint8_t *p = kv->arr_elems[elem];
    if (len) *len = (size_t)u64_le(p);
    return (const char *)(p + 8);
}
bool lp_gguf_kv_array_f32(const lp_gguf *g, size_t index, size_t elem, float *out){
    if (!g || !out || index >= g->kv_count) return false;
    const GgufKV *kv = &g->kvs[index];
    if (kv->type != LP_GGUF_TYPE_ARRAY || kv->arr_type != LP_GGUF_TYPE_FLOAT32 || elem >= kv->arr_len) return false;
    *out = f32_le(kv->val + elem * 4u);
    return true;
}
bool lp_gguf_kv_array_i32(const lp_gguf *g, size_t index, size_t elem, int32_t *out){
    if (!g || !out || index >= g->kv_count) return false;
    const GgufKV *kv = &g->kvs[index];
    if (kv->type != LP_GGUF_TYPE_ARRAY || kv->arr_type != LP_GGUF_TYPE_INT32 || elem >= kv->arr_len) return false;
    *out = i32_le(kv->val + elem * 4u);
    return true;
}

size_t lp_gguf_tensor_count(const lp_gguf *g){ return g ? g->tensor_count : 0; }
int64_t lp_gguf_find_tensor(const lp_gguf *g, const char *name){
    if (!g || !name) return -1;
    for (size_t i = 0; i < g->tensor_count; i++) if (!strcmp(g->tensors[i].name, name)) return (int64_t)i;
    return -1;
}
const char *lp_gguf_tensor_name(const lp_gguf *g, size_t index, size_t *len){
    if (!g || index >= g->tensor_count) { if (len) *len = 0; return NULL; }
    if (len) *len = g->tensors[index].name_len;
    return g->tensors[index].name;
}
lp_dtype lp_gguf_tensor_dtype(const lp_gguf *g, size_t index){
    return (g && index < g->tensor_count) ? g->tensors[index].dtype : LP_DTYPE_UNKNOWN;
}
uint32_t lp_gguf_tensor_dims(const lp_gguf *g, size_t index, uint64_t *dims_out, uint32_t cap){
    if (!g || index >= g->tensor_count) return 0;
    uint32_t n = g->tensors[index].ndim;
    if (dims_out) for (uint32_t i = 0; i < n && i < cap; i++) dims_out[i] = g->tensors[index].dims[i];
    return n;
}
uint64_t lp_gguf_tensor_offset(const lp_gguf *g, size_t index){
    return (g && index < g->tensor_count) ? g->tensors[index].offset : 0;
}
size_t lp_gguf_tensor_bytes(const lp_gguf *g, size_t index){
    return (g && index < g->tensor_count) ? g->tensors[index].bytes : 0;
}

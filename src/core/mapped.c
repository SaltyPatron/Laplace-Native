/* The perf-caches' files, one way: a file memory-mapped read-only and shared for the life of the process, the files
 * beside it found by its path, its layout read a line at a time, and a name looked up by the standard's rule. Tier 0,
 * its flags and the highway are each a mapping and a layout read through these. */
#define _GNU_SOURCE
#include "laplace/laplace.h"
#include "internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

static lp_lock cache_mu = LP_LOCK_INIT;
static lp_strmap *cache;

/* The mapping owners retain their views until process exit. Only this
 * lookup directory is ours, independent of the caller's allocator. */
static void release_directory(void){
    lp_strmap_free(cache);
    cache = NULL;
}

static lp_lock cfg_mu = LP_LOCK_INIT;
static struct {
    char tier0[4096], flags[4096], highway[4096], chess[4096];
    char tier0_branches[128], highway_branches[128], isa[32];
    int  caches_auth, branches_auth, isa_auth;
} cfg_slots;

static void slot_set(char *dst, size_t cap, const char *val){
    if (!val) return;
    snprintf(dst, cap, "%s", val);
}

void lp_configure_caches(const char *tier0_path, const char *flags_path,
                         const char *highway_path, const char *chess_path, int authoritative){
    lp_lock_take(&cfg_mu);
    slot_set(cfg_slots.tier0, sizeof cfg_slots.tier0, tier0_path);
    slot_set(cfg_slots.flags, sizeof cfg_slots.flags, flags_path);
    slot_set(cfg_slots.highway, sizeof cfg_slots.highway, highway_path);
    slot_set(cfg_slots.chess, sizeof cfg_slots.chess, chess_path);
    cfg_slots.caches_auth = authoritative ? 1 : 0;
    lp_lock_give(&cfg_mu);
}

void lp_configure_branches(const char *tier0_branches, const char *highway_branches, int authoritative){
    lp_lock_take(&cfg_mu);
    slot_set(cfg_slots.tier0_branches, sizeof cfg_slots.tier0_branches, tier0_branches);
    slot_set(cfg_slots.highway_branches, sizeof cfg_slots.highway_branches, highway_branches);
    cfg_slots.branches_auth = authoritative ? 1 : 0;
    lp_lock_give(&cfg_mu);
}

void lp_configure_isa(const char *isa, int authoritative){
    lp_lock_take(&cfg_mu);
    slot_set(cfg_slots.isa, sizeof cfg_slots.isa, isa);
    cfg_slots.isa_auth = authoritative ? 1 : 0;
    lp_lock_give(&cfg_mu);
    lp_cpu_reset_cache();
}

const char *lp_cfg_cache_slot(const char *env_name){
    const char *slot = NULL;
    int auth = 0;
    lp_lock_take(&cfg_mu);
    auth = cfg_slots.caches_auth;
    if (env_name) {
        if (!strcmp(env_name, "LAPLACE_TIER0")) slot = cfg_slots.tier0[0] ? cfg_slots.tier0 : NULL;
        else if (!strcmp(env_name, "LAPLACE_FLAGS")) slot = cfg_slots.flags[0] ? cfg_slots.flags : NULL;
        else if (!strcmp(env_name, "LAPLACE_HIGHWAY")) slot = cfg_slots.highway[0] ? cfg_slots.highway : NULL;
        else if (!strcmp(env_name, "LAPLACE_CHESS")) slot = cfg_slots.chess[0] ? cfg_slots.chess : NULL;
    }
    lp_lock_give(&cfg_mu);
    if (auth && slot) return slot;
    const char *env = env_name ? getenv(env_name) : NULL;
    if (env && *env) return env;
    return slot;
}

const char *lp_cfg_branch_slot(int is_highway){
    const char *slot = NULL;
    int auth = 0;
    lp_lock_take(&cfg_mu);
    auth = cfg_slots.branches_auth;
    slot = is_highway
        ? (cfg_slots.highway_branches[0] ? cfg_slots.highway_branches : NULL)
        : (cfg_slots.tier0_branches[0] ? cfg_slots.tier0_branches : NULL);
    lp_lock_give(&cfg_mu);
    if (auth && slot) return slot;
    const char *env = getenv(is_highway ? "LAPLACE_HIGHWAY_PROFILE" : "LAPLACE_TIER0_PROFILE");
    if (!env || !*env) env = getenv(is_highway ? "LAPLACE_HIGHWAY_BRANCHES" : "LAPLACE_TIER0_BRANCHES");
    if (env && *env) return env;
    return slot;
}

const char *lp_cfg_isa_slot(void){
    const char *slot = NULL;
    int auth = 0;
    lp_lock_take(&cfg_mu);
    auth = cfg_slots.isa_auth;
    slot = cfg_slots.isa[0] ? cfg_slots.isa : NULL;
    lp_lock_give(&cfg_mu);
    if (auth && slot) return slot;
    const char *env = getenv("LAPLACE_ISA");
    if (env && *env) return env;
    return slot;
}

const char *lp_profile_suffix(const char *path){
    const char *at = strrchr(path, '@');
    return at && at > path && !strpbrk(at, "/\\") ? at : NULL;
}

const void *lp_cached(const char *kind, const char *path, const void *(*open)(const char *path)){
    if (!kind || !*kind || !path || !*path || !open) { errno = EINVAL; return NULL; }
    size_t nk = strlen(kind);
    char *key = lp_mapping_path(path, nk);
    if (!key) return NULL;
    size_t prefix = strlen(key) + 1;
    memcpy(key + prefix, kind, nk);  /* full path, NUL, full kind */
    lp_lock_take(&cache_mu);
    const void *const *hit = lp_strmap_lookup(cache, key, prefix + nk);
    const void *p = hit ? *hit : open(path);
    if (!hit && p) {
        if (!cache) {
            cache = lp_strmap_lasting(sizeof p);
            if (atexit(release_directory)) abort();
        }
        const void **slot = lp_strmap_get(cache, key, prefix + nk, NULL);
        *slot = p;
    }
    int err = errno;
    lp_lock_give(&cache_mu);
    free(key);
    errno = err;
    return p;
}

void lp_beside(const char *path, const char *ending, char *out, size_t cap){ snprintf(out, cap, "%s%s", path, ending); }

const char *lp_tier0_sibling(const char *env, const char *ending, char *buf, size_t cap){
    const char *p = lp_cfg_cache_slot(env); if (p && *p) return p;
    snprintf(buf, cap, "%s", lp_tier0_path()); char *d = strrchr(buf, '.'), *s = strrchr(buf, '/'), *w = strrchr(buf, '\\'); if (w > s) s = w;
    if (d && (!s || d > s)) *d = 0;
    size_t n = strlen(buf); snprintf(buf + n, cap - n, "%s", ending);
    return buf;
}

bool lp_lines(const char *path, int max, void (*each)(void *ctx, char **field, int n), void *ctx){
    FILE *f = fopen(path, "r"); if (!f) return false;
    char *line = NULL, *field[16]; size_t cap = 0; if (max > 16) max = 16;
    while (getline(&line, &cap, f) > 0) {
        if (line[0] == '#') continue;
        char *save = NULL; int n = 0;
        for (char *t = strtok_r(line, "\t\n", &save); t && n < max; t = strtok_r(NULL, "\t\n", &save)) field[n++] = t;
        if (n) each(ctx, field, n);
    }
    free(line); fclose(f);
    return true;
}

int64_t lp_name_find(const void *records, size_t n, size_t stride, size_t name_off, size_t say_off, const char *name){
    size_t nl = strlen(name); const uint8_t *r = (const uint8_t *)records;
    for (size_t i = 0; i < n; i++) {
        const char *a = (const char *)(r + i * stride + name_off), *b = (const char *)(r + i * stride + say_off);
        if (lp_name_same(a, strlen(a), name, nl) || lp_name_same(b, strlen(b), name, nl)) return (int64_t)i;
    }
    return -1;
}

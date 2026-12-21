/* Unified native configuration loader for Laplace user-space programs (laplace, lpm, ABI, C tests).
 * Supports laplace.config/v1, laplace.modular-client/v1 + laplace.modular-installation/v1,
 * executable-relative bundle discovery, and machine.env root hints. Never linked into Laplace-postgres. */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 700
#endif
#endif
#include "laplace/os.h"
#include "laplace/json.h"
#include "laplace/highway.h"
#include "laplace/perfcache.h"
#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#endif

static pthread_mutex_t g_cfg_mu = PTHREAD_MUTEX_INITIALIZER;
static os_config_t g_cfg;
static int g_cfg_ready = 0;

static bool cfg_err(char *err, size_t cap, const char *fmt, ...) {
    if (err && cap) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(err, cap, fmt, ap);
        va_end(ap);
    }
    return false;
}

static void copy_path(char *dst, size_t cap, const char *src) {
    if (!dst || !cap) return;
    if (!src || !*src) { dst[0] = 0; return; }
    snprintf(dst, cap, "%s", src);
    os_slashes(dst);
}

static void copy_str(char *dst, size_t cap, const char *src) {
    if (!dst || !cap) return;
    if (!src || !*src) { dst[0] = 0; return; }
    snprintf(dst, cap, "%s", src);
}

static void path_dirname(const char *path, char *out, size_t cap) {
    copy_path(out, cap, path);
    size_t n = strlen(out);
    while (n > 1 && out[n - 1] == '/') out[--n] = 0;
    char *s = strrchr(out, '/');
    if (!s) { out[0] = 0; return; }
    if (s == out) { out[1] = 0; return; }
    *s = 0;
}

static void path_join(char *out, size_t cap, const char *a, const char *b) {
    if (!a || !*a) { copy_path(out, cap, b); return; }
    size_t alen = strlen(a);
    while (alen > 0 && (a[alen - 1] == '/' || a[alen - 1] == '\\')) alen--;
    while (b && (*b == '/' || *b == '\\')) b++;
    snprintf(out, cap, "%.*s/%s", (int)alen, a, b ? b : "");
    os_slashes(out);
}

#ifndef _WIN32
/* storage.py retires a release only while holding the exclusive side of
   this lock. Resolve the actual executable, never the mutable current link.
   The descriptor is process-owned and closed by the kernel on exit/exec. */
static char leased_root[4096];
static bool acquire_runtime_lease(char *err, size_t cap) {
    if (leased_root[0]) return true;
    char exe[4096], dir[4096], root[4096], file[4096];
    if (os_self_exe(exe, sizeof exe) <= 0) return cfg_err(err, cap, "cannot locate running executable");
    path_dirname(exe, dir, sizeof dir);
    const char *leaf = strrchr(dir, '/');
    if (!leaf || strcmp(leaf, "/bin")) return true;
    path_dirname(dir, root, sizeof root);
    path_join(file, sizeof file, root, ".runtime-lease");
    int fd = open(file, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0 && errno == ENOENT) return true; /* non-modular install */
    struct stat held, current;
    if (fd < 0 || fstat(fd, &held) || !S_ISREG(held.st_mode) ||
        flock(fd, LOCK_SH | LOCK_NB) || lstat(file, &current) ||
        current.st_dev != held.st_dev || current.st_ino != held.st_ino) {
        if (fd >= 0) close(fd);
        return cfg_err(err, cap, "cannot acquire installed runtime lease: %s", file);
    }
    copy_path(leased_root, sizeof leased_root, root);
    return true;
}
#endif

static char *read_whole_file(const char *path, size_t *out_len) {
    if (out_len) *out_len = 0;
    if (!path || !*path) return NULL;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    int64_t sz = os_fsize(f);
    if (sz < 0 || sz > (int64_t)(16 << 20)) { fclose(f); return NULL; }
    char *buf = malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t got = sz > 0 ? fread(buf, 1, (size_t)sz, f) : 0;
    fclose(f);
    buf[got] = 0;
    if (out_len) *out_len = got;
    return buf;
}

/* ---- machine.env reader ---- */
typedef struct {
    char key[96];
    char val[2048];
} EnvKV;

typedef struct {
    EnvKV *items;
    size_t n, cap;
} EnvMap;

static void envmap_free(EnvMap *m) {
    free(m->items);
    m->items = NULL;
    m->n = m->cap = 0;
}

static const char *envmap_get(const EnvMap *m, const char *key) {
    if (!m || !key) return NULL;
    for (size_t i = 0; i < m->n; i++) {
        if (!strcasecmp(m->items[i].key, key)) return m->items[i].val;
    }
    return NULL;
}

static void envmap_set(EnvMap *m, const char *key, const char *val) {
    for (size_t i = 0; i < m->n; i++) {
        if (!strcasecmp(m->items[i].key, key)) {
            copy_str(m->items[i].val, sizeof m->items[i].val, val);
            return;
        }
    }
    if (m->n == m->cap) {
        size_t nc = m->cap ? m->cap * 2 : 32;
        m->items = xrealloc(m->items, nc * sizeof *m->items);
        m->cap = nc;
    }
    copy_str(m->items[m->n].key, sizeof m->items[m->n].key, key);
    copy_str(m->items[m->n].val, sizeof m->items[m->n].val, val);
    m->n++;
}

static void expand_env_value(const char *raw, const EnvMap *m, char *out, size_t cap) {
    size_t k = 0;
    for (const char *p = raw; *p && k + 1 < cap; ) {
        if (*p == '%' && (isalpha((unsigned char)p[1]) || p[1] == '_')) {
            const char *e = strchr(p + 1, '%');
            if (e && (size_t)(e - (p + 1)) < 96) {
                char name[96];
                memcpy(name, p + 1, (size_t)(e - (p + 1)));
                name[e - (p + 1)] = 0;
                const char *v = getenv(name);
                if (!v || !*v) v = envmap_get(m, name);
                if (v) { k += (size_t)snprintf(out + k, cap - k, "%s", v); p = e + 1; continue; }
            }
        } else if (*p == '$' && p[1] == '{') {
            const char *e = strchr(p + 2, '}');
            if (e && (size_t)(e - (p + 2)) < 96) {
                char name[96];
                memcpy(name, p + 2, (size_t)(e - (p + 2)));
                name[e - (p + 2)] = 0;
                const char *v = getenv(name);
                if (!v || !*v) v = envmap_get(m, name);
                if (v) { k += (size_t)snprintf(out + k, cap - k, "%s", v); p = e + 1; continue; }
            }
        } else if (*p == '$' && (isalpha((unsigned char)p[1]) || p[1] == '_')) {
            const char *s = p + 1, *e = s;
            while (isalnum((unsigned char)*e) || *e == '_') e++;
            if ((size_t)(e - s) < 96) {
                char name[96];
                memcpy(name, s, (size_t)(e - s));
                name[e - s] = 0;
                const char *v = getenv(name);
                if (!v || !*v) v = envmap_get(m, name);
                if (v) { k += (size_t)snprintf(out + k, cap - k, "%s", v); p = e; continue; }
            }
        }
        out[k++] = *p++;
    }
    out[k < cap ? k : cap - 1] = 0;
}

static bool load_machine_env(EnvMap *m, char *path_out, size_t path_cap, bool *isolated_out) {
    if (path_out && path_cap) path_out[0] = 0;
    if (isolated_out) *isolated_out = false;
    const char *explicit_me = getenv("LAPLACE_MACHINE_ENV");
    char path[4096] = "";
    if (explicit_me && *explicit_me) {
        copy_path(path, sizeof path, explicit_me);
        if (!os_exists(path)) {
            if (isolated_out) *isolated_out = true;
            return false;
        }
    } else {
#ifdef _WIN32
        const char *pd = getenv("ProgramData");
        if (pd && *pd) path_join(path, sizeof path, pd, "Laplace/machine.env");
        else copy_path(path, sizeof path, "C:/ProgramData/Laplace/machine.env");
#else
        copy_path(path, sizeof path, "/etc/laplace/machine.env");
#endif
        if (!os_exists(path)) return false;
    }
    size_t len = 0;
    char *txt = read_whole_file(path, &len);
    if (!txt) return false;
    if (path_out && path_cap) copy_path(path_out, path_cap, path);

    char *p = txt;
    while (*p) {
        char *nl = strchr(p, '\n');
        if (nl) *nl = 0;
        size_t l = strlen(p);
        while (l && (p[l - 1] == '\r' || p[l - 1] == ' ' || p[l - 1] == '\t')) p[--l] = 0;
        while (*p == ' ' || *p == '\t') p++;
        if (*p && *p != '#') {
            if (!strncmp(p, "export ", 7)) { p += 7; while (*p == ' ' || *p == '\t') p++; }
            char *eq = strchr(p, '=');
            if (eq && eq > p) {
                *eq = 0;
                char *k = p, *v = eq + 1;
                size_t kl = strlen(k);
                while (kl && (k[kl - 1] == ' ' || k[kl - 1] == '\t')) k[--kl] = 0;
                while (*v == ' ' || *v == '\t') v++;
                size_t vl = strlen(v);
                if (vl >= 2 && ((v[0] == '"' && v[vl - 1] == '"') || (v[0] == '\'' && v[vl - 1] == '\''))) {
                    v[vl - 1] = 0;
                    v++;
                }
                char exp[2048];
                expand_env_value(v, m, exp, sizeof exp);
                envmap_set(m, k, exp);
            }
        }
        if (!nl) break;
        p = nl + 1;
    }
    free(txt);
    return true;
}

/* ---- libpq conninfo builder ---- */
static void libpq_append(lp_buf *b, const char *key, const char *val) {
    if (!val || !*val) return;
    if (b->n) lp_buf_byte(b, ' ');
    lp_buf_cstr(b, key);
    lp_buf_cstr(b, "='");
    for (const char *p = val; *p; p++) {
        if (*p == '\\' || *p == '\'') lp_buf_byte(b, '\\');
        lp_buf_byte(b, (uint8_t)*p);
    }
    lp_buf_byte(b, '\'');
}

static bool key_in(const char *key, const char *const *allowed) {
    for (size_t i = 0; allowed[i]; i++) if (!strcmp(key, allowed[i])) return true;
    return false;
}

static bool check_object_keys(const lp_json *j, uint32_t obj, const char *section,
                              const char *const *allowed, char *err, size_t cap) {
    if (obj == LP_JSON_NONE) return true;
    if (lp_json_kind(j, obj) != LP_JSON_OBJECT)
        return cfg_err(err, cap, "%s must be a JSON object", section);
    uint32_t n = lp_json_count(j, obj);
    for (uint32_t i = 0; i < n; i++) {
        const char *k = lp_json_key(j, obj, i);
        if (!k || !key_in(k, allowed))
            return cfg_err(err, cap, "unknown configuration key '%s' in %s", k ? k : "", section);
    }
    return true;
}

static bool json_opt_str(const lp_json *j, uint32_t obj, const char *key, char *dst, size_t cap,
                         bool is_path, char *err, size_t err_cap) {
    uint32_t node = lp_json_get(j, obj, key);
    if (node == LP_JSON_NONE || lp_json_kind(j, node) == LP_JSON_NULL) return true;
    const char *s = lp_json_string(j, node, NULL);
    if (!s) return cfg_err(err, err_cap, "configuration key '%s' must be a string", key);
    if (is_path) copy_path(dst, cap, s);
    else copy_str(dst, cap, s);
    return true;
}

static bool json_opt_i64(const lp_json *j, uint32_t obj, const char *key, int64_t *out,
                         int64_t min_v, int64_t max_v, char *err, size_t err_cap) {
    uint32_t node = lp_json_get(j, obj, key);
    if (node == LP_JSON_NONE || lp_json_kind(j, node) == LP_JSON_NULL) return true;
    int64_t v = 0;
    if (!lp_json_integer(j, node, &v) || v < min_v || v > max_v)
        return cfg_err(err, err_cap, "configuration key '%s' must be an integer in %lld..%lld",
                       key, (long long)min_v, (long long)max_v);
    *out = v;
    return true;
}

static bool json_opt_bool(const lp_json *j, uint32_t obj, const char *key, int *out,
                          char *err, size_t err_cap) {
    uint32_t node = lp_json_get(j, obj, key);
    if (node == LP_JSON_NONE || lp_json_kind(j, node) == LP_JSON_NULL) return true;
    bool v = false;
    if (!lp_json_bool(j, node, &v))
        return cfg_err(err, err_cap, "configuration key '%s' must be a boolean", key);
    *out = v ? 1 : 0;
    return true;
}

/* ---- laplace.config/v1 section applier ---- */
enum {
    PIN_TIMES         = 1u << 0,
    PIN_UNBOUNDED     = 1u << 1,
    PIN_COUPLE_SQL    = 1u << 2,
    PIN_ABI_TRACE     = 1u << 3,
    PIN_TRUNKS        = 1u << 4,
    PIN_INGEST_ONE    = 1u << 5,
    PIN_PROFILE_ING   = 1u << 6,
    PIN_CODE_BRIDGE   = 1u << 7,
    PIN_DB_POOL_SIZE  = 1u << 8,
    PIN_WORKING_SET   = 1u << 9,
    PIN_RECORD_WINDOW = 1u << 10,
    PIN_STREAM_BUDGET = 1u << 11,
    PIN_BATCH_MB      = 1u << 12,
    PIN_NODES_PER_MB  = 1u << 13,
    PIN_PUBLISH_GRAIN = 1u << 14,
};

static bool apply_v1_scope(const lp_json *j, uint32_t obj, os_config_t *c, bool explicit_src,
                           uint32_t *pinned_mask, char *err, size_t err_cap) {
    static const char *const db_keys[] = {
        "conninfo", "host", "hostaddr", "port", "database", "user", "role",
        "sslmode", "sslrootcert", "require_auth", "passfile", "connect_timeout", "pool_size", NULL
    };
    static const char *const path_keys[] = {
        "release", "tier0", "flags", "highway", "chess", "recipes", "grammars",
        "firmware", "chess_firmware", "manifest", "ucd", "syzygy",
        "data", "models", "work", "source", "engine", NULL
    };
    static const char *const rt_keys[] = {
        "threads", "isa", "tier0_branches", "highway_branches",
        "batch_mb", "nodes_per_mb", "publish_grain_bytes", "working_set_bytes",
        "record_window_bytes", "stream_budget_bytes",
        "times", "unbounded", "couple_sql", "abi_trace", "trunks", "ingest_one", "profile_ingest",
        "stack", "exclude_lps", "no_pin", NULL
    };
    static const char *const mcp_keys[] = {
        "host", "port", "origin", "http_port", "token_file", "endpoint", "ingest_logs", "ingest_runs",
        "code_source", "code_ingest", "code_bridge", "code_bridge_language",
        "code_bridge_concepts", "code_hub", "code_nodes", NULL
    };

    uint32_t db = lp_json_get(j, obj, "database");
    if (db != LP_JSON_NONE) {
        if (!check_object_keys(j, db, "database", db_keys, err, err_cap)) return false;
        char hostaddr[256] = "", sslmode[64] = "", sslrootcert[4096] = "", passfile[4096] = "";
        int64_t port = c->db_port, ctimeout = 0, pool = c->db_pool_size;
        if (!json_opt_str(j, db, "conninfo", c->conninfo, sizeof c->conninfo, false, err, err_cap)) return false;
        if (!json_opt_str(j, db, "host", c->db_host, sizeof c->db_host, false, err, err_cap)) return false;
        if (!json_opt_str(j, db, "hostaddr", hostaddr, sizeof hostaddr, false, err, err_cap)) return false;
        if (!json_opt_i64(j, db, "port", &port, 1, 65535, err, err_cap)) return false;
        if (!json_opt_str(j, db, "database", c->db_name, sizeof c->db_name, false, err, err_cap)) return false;
        if (!json_opt_str(j, db, "user", c->db_role, sizeof c->db_role, false, err, err_cap)) return false;
        if (!json_opt_str(j, db, "role", c->db_role, sizeof c->db_role, false, err, err_cap)) return false;
        if (!json_opt_str(j, db, "sslmode", sslmode, sizeof sslmode, false, err, err_cap)) return false;
        if (!json_opt_str(j, db, "sslrootcert", sslrootcert, sizeof sslrootcert, true, err, err_cap)) return false;
        if (!json_opt_str(j, db, "require_auth", c->db_auth, sizeof c->db_auth, false, err, err_cap)) return false;
        if (!json_opt_str(j, db, "passfile", passfile, sizeof passfile, true, err, err_cap)) return false;
        if (!json_opt_i64(j, db, "connect_timeout", &ctimeout, 1, 3600, err, err_cap)) return false;
        if (!json_opt_i64(j, db, "pool_size", &pool, 1, 64, err, err_cap)) return false;
        if (lp_json_get(j, db, "pool_size") != LP_JSON_NONE) *pinned_mask |= PIN_DB_POOL_SIZE;
        c->db_port = (int)port;
        c->db_pool_size = (int)pool;
        if (lp_json_get(j, db, "conninfo") == LP_JSON_NONE && (c->db_host[0] || c->db_name[0] || c->db_role[0])) {
            lp_buf b = { 0 };
            char port_s[16] = "", t_s[16] = "";
            if (c->db_port > 0) snprintf(port_s, sizeof port_s, "%d", c->db_port);
            if (ctimeout > 0) snprintf(t_s, sizeof t_s, "%lld", (long long)ctimeout);
            libpq_append(&b, "host", c->db_host);
            libpq_append(&b, "port", port_s);
            libpq_append(&b, "dbname", c->db_name);
            libpq_append(&b, "user", c->db_role);
            libpq_append(&b, "hostaddr", hostaddr);
            libpq_append(&b, "sslmode", sslmode);
            libpq_append(&b, "sslrootcert", sslrootcert);
            libpq_append(&b, "connect_timeout", t_s);
            libpq_append(&b, "require_auth", c->db_auth);
            libpq_append(&b, "passfile", passfile);
            if (b.n) {
                lp_buf_byte(&b, 0);
                copy_str(c->conninfo, sizeof c->conninfo, (const char *)b.b);
            }
            lp_buf_free(&b);
        }
    }

    uint32_t paths = lp_json_get(j, obj, "paths");
    if (paths != LP_JSON_NONE) {
        if (!check_object_keys(j, paths, "paths", path_keys, err, err_cap)) return false;
        if (!json_opt_str(j, paths, "release", c->release, sizeof c->release, true, err, err_cap)) return false;
        if (!json_opt_str(j, paths, "tier0", c->tier0, sizeof c->tier0, true, err, err_cap)) return false;
        if (!json_opt_str(j, paths, "flags", c->flags, sizeof c->flags, true, err, err_cap)) return false;
        if (!json_opt_str(j, paths, "highway", c->highway, sizeof c->highway, true, err, err_cap)) return false;
        if (!json_opt_str(j, paths, "chess", c->chess, sizeof c->chess, true, err, err_cap)) return false;
        if (!json_opt_str(j, paths, "recipes", c->recipes, sizeof c->recipes, true, err, err_cap)) return false;
        if (!json_opt_str(j, paths, "grammars", c->grammars, sizeof c->grammars, true, err, err_cap)) return false;
        if (!json_opt_str(j, paths, "firmware", c->firmware, sizeof c->firmware, true, err, err_cap)) return false;
        if (!json_opt_str(j, paths, "chess_firmware", c->chess_firmware, sizeof c->chess_firmware, true, err, err_cap)) return false;
        if (!json_opt_str(j, paths, "manifest", c->manifest, sizeof c->manifest, true, err, err_cap)) return false;
        if (!json_opt_str(j, paths, "ucd", c->ucd, sizeof c->ucd, true, err, err_cap)) return false;
        if (!json_opt_str(j, paths, "syzygy", c->syzygy, sizeof c->syzygy, true, err, err_cap)) return false;
        if (!json_opt_str(j, paths, "data", c->data, sizeof c->data, true, err, err_cap)) return false;
        if (!json_opt_str(j, paths, "models", c->models, sizeof c->models, true, err, err_cap)) return false;
        if (!json_opt_str(j, paths, "work", c->work, sizeof c->work, true, err, err_cap)) return false;
        if (!json_opt_str(j, paths, "source", c->source, sizeof c->source, true, err, err_cap)) return false;
        if (!json_opt_str(j, paths, "engine", c->engine, sizeof c->engine, true, err, err_cap)) return false;
    }

    uint32_t rt = lp_json_get(j, obj, "runtime");
    if (rt != LP_JSON_NONE) {
        if (!check_object_keys(j, rt, "runtime", rt_keys, err, err_cap)) return false;
        int64_t threads = c->threads, batch_mb = (int64_t)c->batch_mb, npm = (int64_t)c->nodes_per_mb;
        int64_t pgb = (int64_t)c->publish_grain_bytes, wsb = (int64_t)c->working_set_bytes;
        int64_t rwb = (int64_t)c->record_window_bytes, sbb = (int64_t)c->stream_budget_bytes;
        if (!json_opt_i64(j, rt, "threads", &threads, 0, 1024, err, err_cap)) return false;
        if (!json_opt_str(j, rt, "isa", c->isa, sizeof c->isa, false, err, err_cap)) return false;
        if (!json_opt_str(j, rt, "tier0_branches", c->tier0_branches, sizeof c->tier0_branches, false, err, err_cap)) return false;
        if (!json_opt_str(j, rt, "highway_branches", c->highway_branches, sizeof c->highway_branches, false, err, err_cap)) return false;
        if (!json_opt_i64(j, rt, "batch_mb", &batch_mb, 0, 1048576, err, err_cap)) return false;
        if (lp_json_get(j, rt, "batch_mb") != LP_JSON_NONE) *pinned_mask |= PIN_BATCH_MB;
        if (!json_opt_i64(j, rt, "nodes_per_mb", &npm, 0, 100000000, err, err_cap)) return false;
        if (lp_json_get(j, rt, "nodes_per_mb") != LP_JSON_NONE) *pinned_mask |= PIN_NODES_PER_MB;
        if (!json_opt_i64(j, rt, "publish_grain_bytes", &pgb, 0, INT64_MAX, err, err_cap)) return false;
        if (lp_json_get(j, rt, "publish_grain_bytes") != LP_JSON_NONE) *pinned_mask |= PIN_PUBLISH_GRAIN;
        if (!json_opt_i64(j, rt, "working_set_bytes", &wsb, 0, INT64_MAX, err, err_cap)) return false;
        if (lp_json_get(j, rt, "working_set_bytes") != LP_JSON_NONE) *pinned_mask |= PIN_WORKING_SET;
        if (!json_opt_i64(j, rt, "record_window_bytes", &rwb, 0, INT64_MAX, err, err_cap)) return false;
        if (lp_json_get(j, rt, "record_window_bytes") != LP_JSON_NONE) *pinned_mask |= PIN_RECORD_WINDOW;
        if (!json_opt_i64(j, rt, "stream_budget_bytes", &sbb, 0, INT64_MAX, err, err_cap)) return false;
        if (lp_json_get(j, rt, "stream_budget_bytes") != LP_JSON_NONE) *pinned_mask |= PIN_STREAM_BUDGET;
        if (!json_opt_bool(j, rt, "times", &c->times, err, err_cap)) return false;
        if (lp_json_get(j, rt, "times") != LP_JSON_NONE) *pinned_mask |= PIN_TIMES;
        if (!json_opt_bool(j, rt, "unbounded", &c->unbounded, err, err_cap)) return false;
        if (lp_json_get(j, rt, "unbounded") != LP_JSON_NONE) *pinned_mask |= PIN_UNBOUNDED;
        if (!json_opt_bool(j, rt, "couple_sql", &c->couple_sql, err, err_cap)) return false;
        if (lp_json_get(j, rt, "couple_sql") != LP_JSON_NONE) *pinned_mask |= PIN_COUPLE_SQL;
        if (!json_opt_bool(j, rt, "abi_trace", &c->abi_trace, err, err_cap)) return false;
        if (lp_json_get(j, rt, "abi_trace") != LP_JSON_NONE) *pinned_mask |= PIN_ABI_TRACE;
        if (!json_opt_bool(j, rt, "trunks", &c->trunks, err, err_cap)) return false;
        if (lp_json_get(j, rt, "trunks") != LP_JSON_NONE) *pinned_mask |= PIN_TRUNKS;
        if (!json_opt_bool(j, rt, "ingest_one", &c->ingest_one, err, err_cap)) return false;
        if (lp_json_get(j, rt, "ingest_one") != LP_JSON_NONE) *pinned_mask |= PIN_INGEST_ONE;
        if (!json_opt_bool(j, rt, "profile_ingest", &c->profile_ingest, err, err_cap)) return false;
        if (lp_json_get(j, rt, "profile_ingest") != LP_JSON_NONE) *pinned_mask |= PIN_PROFILE_ING;
        c->threads = (int)threads;
        c->batch_mb = (uint64_t)batch_mb;
        c->nodes_per_mb = (uint64_t)npm;
        c->publish_grain_bytes = (uint64_t)pgb;
        c->working_set_bytes = (uint64_t)wsb;
        c->record_window_bytes = (uint64_t)rwb;
        c->stream_budget_bytes = (uint64_t)sbb;
    }

    uint32_t mcp = lp_json_get(j, obj, "mcp");
    if (mcp != LP_JSON_NONE) {
        if (!check_object_keys(j, mcp, "mcp", mcp_keys, err, err_cap)) return false;
        int64_t mport = c->mcp_port, bconc = c->code_bridge_concepts, chub = c->code_hub, cnodes = c->code_nodes;
        if (!json_opt_str(j, mcp, "host", c->mcp_host, sizeof c->mcp_host, false, err, err_cap)) return false;
        if (!json_opt_i64(j, mcp, "port", &mport, 1, 65535, err, err_cap)) return false;
        if (lp_json_get(j, mcp, "token_file") != LP_JSON_NONE) {
            if (!json_opt_str(j, mcp, "token_file", c->mcp_token_file, sizeof c->mcp_token_file, true, err, err_cap)) return false;
            if (explicit_src && c->mcp_token_file[0]) c->mcp_token_explicit = 1;
        }
        if (!json_opt_str(j, mcp, "ingest_logs", c->mcp_ingest_logs, sizeof c->mcp_ingest_logs, true, err, err_cap)) return false;
        if (!json_opt_str(j, mcp, "ingest_runs", c->mcp_ingest_runs, sizeof c->mcp_ingest_runs, true, err, err_cap)) return false;
        if (!json_opt_str(j, mcp, "code_source", c->code_source, sizeof c->code_source, false, err, err_cap)) return false;
        if (!json_opt_str(j, mcp, "code_ingest", c->code_ingest, sizeof c->code_ingest, true, err, err_cap)) return false;
        if (!json_opt_bool(j, mcp, "code_bridge", &c->code_bridge, err, err_cap)) return false;
        if (lp_json_get(j, mcp, "code_bridge") != LP_JSON_NONE) *pinned_mask |= PIN_CODE_BRIDGE;
        if (!json_opt_str(j, mcp, "code_bridge_language", c->code_bridge_language, sizeof c->code_bridge_language, false, err, err_cap)) return false;
        if (!json_opt_i64(j, mcp, "code_bridge_concepts", &bconc, 1, 99, err, err_cap)) return false;
        if (!json_opt_i64(j, mcp, "code_hub", &chub, 1, INT64_MAX, err, err_cap)) return false;
        if (!json_opt_i64(j, mcp, "code_nodes", &cnodes, 1, INT64_MAX, err, err_cap)) return false;
        c->mcp_port = (int)mport;
        c->code_bridge_concepts = (int)bconc;
        c->code_hub = chub;
        c->code_nodes = cnodes;
    }

    uint32_t svc = lp_json_get(j, obj, "service");
    if (svc != LP_JSON_NONE && lp_json_kind(j, svc) != LP_JSON_OBJECT)
        return cfg_err(err, err_cap, "configuration 'service' section must be a JSON object");

    return true;
}

static bool load_modular_installation(const char *path, const lp_json *client_json, os_config_t *c,
                                      bool explicit_src, char *err, size_t err_cap) {
    size_t len = 0;
    char *txt = read_whole_file(path, &len);
    if (!txt) return cfg_err(err, err_cap, "cannot read installation configuration: %s", path);
    lp_json *j = lp_json_parse(txt, len);
    if (!j) { free(txt); return cfg_err(err, err_cap, "invalid JSON in %s", path); }
    const char *schema = lp_json_get_str(j, LP_JSON_ROOT, "schema", NULL);
    if (!schema || strcmp(schema, "laplace.modular-installation/v1")) {
        lp_json_free(j); free(txt);
        return cfg_err(err, err_cap, "unexpected schema in %s (expected laplace.modular-installation/v1)", path);
    }
    copy_path(c->installation_path, sizeof c->installation_path, path);

    const char *socket = lp_json_get_str(j, LP_JSON_ROOT, "socket", NULL);
    const char *db = lp_json_get_str(j, LP_JSON_ROOT, "database", NULL);
    const char *prefix = lp_json_get_str(j, LP_JSON_ROOT, "prefix", NULL);
    const char *release = lp_json_get_str(j, LP_JSON_ROOT, "release", NULL);
    const char *ucd = lp_json_get_str(j, LP_JSON_ROOT, "ucd", NULL);
    const char *bind = lp_json_get_str(j, LP_JSON_ROOT, "bind", NULL);
    const char *ingest_runs = lp_json_get_str(j, LP_JSON_ROOT, "ingest_runs", NULL);
    const char *token_file = lp_json_get_str(j, LP_JSON_ROOT, "token_file", NULL);
    int64_t port = 5432, threads = 0, batch_mb = 0, http_port = 0;
    lp_json_get_i64(j, LP_JSON_ROOT, "port", &port);
    lp_json_get_i64(j, LP_JSON_ROOT, "threads", &threads);
    lp_json_get_i64(j, LP_JSON_ROOT, "batch_mb", &batch_mb);
    lp_json_get_i64(j, LP_JSON_ROOT, "http_port", &http_port);

    if (socket) copy_str(c->db_host, sizeof c->db_host, socket);
    if (port > 0) c->db_port = (int)port;
    if (db) copy_str(c->db_name, sizeof c->db_name, db);
    if (threads > 0) c->threads = (int)threads;
    if (batch_mb > 0) c->batch_mb = (uint64_t)batch_mb;
    if (ucd) copy_path(c->ucd, sizeof c->ucd, ucd);
    if (bind) copy_str(c->mcp_host, sizeof c->mcp_host, bind);
    if (http_port > 0) c->mcp_port = (int)http_port;
    if (ingest_runs) copy_path(c->mcp_ingest_runs, sizeof c->mcp_ingest_runs, ingest_runs);
    if (!client_json && explicit_src && token_file && *token_file) {
        copy_path(c->mcp_token_file, sizeof c->mcp_token_file, token_file);
        c->mcp_token_explicit = 1;
    }

    if (release && *release) copy_path(c->release, sizeof c->release, release);
    else if (prefix && *prefix) path_join(c->release, sizeof c->release, prefix, "current");

#ifndef _WIN32
    if (client_json && leased_root[0]) {
        char *base = prefix && *prefix ? realpath(prefix, NULL) : NULL;
        size_t len = base ? strlen(base) : 0;
        bool inside = len && !strncmp(leased_root, base, len) && leased_root[len] == '/';
        free(base);
        if (!inside || (release && *release && strcmp(leased_root, c->release))) {
            lp_json_free(j); free(txt);
            return cfg_err(err, err_cap, "client installation does not select the running package");
        }
        copy_path(c->release, sizeof c->release, leased_root);
    }
#endif

    if (c->release[0]) {
        path_join(c->tier0, sizeof c->tier0, c->release, "share/prepared/tier0.bin");
        path_join(c->flags, sizeof c->flags, c->release, "share/prepared/tier0.flags");
        path_join(c->highway, sizeof c->highway, c->release, "share/prepared/tier0.highway");
        path_join(c->chess, sizeof c->chess, c->release, "share/prepared/tier0.chess");
        path_join(c->recipes, sizeof c->recipes, c->release, "share/recipes");
        path_join(c->grammars, sizeof c->grammars, c->release, "share/grammars");
        path_join(c->manifest, sizeof c->manifest, c->release, "share/manifest");
        path_join(c->firmware, sizeof c->firmware, c->release, "share/firmware/program.firmware");
        path_join(c->chess_firmware, sizeof c->chess_firmware, c->release, "share/firmware/chess.firmware");
#ifdef _WIN32
        path_join(c->engine, sizeof c->engine, c->release, "bin/laplace.exe");
#else
        path_join(c->engine, sizeof c->engine, c->release, "bin/laplace");
#endif
    } else {
        const char *t0 = lp_json_get_str(j, LP_JSON_ROOT, "tier0", NULL);
        const char *fl = lp_json_get_str(j, LP_JSON_ROOT, "flags", NULL);
        const char *hw = lp_json_get_str(j, LP_JSON_ROOT, "highway", NULL);
        const char *gr = lp_json_get_str(j, LP_JSON_ROOT, "grammars", NULL);
        if (t0) copy_path(c->tier0, sizeof c->tier0, t0);
        if (fl) copy_path(c->flags, sizeof c->flags, fl);
        if (hw) copy_path(c->highway, sizeof c->highway, hw);
        if (gr) copy_path(c->grammars, sizeof c->grammars, gr);
    }

    const lp_json *cli = client_json;
    uint32_t cli_obj = LP_JSON_ROOT;
    if (!cli) {
        uint32_t op_cli = lp_json_get(j, LP_JSON_ROOT, "operator_client");
        if (op_cli != LP_JSON_NONE && lp_json_kind(j, op_cli) == LP_JSON_OBJECT) {
            cli = j;
            cli_obj = op_cli;
        }
    }

    if (cli) {
        const char *role = lp_json_get_str(cli, cli_obj, "role", NULL);
        const char *peer = lp_json_get_str(j, LP_JSON_ROOT, "role", NULL);
        if (client_json && (!role || !*role || (peer && !strcmp(role, peer)))) {
            lp_json_free(j); free(txt);
            return cfg_err(err, err_cap, "client requires its own database role");
        }
        const char *work = lp_json_get_str(cli, cli_obj, "work", NULL);
        const char *journal = lp_json_get_str(cli, cli_obj, "journal_database", NULL);
        if (journal) {
            if (!*journal || strlen(journal) >= sizeof c->journal_database) {
                lp_json_free(j); free(txt);
                return cfg_err(err, err_cap, "Invalid operator journal database name");
            }
            copy_str(c->journal_database, sizeof c->journal_database, journal);
        }
        const char *data = lp_json_get_str(cli, cli_obj, "data", NULL);
        const char *src = lp_json_get_str(cli, cli_obj, "source", NULL);
        const char *models = lp_json_get_str(cli, cli_obj, "models", NULL);
        if (role) copy_str(c->db_role, sizeof c->db_role, role);
        if (work) copy_path(c->work, sizeof c->work, work);
        if (data) copy_path(c->data, sizeof c->data, data);
        if (src) copy_path(c->source, sizeof c->source, src);
        if (models) copy_path(c->models, sizeof c->models, models);

        lp_buf b = { 0 };
        char port_s[16] = "";
        if (c->db_port > 0) snprintf(port_s, sizeof port_s, "%d", c->db_port);
        libpq_append(&b, "host", c->db_host);
        libpq_append(&b, "port", port_s);
        libpq_append(&b, "dbname", c->db_name);
        libpq_append(&b, "user", c->db_role);

        uint32_t conn_obj = lp_json_get(cli, cli_obj, "connection");
        if (conn_obj != LP_JSON_NONE && lp_json_kind(cli, conn_obj) == LP_JSON_OBJECT) {
            static const char *const allowed_conn[] = {
                "hostaddr", "sslmode", "sslrootcert", "passfile", "connect_timeout", "require_auth", NULL
            };
            if (!check_object_keys(cli, conn_obj, "connection", allowed_conn, err, err_cap)) {
                lp_buf_free(&b); lp_json_free(j); free(txt);
                return false;
            }
            const char *auth = lp_json_get_str(cli, conn_obj, "require_auth", NULL);
            if (auth) copy_str(c->db_auth, sizeof c->db_auth, auth);
#ifdef _WIN32
            const char *sslmode = lp_json_get_str(cli, conn_obj, "sslmode", NULL);
            if (auth && strcmp(auth, "sspi")) {
                lp_buf_free(&b); lp_json_free(j); free(txt);
                return cfg_err(err, err_cap, "explicit Windows client require_auth must be 'sspi'");
            }
            if (!sslmode || strcmp(sslmode, "verify-full")) {
                lp_buf_free(&b); lp_json_free(j); free(txt);
                return cfg_err(err, err_cap, "Windows network client requires sslmode='verify-full'");
            }
#endif
            for (uint32_t i = 0; i < lp_json_count(cli, conn_obj); i++) {
                const char *k = lp_json_key(cli, conn_obj, i);
                uint32_t vnode = lp_json_item(cli, conn_obj, i);
                if (lp_json_kind(cli, vnode) == LP_JSON_STRING) {
                    const char *sv = lp_json_string(cli, vnode, NULL);
                    libpq_append(&b, k, sv);
                } else if (lp_json_kind(cli, vnode) == LP_JSON_NUMBER) {
                    int64_t iv = 0;
                    if (lp_json_integer(cli, vnode, &iv)) {
                        char nbuf[32];
                        snprintf(nbuf, sizeof nbuf, "%lld", (long long)iv);
                        libpq_append(&b, k, nbuf);
                    }
                }
            }
        }
        if (b.n) {
            lp_buf_byte(&b, 0);
            copy_str(c->conninfo, sizeof c->conninfo, (const char *)b.b);
        }
        lp_buf_free(&b);
    } else {
        const char *conn_str = lp_json_get_str(j, LP_JSON_ROOT, "connection", NULL);
        const char *role = lp_json_get_str(j, LP_JSON_ROOT, "role", NULL);
        const char *state = lp_json_get_str(j, LP_JSON_ROOT, "state", NULL);
        if (role) copy_str(c->db_role, sizeof c->db_role, role);
        if (state && !c->work[0]) copy_path(c->work, sizeof c->work, state);
        if (conn_str && *conn_str) copy_str(c->conninfo, sizeof c->conninfo, conn_str);
    }

    lp_json_free(j);
    free(txt);
    return true;
}

static bool load_json_config(const char *path, const char *profile_name, os_config_t *c,
                             bool explicit_src, uint32_t *pinned_mask, char *err, size_t err_cap) {
    size_t len = 0;
    char *txt = read_whole_file(path, &len);
    if (!txt) return cfg_err(err, err_cap, "cannot read configuration file: %s", path);
    lp_json *j = lp_json_parse(txt, len);
    if (!j || lp_json_kind(j, LP_JSON_ROOT) != LP_JSON_OBJECT) {
        if (j) lp_json_free(j);
        free(txt);
        return cfg_err(err, err_cap, "invalid JSON configuration: %s", path);
    }
    const char *schema = lp_json_get_str(j, LP_JSON_ROOT, "schema", NULL);
    if (!schema) {
        lp_json_free(j); free(txt);
        return cfg_err(err, err_cap, "configuration %s is missing required 'schema'", path);
    }
    copy_path(c->config_path, sizeof c->config_path, path);

    if (!strcmp(schema, "laplace.config/v1")) {
        static const char *const root_keys[] = {
            "schema", "default_profile", "database", "paths", "runtime", "mcp", "service", "profiles", NULL
        };
        if (!check_object_keys(j, LP_JSON_ROOT, "root", root_keys, err, err_cap)) {
            lp_json_free(j); free(txt); return false;
        }
        if (!apply_v1_scope(j, LP_JSON_ROOT, c, explicit_src, pinned_mask, err, err_cap)) {
            lp_json_free(j); free(txt); return false;
        }
        const char *want_prof = (profile_name && *profile_name) ? profile_name
            : (getenv("LAPLACE_PROFILE") && *getenv("LAPLACE_PROFILE")) ? getenv("LAPLACE_PROFILE")
            : lp_json_get_str(j, LP_JSON_ROOT, "default_profile", NULL);
        if (want_prof && *want_prof) {
            uint32_t profs = lp_json_get(j, LP_JSON_ROOT, "profiles");
            uint32_t prof = (profs != LP_JSON_NONE && lp_json_kind(j, profs) == LP_JSON_OBJECT)
                ? lp_json_get(j, profs, want_prof) : LP_JSON_NONE;
            if (prof == LP_JSON_NONE || lp_json_kind(j, prof) != LP_JSON_OBJECT) {
                lp_json_free(j); free(txt);
                return cfg_err(err, err_cap, "unknown profile '%s' in %s", want_prof, path);
            }
            static const char *const prof_keys[] = { "database", "paths", "runtime", "mcp", "service", NULL };
            if (!check_object_keys(j, prof, want_prof, prof_keys, err, err_cap) ||
                !apply_v1_scope(j, prof, c, explicit_src, pinned_mask, err, err_cap)) {
                lp_json_free(j); free(txt); return false;
            }
            copy_str(c->profile, sizeof c->profile, want_prof);
        }
        lp_json_free(j); free(txt);
        return true;
    }

    if (!strcmp(schema, "laplace.modular-client/v1")) {
        const char *inst = lp_json_get_str(j, LP_JSON_ROOT, "installation", NULL);
        if (!inst || !*inst) {
            lp_json_free(j); free(txt);
            return cfg_err(err, err_cap, "client configuration %s is missing 'installation'", path);
        }
        char inst_path[4096];
        copy_path(inst_path, sizeof inst_path, inst);
        bool ok = load_modular_installation(inst_path, j, c, explicit_src, err, err_cap);
        lp_json_free(j); free(txt);
        return ok;
    }

    if (!strcmp(schema, "laplace.modular-installation/v1")) {
        lp_json_free(j); free(txt);
        return load_modular_installation(path, NULL, c, explicit_src, err, err_cap);
    }

    lp_json_free(j); free(txt);
    return cfg_err(err, err_cap, "unsupported configuration schema '%s' in %s", schema, path);
}

static bool probe_candidate(const char *path, char *out, size_t cap) {
    if (!path || !*path) return false;
    char norm[4096];
    copy_path(norm, sizeof norm, path);
    if (os_exists(norm) && !os_is_dir(norm)) {
        copy_path(out, cap, norm);
        return true;
    }
    return false;
}

static bool discover_config_file(const EnvMap *me, char *out, size_t cap) {
    out[0] = 0;
    char cand[4096];
    const char *xdg = getenv("XDG_CONFIG_HOME");
    if (xdg && *xdg) {
        path_join(cand, sizeof cand, xdg, "laplace/laplace.json"); if (probe_candidate(cand, out, cap)) return true;
        path_join(cand, sizeof cand, xdg, "laplace/client.json"); if (probe_candidate(cand, out, cap)) return true;
    }
    const char *home = getenv("HOME");
    if (!home || !*home) home = getenv("USERPROFILE");
    if (home && *home) {
        path_join(cand, sizeof cand, home, ".config/laplace/laplace.json"); if (probe_candidate(cand, out, cap)) return true;
        path_join(cand, sizeof cand, home, ".config/laplace/client.json"); if (probe_candidate(cand, out, cap)) return true;
    }
#ifdef _WIN32
    const char *appdata = getenv("APPDATA");
    if (appdata && *appdata) {
        path_join(cand, sizeof cand, appdata, "Laplace/laplace.json"); if (probe_candidate(cand, out, cap)) return true;
        path_join(cand, sizeof cand, appdata, "Laplace/client.json"); if (probe_candidate(cand, out, cap)) return true;
    }
    const char *localapp = getenv("LOCALAPPDATA");
    if (localapp && *localapp) {
        path_join(cand, sizeof cand, localapp, "Laplace/laplace.json"); if (probe_candidate(cand, out, cap)) return true;
        path_join(cand, sizeof cand, localapp, "Laplace/client.json"); if (probe_candidate(cand, out, cap)) return true;
    }
#endif
    const char *data_root = getenv("LAPLACE_DATA_ROOT");
    if (!data_root || !*data_root) data_root = envmap_get(me, "LAPLACE_DATA_ROOT");
    if (data_root && *data_root) {
        path_join(cand, sizeof cand, data_root, "clients/laplace/laplace.json"); if (probe_candidate(cand, out, cap)) return true;
        path_join(cand, sizeof cand, data_root, "clients/laplace/client.json"); if (probe_candidate(cand, out, cap)) return true;
    }
#ifdef _WIN32
    const char *pd = getenv("ProgramData");
    if (pd && *pd) {
        path_join(cand, sizeof cand, pd, "Laplace/laplace.json"); if (probe_candidate(cand, out, cap)) return true;
    }
#else
    if (probe_candidate("/etc/laplace/laplace.json", out, cap)) return true;
    if (probe_candidate("/etc/laplace/client.json", out, cap)) return true;
    if (probe_candidate("/etc/laplace/modular.json", out, cap)) return true;
#endif
    return false;
}

static void detect_bundle_or_checkout(os_config_t *c, const EnvMap *me) {
    char exe[4096] = "", exe_dir[4096] = "", parent[4096] = "", probe[4096] = "";
    if (os_self_exe(exe, sizeof exe) > 0) {
        copy_path(c->executable, sizeof c->executable, exe);
        path_dirname(exe, exe_dir, sizeof exe_dir);
        path_dirname(exe_dir, parent, sizeof parent);
        /* Managed publish places the Engine next to the application. Prefer
           this component's resources even when its parent is another app. */
        path_join(probe, sizeof probe, exe_dir, "share/laplace/tier0.bin");
        if (os_exists(probe)) copy_path(parent, sizeof parent, exe_dir);
    }

    bool is_bundle = false;
    if (parent[0]) {
        path_join(probe, sizeof probe, parent, "package.json");
        if (os_exists(probe)) is_bundle = true;
        if (!is_bundle) {
            path_join(probe, sizeof probe, parent, "share/prepared/tier0.bin");
            if (os_exists(probe)) is_bundle = true;
        }
        if (!is_bundle) {
            path_join(probe, sizeof probe, parent, "share/laplace/tier0.bin");
            if (os_exists(probe)) is_bundle = true;
        }
    }

    if (is_bundle) {
        copy_path(c->bundle_root, sizeof c->bundle_root, parent);
        copy_path(c->release, sizeof c->release, parent);
        const char *prep = "share/prepared";
        path_join(probe, sizeof probe, parent, "share/prepared/tier0.bin");
        if (!os_exists(probe)) prep = "share/laplace";

        path_join(probe, sizeof probe, parent, prep);
        char f[4096];
        path_join(f, sizeof f, probe, "tier0.bin"); if (os_exists(f)) copy_path(c->tier0, sizeof c->tier0, f);
        path_join(f, sizeof f, probe, "tier0.flags"); if (os_exists(f)) copy_path(c->flags, sizeof c->flags, f);
        path_join(f, sizeof f, probe, "tier0.highway");
        if (os_exists(f)) copy_path(c->highway, sizeof c->highway, f);
        else { path_join(f, sizeof f, probe, "highway.bin"); if (os_exists(f)) copy_path(c->highway, sizeof c->highway, f); }
        path_join(f, sizeof f, probe, "tier0.chess"); if (os_exists(f)) copy_path(c->chess, sizeof c->chess, f);

        path_join(f, sizeof f, parent, "share/recipes"); if (os_is_dir(f)) copy_path(c->recipes, sizeof c->recipes, f);
        else { path_join(f, sizeof f, parent, "share/laplace/recipes"); if (os_is_dir(f)) copy_path(c->recipes, sizeof c->recipes, f); }

        path_join(f, sizeof f, parent, "share/grammars"); if (os_is_dir(f)) copy_path(c->grammars, sizeof c->grammars, f);
        else { path_join(f, sizeof f, parent, "grammars"); if (os_is_dir(f)) copy_path(c->grammars, sizeof c->grammars, f); }

        path_join(f, sizeof f, parent, "share/manifest"); if (os_is_dir(f)) copy_path(c->manifest, sizeof c->manifest, f);
        else { path_join(f, sizeof f, parent, "share/laplace/manifest"); if (os_is_dir(f)) copy_path(c->manifest, sizeof c->manifest, f); }

        path_join(f, sizeof f, parent, "share/firmware/program.firmware"); if (os_exists(f)) copy_path(c->firmware, sizeof c->firmware, f);
        else { path_join(f, sizeof f, parent, "share/laplace/firmware/program.firmware"); if (os_exists(f)) copy_path(c->firmware, sizeof c->firmware, f); }

        path_join(f, sizeof f, parent, "share/firmware/chess.firmware"); if (os_exists(f)) copy_path(c->chess_firmware, sizeof c->chess_firmware, f);
        else { path_join(f, sizeof f, parent, "share/laplace/firmware/chess.firmware"); if (os_exists(f)) copy_path(c->chess_firmware, sizeof c->chess_firmware, f); }

#ifdef _WIN32
        path_join(f, sizeof f, exe_dir, "laplace.exe");
#else
        path_join(f, sizeof f, exe_dir, "laplace");
#endif
        if (os_exists(f)) copy_path(c->engine, sizeof c->engine, f);
        return;
    }

    /* Un-packaged build-tree binary: prefer live checkout assets & machine.env work/build roots when present. */
    const char *src_root = c->source[0] ? c->source : envmap_get(me, "LAPLACE_SRC");
    const char *work_root = envmap_get(me, "LAPLACE_WORK");
    const char *build_root = envmap_get(me, "LAPLACE_BUILD");
    char f[4096];
    if (src_root && *src_root) {
        if (!c->source[0]) copy_path(c->source, sizeof c->source, src_root);
        path_join(f, sizeof f, src_root, "Laplace-Engine/recipes");
        if (os_is_dir(f)) copy_path(c->recipes, sizeof c->recipes, f);
        path_join(f, sizeof f, src_root, "Laplace-Engine/firmware/program.firmware");
        if (os_exists(f)) copy_path(c->firmware, sizeof c->firmware, f);
        path_join(f, sizeof f, src_root, "Laplace-Engine/firmware/chess.firmware");
        if (os_exists(f)) copy_path(c->chess_firmware, sizeof c->chess_firmware, f);
        path_join(f, sizeof f, src_root, "Laplace-Native/manifest");
        if (os_is_dir(f)) copy_path(c->manifest, sizeof c->manifest, f);
    }
    if (work_root && *work_root) {
        if (!c->work[0]) copy_path(c->work, sizeof c->work, work_root);
        path_join(f, sizeof f, work_root, "tier0/tier0.bin");
        if (os_exists(f)) copy_path(c->tier0, sizeof c->tier0, f);
        path_join(f, sizeof f, work_root, "tier0/tier0.flags");
        if (os_exists(f)) copy_path(c->flags, sizeof c->flags, f);
        path_join(f, sizeof f, work_root, "tier0/tier0.highway");
        if (os_exists(f)) copy_path(c->highway, sizeof c->highway, f);
        path_join(f, sizeof f, work_root, "tier0/tier0.chess");
        if (os_exists(f)) copy_path(c->chess, sizeof c->chess, f);
    }
    if (build_root && *build_root) {
        path_join(f, sizeof f, build_root, "grammars");
        if (os_is_dir(f)) copy_path(c->grammars, sizeof c->grammars, f);
#ifdef _WIN32
        path_join(f, sizeof f, build_root, "Laplace-Engine/icx-release/laplace.exe");
#else
        path_join(f, sizeof f, build_root, "Laplace-Engine/icx-release/laplace");
#endif
        if (os_exists(f)) copy_path(c->engine, sizeof c->engine, f);
    }
    if (exe_dir[0]) {
#ifdef _WIN32
        path_join(f, sizeof f, exe_dir, "laplace.exe");
#else
        path_join(f, sizeof f, exe_dir, "laplace");
#endif
        if (os_exists(f)) copy_path(c->engine, sizeof c->engine, f);
    }
}

static void apply_env_str(char *dst, size_t cap, const char *env_name, bool is_path, bool explicit_cfg) {
    if (explicit_cfg && dst[0]) return;
    const char *v = getenv(env_name);
    if (!v || !*v) return;
    if (is_path) copy_path(dst, cap, v);
    else copy_str(dst, cap, v);
}

static void apply_env_u64(uint64_t *dst, const char *env_name, bool pinned) {
    if (pinned) return;
    const char *v = getenv(env_name);
    if (!v || !*v) return;
    char *end = NULL;
    unsigned long long x = strtoull(v, &end, 10);
    if (end && end != v && !*end) *dst = (uint64_t)x;
}

static void apply_env_flag(int *dst, const char *env_name, bool pinned) {
    if (pinned) return;
    const char *v = getenv(env_name);
    if (!v || !*v) return;
    if (!strcmp(v, "0") || !strcasecmp(v, "false")) *dst = 0;
    else *dst = 1;
}

static bool os_config_init_locked(const char *explicit_path, const char *profile_name, char *err, size_t err_cap) {
#ifndef _WIN32
    if (!acquire_runtime_lease(err, err_cap)) return false;
#endif
    os_config_t next;
    memset(&next, 0, sizeof next);
    uint32_t pinned_mask = 0;
    next.db_port = 5432;
    next.db_pool_size = 0;
    next.batch_mb = 1024;
    next.mcp_port = 5188;
    copy_str(next.mcp_host, sizeof next.mcp_host, "127.0.0.1");
    copy_str(next.code_source, sizeof next.code_source, "Laplace Workspace");
    copy_str(next.code_bridge_language, sizeof next.code_bridge_language, "en");
    next.code_bridge_concepts = 2;
    /* A high posting count is not evidence against a file. The indexed
     * walk stops at its fixed point unless a caller declares a bound. */
    next.code_hub = -1;
    next.code_nodes = INT64_MAX;

    EnvMap me = { 0 };
    bool isolated = false;
    load_machine_env(&me, next.machine_env_path, sizeof next.machine_env_path, &isolated);

    const char *env_cfg = getenv("LAPLACE_CONFIG");
    const char *env_client_cfg = getenv("LAPLACE_CLIENT_CONFIG");
    bool is_explicit = false;
    char chosen[4096] = "";

    if (explicit_path && *explicit_path) {
        copy_path(chosen, sizeof chosen, explicit_path);
        is_explicit = true;
        copy_str(next.config_source, sizeof next.config_source, "cli");
    } else if (env_cfg && *env_cfg) {
        copy_path(chosen, sizeof chosen, env_cfg);
        is_explicit = true;
        copy_str(next.config_source, sizeof next.config_source, "env");
    } else if (env_client_cfg && *env_client_cfg) {
        copy_path(chosen, sizeof chosen, env_client_cfg);
        copy_str(next.config_source, sizeof next.config_source, "client.json");
    } else if (!isolated && discover_config_file(&me, chosen, sizeof chosen)) {
        copy_str(next.config_source, sizeof next.config_source,
                 strstr(chosen, "client.json") ? "client.json" : "laplace.json");
    }

    if (chosen[0]) {
        if (!load_json_config(chosen, profile_name, &next, is_explicit, &pinned_mask, err, err_cap)) {
            envmap_free(&me);
            return false;
        }
    } else if (profile_name && *profile_name) {
        envmap_free(&me);
        return cfg_err(err, err_cap, "profile '%s' requested but no configuration file was found", profile_name);
    }

    next.explicit_config = is_explicit ? 1 : 0;

    /* Fill data/models/source/ucd/work from machine.env when not supplied by JSON. */
    if (!next.data[0] && envmap_get(&me, "LAPLACE_DATA")) copy_path(next.data, sizeof next.data, envmap_get(&me, "LAPLACE_DATA"));
    if (!next.models[0] && envmap_get(&me, "LAPLACE_MODELS")) copy_path(next.models, sizeof next.models, envmap_get(&me, "LAPLACE_MODELS"));
    if (!next.source[0] && envmap_get(&me, "LAPLACE_SRC")) copy_path(next.source, sizeof next.source, envmap_get(&me, "LAPLACE_SRC"));
    if (!next.work[0] && envmap_get(&me, "LAPLACE_WORK")) copy_path(next.work, sizeof next.work, envmap_get(&me, "LAPLACE_WORK"));
    if (!next.ucd[0] && envmap_get(&me, "LAPLACE_UCD")) copy_path(next.ucd, sizeof next.ucd, envmap_get(&me, "LAPLACE_UCD"));
    if (!next.ucd[0] && next.data[0]) path_join(next.ucd, sizeof next.ucd, next.data, "UCD");

    /* Executable bundle or developer checkout discovery (skipped for paths explicitly pinned by --config). */
    if (!is_explicit) {
        detect_bundle_or_checkout(&next, &me);
    } else if (os_self_exe(next.executable, sizeof next.executable) > 0) {
        os_slashes(next.executable);
    }

    if (!next.config_source[0]) {
        if (next.bundle_root[0]) copy_str(next.config_source, sizeof next.config_source, "bundle");
        else if (next.machine_env_path[0]) copy_str(next.config_source, sizeof next.config_source, "machine.env");
        else copy_str(next.config_source, sizeof next.config_source, "defaults");
    }

    /* Apply explicit process environment variable overrides (except fields pinned by explicit --config). */
    apply_env_str(next.conninfo, sizeof next.conninfo, "LAPLACE_CONNINFO", false, is_explicit);
    apply_env_str(next.tier0, sizeof next.tier0, "LAPLACE_TIER0", true, is_explicit);
    apply_env_str(next.flags, sizeof next.flags, "LAPLACE_FLAGS", true, is_explicit);
    apply_env_str(next.highway, sizeof next.highway, "LAPLACE_HIGHWAY", true, is_explicit);
    apply_env_str(next.chess, sizeof next.chess, "LAPLACE_CHESS", true, is_explicit);
    apply_env_str(next.recipes, sizeof next.recipes, "LAPLACE_RECIPES", true, is_explicit);
    apply_env_str(next.grammars, sizeof next.grammars, "LAPLACE_GRAMMARS", true, is_explicit);
    apply_env_str(next.firmware, sizeof next.firmware, "LAPLACE_FIRMWARE", true, is_explicit);
    apply_env_str(next.chess_firmware, sizeof next.chess_firmware, "LAPLACE_CHESS_FIRMWARE", true, is_explicit);
    apply_env_str(next.manifest, sizeof next.manifest, "LAPLACE_MANIFEST", true, is_explicit);
    apply_env_str(next.ucd, sizeof next.ucd, "LAPLACE_UCD", true, is_explicit);
    apply_env_str(next.syzygy, sizeof next.syzygy, "LAPLACE_SYZYGY", true, is_explicit);
    apply_env_str(next.data, sizeof next.data, "LAPLACE_DATA", true, is_explicit);
    apply_env_str(next.models, sizeof next.models, "LAPLACE_MODELS", true, is_explicit);
    apply_env_str(next.work, sizeof next.work, "LAPLACE_WORK", true, is_explicit);
    if (!next.work[0]) apply_env_str(next.work, sizeof next.work, "LAPLACE_WORK_ROOT", true, is_explicit);
    apply_env_str(next.source, sizeof next.source, "LAPLACE_SRC", true, is_explicit);
    apply_env_str(next.engine, sizeof next.engine, "LAPLACE_ENGINE", true, is_explicit);

    apply_env_str(next.isa, sizeof next.isa, "LAPLACE_ISA", false, is_explicit);
    apply_env_str(next.tier0_branches, sizeof next.tier0_branches, "LAPLACE_TIER0_PROFILE", false, is_explicit);
    apply_env_str(next.tier0_branches, sizeof next.tier0_branches, "LAPLACE_TIER0_BRANCHES", false, is_explicit);
    apply_env_str(next.highway_branches, sizeof next.highway_branches, "LAPLACE_HIGHWAY_PROFILE", false, is_explicit);
    apply_env_str(next.highway_branches, sizeof next.highway_branches, "LAPLACE_HIGHWAY_BRANCHES", false, is_explicit);

    {
        uint64_t pool = 0;
        apply_env_u64(&pool, "LAPLACE_DB_POOL_SIZE", is_explicit);
        if (pool > 0) next.db_pool_size = (int)pool;
    }
    apply_env_u64(&next.batch_mb, "LAPLACE_BATCH_MB", is_explicit);
    apply_env_u64(&next.nodes_per_mb, "LAPLACE_NODES_PER_MB", is_explicit);
    apply_env_u64(&next.publish_grain_bytes, "LAPLACE_PUBLISH_GRAIN_BYTES", is_explicit);
    {
        uint64_t dp = (uint64_t)(next.db_pool_size > 0 ? next.db_pool_size : 0);
        apply_env_u64(&dp, "LAPLACE_DB_POOL_SIZE", is_explicit && (pinned_mask & PIN_DB_POOL_SIZE));
        if (dp > 0 && dp <= 64) next.db_pool_size = (int)dp;
    }
    apply_env_u64(&next.batch_mb, "LAPLACE_BATCH_MB", is_explicit && (pinned_mask & PIN_BATCH_MB));
    apply_env_u64(&next.nodes_per_mb, "LAPLACE_NODES_PER_MB", is_explicit && (pinned_mask & PIN_NODES_PER_MB));
    apply_env_u64(&next.publish_grain_bytes, "LAPLACE_PUBLISH_GRAIN_BYTES", is_explicit && (pinned_mask & PIN_PUBLISH_GRAIN));
    apply_env_u64(&next.working_set_bytes, "LAPLACE_WORKING_SET_BYTES", is_explicit && (pinned_mask & PIN_WORKING_SET));
    apply_env_u64(&next.record_window_bytes, "LAPLACE_RECORD_WINDOW_BYTES", is_explicit && (pinned_mask & PIN_RECORD_WINDOW));
    apply_env_u64(&next.stream_budget_bytes, "LAPLACE_STREAM_BUDGET_BYTES", is_explicit && (pinned_mask & PIN_STREAM_BUDGET));

    apply_env_flag(&next.times, "LAPLACE_TIMES", is_explicit && (pinned_mask & PIN_TIMES));
    apply_env_flag(&next.unbounded, "LAPLACE_UNBOUNDED", is_explicit && (pinned_mask & PIN_UNBOUNDED));
    apply_env_flag(&next.couple_sql, "LAPLACE_COUPLE_SQL", is_explicit && (pinned_mask & PIN_COUPLE_SQL));
    apply_env_flag(&next.abi_trace, "LAPLACE_ABI_TRACE", is_explicit && (pinned_mask & PIN_ABI_TRACE));
    apply_env_flag(&next.trunks, "LAPLACE_TRUNKS", is_explicit && (pinned_mask & PIN_TRUNKS));
    apply_env_flag(&next.ingest_one, "LAPLACE_INGEST_ONE", is_explicit && (pinned_mask & PIN_INGEST_ONE));
    apply_env_flag(&next.profile_ingest, "LAPLACE_PROFILE_INGEST", is_explicit && (pinned_mask & PIN_PROFILE_ING));

    apply_env_str(next.mcp_host, sizeof next.mcp_host, "LAPLACE_MCP_HOST", false, is_explicit);
    {
        uint64_t mp = 0;
        apply_env_u64(&mp, "LAPLACE_MCP_PORT", is_explicit && next.mcp_port > 0);
        if (mp > 0 && mp <= 65535) next.mcp_port = (int)mp;
    }
    apply_env_str(next.mcp_ingest_logs, sizeof next.mcp_ingest_logs, "LAPLACE_INGEST_LOGS", true, is_explicit);
    apply_env_str(next.mcp_ingest_runs, sizeof next.mcp_ingest_runs, "LAPLACE_INGEST_RUNS", true, is_explicit);
    apply_env_str(next.code_source, sizeof next.code_source, "LAPLACE_CODE_SOURCE", false, is_explicit);
    apply_env_str(next.code_ingest, sizeof next.code_ingest, "LAPLACE_CODE_INGEST", true, is_explicit);
    apply_env_flag(&next.code_bridge, "LAPLACE_CODE_BRIDGE", is_explicit && (pinned_mask & PIN_CODE_BRIDGE));
    apply_env_str(next.code_bridge_language, sizeof next.code_bridge_language, "LAPLACE_CODE_BRIDGE_LANGUAGE", false, is_explicit);
    {
        uint64_t tmp = 0;
        apply_env_u64(&tmp, "LAPLACE_CODE_BRIDGE_CONCEPTS", is_explicit && next.code_bridge_concepts > 0);
        if (tmp >= 1 && tmp <= 99) next.code_bridge_concepts = (int)tmp;
        tmp = 0; apply_env_u64(&tmp, "LAPLACE_CODE_HUB", is_explicit && next.code_hub > 0);
        if (tmp > 0) next.code_hub = (int64_t)tmp;
        tmp = 0; apply_env_u64(&tmp, "LAPLACE_CODE_NODES", is_explicit && next.code_nodes > 0);
        if (tmp > 0) next.code_nodes = (int64_t)tmp;
    }

    if (!next.syzygy[0] && next.data[0]) path_join(next.syzygy, sizeof next.syzygy, next.data, "Games/Chess/syzygy");

    /* Push resolved cache/branch/ISA slots into Laplace-Native in-memory (no _putenv_s). */
    lp_configure_caches(next.tier0, next.flags, next.highway, next.chess, is_explicit ? 1 : 0);
    lp_configure_branches(next.tier0_branches, next.highway_branches, is_explicit ? 1 : 0);
    lp_configure_isa(next.isa, is_explicit ? 1 : 0);

    if (explicit_path && *explicit_path && next.config_path[0]) {
        setenv("LAPLACE_CONFIG", next.config_path, 1);
        if (next.profile[0]) setenv("LAPLACE_PROFILE", next.profile, 1);
        else {
#ifdef _WIN32
            _putenv_s("LAPLACE_PROFILE", "");
#else
            unsetenv("LAPLACE_PROFILE");
#endif
        }
    }

    g_cfg = next;
    g_cfg_ready = 1;
    envmap_free(&me);
    return true;
}

bool os_config_init(const char *explicit_path, const char *profile_name, char *err, size_t err_cap) {
    if (err && err_cap) err[0] = 0;
    pthread_mutex_lock(&g_cfg_mu);
    bool ok = os_config_init_locked(explicit_path, profile_name, err, err_cap);
    pthread_mutex_unlock(&g_cfg_mu);
    return ok;
}

const os_config_t *os_config(void) {
    pthread_mutex_lock(&g_cfg_mu);
    if (!g_cfg_ready) {
        char err[256] = "";
        os_config_init_locked(NULL, NULL, err, sizeof err);
    }
    pthread_mutex_unlock(&g_cfg_mu);
    return &g_cfg;
}

const char *os_config_var(const char *name) {
    if (!name || !*name) return NULL;
    const os_config_t *c = os_config();
    const char *slot = NULL;
    if (!strcmp(name, "LAPLACE_DATA")) slot = c->data;
    else if (!strcmp(name, "LAPLACE_MODELS")) slot = c->models;
    else if (!strcmp(name, "LAPLACE_SRC")) slot = c->source;
    else if (!strcmp(name, "LAPLACE_WORK") || !strcmp(name, "LAPLACE_WORK_ROOT")) slot = c->work;
    else if (!strcmp(name, "LAPLACE_UCD")) slot = c->ucd;
    else if (!strcmp(name, "LAPLACE_RECIPES")) slot = c->recipes;
    else if (!strcmp(name, "LAPLACE_GRAMMARS")) slot = c->grammars;
    else if (!strcmp(name, "LAPLACE_MANIFEST")) slot = c->manifest;
    else if (!strcmp(name, "LAPLACE_FIRMWARE")) slot = c->firmware;
    else if (!strcmp(name, "LAPLACE_SYZYGY")) slot = c->syzygy;
    else if (!strcmp(name, "LAPLACE_TIER0")) slot = c->tier0;
    else if (!strcmp(name, "LAPLACE_HIGHWAY")) slot = c->highway;
    else if (!strcmp(name, "LAPLACE_CONNINFO")) slot = c->conninfo;
    else if (!strcmp(name, "LAPLACE_INGEST_APP_DATABASE")) slot = c->journal_database;

    if (c->explicit_config && slot && *slot) return slot;
    const char *env = getenv(name);
    if (env && *env) return env;
    if (slot && *slot) return slot;
    if (!strcmp(name, "HOME")) {
        const char *up = getenv("USERPROFILE");
        if (up && *up) return up;
    }
    return NULL;
}

const char *os_config_resolve_conninfo(const char *arg, char *out, size_t cap) {
    if (!out || !cap) return arg ? arg : "";
    const os_config_t *c = os_config();
    if (!arg || !*arg) {
        copy_str(out, cap, c->conninfo);
        return out;
    }
    if (strchr(arg, '=') || !strncmp(arg, "postgres://", 11) || !strncmp(arg, "postgresql://", 13)) {
        copy_str(out, cap, arg);
        return out;
    }
    /* Bare database name: merge onto configured conninfo while preserving host/port/user/TLS/SSPI. */
    const char *base = c->conninfo;
    lp_buf b = { 0 };
    bool replaced = false;
    const char *p = base;
    while (p && *p) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p) break;
        const char *ks = p;
        while (*p && *p != '=' && !isspace((unsigned char)*p)) p++;
        size_t kl = (size_t)(p - ks);
        while (*p && isspace((unsigned char)*p)) p++;
        if (*p != '=') {
            while (*p && !isspace((unsigned char)*p)) p++;
            continue;
        }
        p++;
        while (*p && isspace((unsigned char)*p)) p++;
        const char *vs = p;
        if (*p == '\'') {
            p++;
            while (*p) {
                if (*p == '\\' && p[1]) p += 2;
                else if (*p == '\'') { p++; break; }
                else p++;
            }
        } else {
            while (*p && !isspace((unsigned char)*p)) p++;
        }
        size_t vl = (size_t)(p - vs);
        if (kl == 6 && !strncmp(ks, "dbname", 6)) {
            libpq_append(&b, "dbname", arg);
            replaced = true;
        } else {
            if (b.n) lp_buf_byte(&b, ' ');
            lp_buf_str(&b, ks, kl);
            lp_buf_byte(&b, '=');
            lp_buf_str(&b, vs, vl);
        }
    }
    if (!replaced) libpq_append(&b, "dbname", arg);
    lp_buf_byte(&b, 0);
    copy_str(out, cap, (const char *)b.b);
    lp_buf_free(&b);
    return out;
}

static void json_kv(lp_buf *out, const char *key, const char *val, bool *first) {
    lp_json_key_out(out, key, first);
    lp_json_cstr(out, val ? val : "");
}

void os_config_where_json(const char *implementation, lp_buf *out) {
    const os_config_t *c = os_config();
    bool first = true;
    lp_buf_byte(out, '{');
    json_kv(out, "implementation", implementation ? implementation : "laplace", &first);
    json_kv(out, "config_source", c->config_source, &first);
    json_kv(out, "configuration", c->config_path, &first);
    json_kv(out, "installation", c->installation_path, &first);
    json_kv(out, "machine_env", c->machine_env_path, &first);
    if (c->profile[0]) json_kv(out, "profile", c->profile, &first);
    json_kv(out, "release", c->release, &first);
    json_kv(out, "bundle_root", c->bundle_root, &first);
    json_kv(out, "executable", c->executable, &first);
    json_kv(out, "database_host", c->db_host, &first);
    json_kv(out, "database", c->db_name, &first);
    json_kv(out, "database_role", c->db_role, &first);
    json_kv(out, "work", c->work, &first);
    json_kv(out, "data", c->data, &first);
    lp_json_key_out(out, "inputs", &first);
    {
        bool ifirst = true;
        lp_buf_byte(out, '{');
        if (c->source[0]) json_kv(out, "source", c->source, &ifirst);
        if (c->models[0]) json_kv(out, "models", c->models, &ifirst);
        lp_buf_byte(out, '}');
    }
    lp_json_key_out(out, "resolved", &first);
    {
        bool rfirst = true;
        char sib[4096];
        lp_buf_byte(out, '{');
        json_kv(out, "tier0", lp_tier0_path(), &rfirst);
        json_kv(out, "flags", lp_flags_path(), &rfirst);
        json_kv(out, "highway", lp_highway_path(), &rfirst);
        json_kv(out, "chess", lp_perfcache_beside_tier0("LAPLACE_CHESS", ".chess", sib, sizeof sib), &rfirst);
        json_kv(out, "recipes", c->recipes, &rfirst);
        json_kv(out, "grammars", c->grammars, &rfirst);
        json_kv(out, "firmware", c->firmware, &rfirst);
        json_kv(out, "manifest", c->manifest, &rfirst);
        json_kv(out, "ucd", c->ucd, &rfirst);
        json_kv(out, "syzygy", c->syzygy, &rfirst);
        json_kv(out, "engine", c->engine, &rfirst);
        lp_buf_byte(out, '}');
    }
    lp_buf_byte(out, '}');
    lp_buf_byte(out, '\n');
}

#ifndef LAPLACE_OS_CONFIG_INTERNAL_H
#define LAPLACE_OS_CONFIG_INTERNAL_H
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


bool lp_oscfg_cfg_err(char *err, size_t cap, const char *fmt, ...);
void lp_oscfg_copy_path(char *dst, size_t cap, const char *src);
void lp_oscfg_copy_str(char *dst, size_t cap, const char *src);
void lp_oscfg_path_join(char *out, size_t cap, const char *a, const char *b);
char *lp_oscfg_read_whole_file(const char *path, size_t *out_len);
void lp_oscfg_libpq_append(lp_buf *b, const char *key, const char *val);
bool lp_oscfg_check_object_keys(const lp_json *j, uint32_t obj, const char *section,
                              const char *const *allowed, char *err, size_t cap);
bool lp_oscfg_json_opt_str(const lp_json *j, uint32_t obj, const char *key, char *dst, size_t cap,
                         bool is_path, char *err, size_t err_cap);
bool lp_oscfg_json_opt_i64(const lp_json *j, uint32_t obj, const char *key, int64_t *out,
                         int64_t min_v, int64_t max_v, char *err, size_t err_cap);
bool lp_oscfg_json_opt_bool(const lp_json *j, uint32_t obj, const char *key, int *out,
                          char *err, size_t err_cap);
bool lp_oscfg_load_json_config(const char *path, const char *profile_name, os_config_t *c,
                             bool explicit_src, uint32_t *pinned_mask, char *err, size_t err_cap);
#endif

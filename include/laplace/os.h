/* The platform layer: everything Laplace asks of the operating system beyond standard C, behind one
 * contract. Paths are UTF-8 with '/' separators on every platform.
 * Note: NOT part of the C# P/Invoke ABI (tools/csharp/api.c) and NOT linked into Laplace::laplace_static,
 * so PostgreSQL extensions never see Windows POSIX compatibility macros or headers. */
#ifndef LAPLACE_OS_H
#define LAPLACE_OS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include "laplace/laplace.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifdef _WIN32
#define OS_DLL_SUFFIX ".dll"
#else
#define OS_DLL_SUFFIX ".so"
#endif

/* A loaded library and its symbols (dlopen/dlsym; LoadLibrary/GetProcAddress). */
void *os_dl_open(const char *path);
void *os_dl_sym(void *lib, const char *symbol);
const char *os_dl_error(void);                        /* why the last os_dl_open failed */

/* A list of paths or names, owned by the list. */
typedef struct { char **item; size_t n; } os_list;
void os_list_free(os_list *);

/* Every existing path a pattern names (glob(3) with flags 0): '*', '?' and '[...]' within one path component, a
 * leading '.' matched only by a leading '.', sorted byte-wise. No match is an empty list. */
void os_glob(const char *pattern, os_list *out);

/* The names in a directory, '.' and '..' included, unsorted; 0, or -1 when it cannot be read (errno set). */
int os_list_dir(const char *dir, os_list *out);

/* Whether anything exists at a path, and whether what is there is a directory. */
int os_exists(const char *path);
int os_is_dir(const char *path);

/* A file moved over another (rename(2): the destination replaced; MoveFileEx with MOVEFILE_REPLACE_EXISTING, where
 * rename refuses an existing destination). 0, or -1 with errno set. */
int os_rename(const char *from, const char *to);

/* fnmatch(pattern, string, 0): 0 when the string matches. '*' and '?' match '/' too; '\' escapes. */
int os_fnmatch(const char *pattern, const char *string);

/* A path normalized to '/' separators. In place; a no-op on POSIX. */
void os_slashes(char *path);

/* Address space reserved and committed lazily as pages are touched (mmap anonymous, MAP_NORESERVE; VirtualAlloc
 * reserve + on-touch commit handler): zero-filled, NULL on failure. */
void *os_reserve(size_t bytes);
/* Pages of os_reserve memory handed back: they read as zero when touched again (madvise MADV_DONTNEED). */
void os_discard(void *p, size_t bytes);

/* Explicit virtual memory lifecycle (without VEH auto-commit). os_vm_discard decommits backing pages;
 * caller must call os_vm_commit again before reading or writing discarded pages. */
void *os_vm_reserve(size_t bytes);
bool os_vm_commit(void *p, size_t bytes);
void os_vm_release(void *p, size_t bytes);
void os_vm_discard(void *p, size_t bytes);

/* Register a destructor fn(arg) to run in LIFO order when the current thread exits (and at process exit on
 * the main thread). Returns 0 on success, -1 with errno set on error. */
int os_at_thread_exit(void (*fn)(void *), void *arg);

/* Temporary binary read/write file removed automatically on close or process termination. Avoids CRT tmpfile()
 * failures in C:\ on Windows. On Linux an explicit LAPLACE_WORK selects
 * the writable directory and must be honored even under ProtectSystem. */
FILE *os_tmpfile(void);

/* 64-bit file positioning and size without disturbing the cursor. */
int os_fseek64(FILE *f, int64_t offset, int origin);
int64_t os_ftell64(FILE *f);
int64_t os_fsize(FILE *f);

/* Reliable line buffering (unbuffered on non-TTY pipes on Windows where MSVC treats _IOLBF as full-buffered). */
void os_stdio_linebuf(FILE *f);

/* Monotonic clock in nanoseconds. */
uint64_t os_monotonic_ns(void);

/* UTF-8 path of the current executable with '/' separators. Returns length in bytes (excluding NUL) or -1
 * with errno set on failure or truncation. */
int os_self_exe(char *buf, size_t cap);

/* A program run to its end with both streams sent to the parent's stderr when log is NULL,
 * or to the named file (truncated) for explicit capture. When var is non-NULL,
 * one variable set in its environment: its exit status (128 on signal/NT-exception), or -1 if it could not be
 * started (errno set). */
int os_run_logged(const char *exe, char *const argv[], const char *log, const char *var, const char *value);

/* Older packages treated a zero cap as a fixed-size allocation. Callers
 * needing the entire stream must build against this capture contract. */
#define LP_CAPTURE_ALL ((size_t)0)

/* argv[0] run to its end, or stopped after timeout_s seconds (0: no limit, its process group with it on POSIX), its
 * standard output and error read back into *out (malloc'd, NUL-terminated, all bytes if cap = 0, else at most cap - 1 bytes): 1, and *code its
 * exit status (124 when stopped, 128 when it died), or 0 when it could not be started. */
int os_run_captured(char *const argv[], int timeout_s, size_t cap, char **out, int *code);

/* Monotonic clock in seconds and failing-fast realloc shared by native tools and readers. */
double now(void);
void *xrealloc(void *p, size_t n);

/* Unified process configuration loaded from laplace.config/v1, laplace.modular-client/v1 +
 * laplace.modular-installation/v1, executable-relative bundle layout, and machine.env. */
typedef struct {
    char config_path[4096];       /* resolved primary JSON config path, or "" */
    char installation_path[4096]; /* referenced installation.json path, or "" */
    char machine_env_path[4096];  /* resolved machine.env path, or "" */
    char bundle_root[4096];       /* <exe>/.. if packaged bundle detected, else "" */
    char executable[4096];        /* os_self_exe */
    char profile[128];            /* selected profile name, or "" */
    char config_source[128];      /* "cli", "env", "client.json", "laplace.json", "bundle", "machine.env", "defaults" */

    /* Database */
    char conninfo[4096];
    char db_host[256];
    int  db_port;
    char db_name[128];
    char db_role[128];
    char db_auth[32];
    int  db_pool_size;

    /* Paths */
    char release[4096];
    char tier0[4096];
    char flags[4096];
    char highway[4096];
    char chess[4096];
    char recipes[4096];
    char grammars[4096];
    char firmware[4096];
    char chess_firmware[4096];
    char manifest[4096];
    char ucd[4096];
    char syzygy[4096];
    char data[4096];
    char models[4096];
    char work[4096];
    char source[4096];
    char engine[4096];

    /* Runtime & Ingest Dials */
    int      threads;
    char     isa[32];
    char     tier0_branches[128];
    char     highway_branches[128];
    uint64_t batch_mb;
    uint64_t nodes_per_mb;
    uint64_t publish_grain_bytes;
    uint64_t working_set_bytes;
    uint64_t record_window_bytes;
    uint64_t stream_budget_bytes;
    int      times;
    int      unbounded;
    int      couple_sql;
    int      abi_trace;
    int      trunks;
    int      ingest_one;
    int      profile_ingest;

    /* MCP Service Settings */
    char mcp_host[256];
    int  mcp_port;
    char mcp_token_file[4096];
    int  mcp_token_explicit;      /* 1 ONLY when explicit_path or LAPLACE_CONFIG supplied mcp.token_file */
    char mcp_ingest_logs[4096];
    char mcp_ingest_runs[4096];
    char code_source[256];
    char code_ingest[4096];
    int  code_bridge;
    char code_bridge_language[32];
    int  code_bridge_concepts;
    int64_t code_hub;
    int64_t code_nodes;

    int  explicit_config;         /* 1 when loaded via --config / LAPLACE_CONFIG */
    char journal_database[64];    /* app database on the selected substrate server */
    char journal_conninfo[1024];  /* explicit libpq conninfo for application journal database */
} os_config_t;

/* Load/reload process configuration. When explicit_path is non-NULL/non-empty, missing or malformed
 * files/keys fail loud (returns false and writes reason into err). Calls lp_configure_caches/branches/isa. */
bool os_config_init(const char *explicit_path, const char *profile_name, char *err, size_t err_cap);
/* Thread-safe lazy accessor: initializes with (NULL, NULL) on first call if os_config_init was not called. */
const os_config_t *os_config(void);
/* Look up a named variable (LAPLACE_DATA, LAPLACE_MODELS, LAPLACE_SRC, LAPLACE_WORK, LAPLACE_UCD, HOME, etc.)
 * respecting explicit_config > getenv > discovered os_config. */
const char *os_config_var(const char *name);
/* Resolve a CLI -d argument: NULL/"" -> os_config()->conninfo; contains '=' or '://' -> verbatim;
 * bare database name -> substitutes dbname='<arg>' into os_config()->conninfo. */
const char *os_config_resolve_conninfo(const char *arg, char *out, size_t cap);
/* Format `--where` JSON description onto out. */
void os_config_where_json(const char *implementation, lp_buf *out);

#ifdef _WIN32
/* The POSIX calls native tools use, on Windows: same names and semantics, so callers do not change. */
#include <string.h>
#include <io.h>
#include <time.h>
#include <sys/types.h>
typedef struct { void *opaque; } pthread_mutex_t;             /* an SRWLOCK: one pointer, zero-initialised */
#define PTHREAD_MUTEX_INITIALIZER { 0 }
int pthread_mutex_init(pthread_mutex_t *, const void *attr);
int pthread_mutex_lock(pthread_mutex_t *);
int pthread_mutex_unlock(pthread_mutex_t *);
int pthread_mutex_destroy(pthread_mutex_t *);
void *memmem(const void *hay, size_t hn, const void *needle, size_t nn);
char *strndup(const char *s, size_t n);
typedef long long ssize_t;
ssize_t getline(char **line, size_t *cap, FILE *f);
#define strtok_r strtok_s
#define strncasecmp _strnicmp
#define strcasecmp _stricmp
#define strdup _strdup
#define read _read
#define close _close
#define isatty _isatty
#define fileno _fileno
#define CLOCK_REALTIME  0
#define CLOCK_MONOTONIC 1
#include <direct.h>
#define mkdir(path, mode) _mkdir(path)
int clock_gettime(int clock, struct timespec *ts);
/* glibc's rand_r, step for step, so a seed gives the same sequence on both systems. */
int rand_r(unsigned int *seed);
/* glibc's qsort_r argument order (comparator takes the context last); a stable merge sort. */
void qsort_r(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *, void *), void *arg);
/* statx(2): what Windows records of a file, under Linux's field names; a field Windows lacks is left out of
 * stx_mask (the caller already treats a missing field as absent). */
struct statx_timestamp { int64_t tv_sec; uint32_t tv_nsec; int32_t reserved; };
struct statx { uint32_t stx_mask, stx_blksize; uint64_t stx_attributes; uint32_t stx_nlink, stx_uid, stx_gid; uint16_t stx_mode;
               uint64_t stx_ino, stx_size, stx_blocks, stx_attributes_mask;
               struct statx_timestamp stx_atime, stx_btime, stx_ctime, stx_mtime;
               uint32_t stx_rdev_major, stx_rdev_minor, stx_dev_major, stx_dev_minor; };
#define AT_FDCWD -100
#define STATX_TYPE 0x1u
#define STATX_MODE 0x2u
#define STATX_NLINK 0x4u
#define STATX_UID 0x8u
#define STATX_GID 0x10u
#define STATX_ATIME 0x20u
#define STATX_MTIME 0x40u
#define STATX_CTIME 0x80u
#define STATX_INO 0x100u
#define STATX_SIZE 0x200u
#define STATX_BLOCKS 0x400u
#define STATX_BASIC_STATS 0x7ffu
#define STATX_BTIME 0x800u
int statx(int dirfd, const char *path, int flags, unsigned int mask, struct statx *x);
/* printf's "'" flag (thousands grouping under en_US.UTF-8): the Windows C runtime has none, so the three
 * printf forms group the digits themselves, as glibc does. */
#include <stdarg.h>
int os_vsnprintf(char *out, size_t cap, const char *fmt, va_list ap);
int os_snprintf(char *out, size_t cap, const char *fmt, ...);
int os_fprintf(FILE *f, const char *fmt, ...);
int os_printf(const char *fmt, ...);
#define snprintf os_snprintf
#define fprintf os_fprintf
#define printf os_printf
#else
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <pthread.h>
#include <stdlib.h>
#include <strings.h>
#endif

#ifdef __cplusplus
}
#endif
#endif

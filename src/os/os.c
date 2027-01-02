/* The platform layer (laplace/os.h). */
#ifndef _WIN32
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#else
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#endif

#include "laplace/os.h"
#include "laplace/os/files.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Zero cap retains the entire verifier stream. With a requested prefix
 * the pipe must still be drained, or closing it can change the child's
 * exit status. BUFSIZ is transfer granularity only. */
typedef struct { char *data; size_t len, room; } Captured;
static int capture_append(Captured *dst, const char *src, size_t n, size_t cap){
    if (cap && n > cap - 1 - dst->len) n = cap - 1 - dst->len;
    if (n > SIZE_MAX - 1 - dst->len) return 0;
    size_t need = dst->len + n + 1;
    if (need > dst->room) {
        size_t room = dst->room <= SIZE_MAX/2 ? dst->room * 2 : need;
        if (room < need) room = need;
        if (cap && room > cap) room = cap;
        char *p = realloc(dst->data, room);
        if (!p) return 0;
        dst->data = p;
        dst->room = room;
    }
    if (n) memcpy(dst->data + dst->len, src, n);
    dst->len += n;
    dst->data[dst->len] = 0;
    return 1;
}

static int finish_capture(Captured *dst, int ok, size_t cap, int timed, int seconds, char **out){
    char message[sizeof("\n[stopped after 2147483647 s]\n")];
    int n = timed ? snprintf(message, sizeof message, "\n[stopped after %d s]\n", seconds) : 0;
    if (!ok || n < 0 || (size_t)n >= sizeof message ||
        !capture_append(dst, message, (size_t)n, cap)) {
        free(dst->data);
        return 0;
    }
    *out = dst->data;
    return 1;
}

void os_list_free(os_list *l){
    if (!l) return;
    for (size_t i = 0; i < l->n; i++) free(l->item[i]);
    free(l->item); l->item = NULL; l->n = 0;
}

static void list_add(os_list *l, const char *s){
    char **g = realloc(l->item, sizeof(char *) * (l->n + 1)); if (!g) return;
    l->item = g;
    size_t n = strlen(s) + 1; char *c = malloc(n); if (c) l->item[l->n++] = memcpy(c, s, n);
}

typedef struct os_exit_node {
    void (*fn)(void *);
    void *arg;
    struct os_exit_node *next;
} os_exit_node;

static void run_exit_list(os_exit_node *head){
    while (head) {
        os_exit_node *next = head->next;
        void (*fn)(void *) = head->fn;
        void *arg = head->arg;
        free(head);
        if (fn) fn(arg);
        head = next;
    }
}

#ifndef _WIN32
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <glob.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

int os_stat(const char *path, struct stat *info){ return stat(path, info); }
FILE *os_fopen(const char *path, const char *mode){ return fopen(path, mode); }
int os_open_read(const char *path){ return open(path, O_RDONLY); }

void *os_dl_open(const char *path){ return dlopen(path, RTLD_NOW | RTLD_LOCAL); }
void *os_dl_sym(void *lib, const char *symbol){ return dlsym(lib, symbol); }
const char *os_dl_error(void){ const char *e = dlerror(); return e ? e : ""; }

void os_glob(const char *pattern, os_list *out){
    out->item = NULL; out->n = 0;
    glob_t g; if (!glob(pattern, 0, NULL, &g)) for (size_t i = 0; i < g.gl_pathc; i++) list_add(out, g.gl_pathv[i]);
    globfree(&g);
}
int os_list_dir(const char *dir, os_list *out){
    out->item = NULL; out->n = 0;
    DIR *d = opendir(dir); if (!d) return -1;
    struct dirent *de; while ((de = readdir(d))) list_add(out, de->d_name);
    closedir(d); return 0;
}
int os_exists(const char *path){ struct stat st; return stat(path, &st) == 0; }
int os_is_dir(const char *path){ struct stat st; return stat(path, &st) == 0 && S_ISDIR(st.st_mode); }
int os_rename(const char *from, const char *to){ return rename(from, to); }
int os_fnmatch(const char *pattern, const char *string){ return fnmatch(pattern, string, 0); }
void os_slashes(char *path){ (void)path; }

void *os_reserve(size_t bytes){
    if (!bytes) return NULL;
    void *p = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (p == MAP_FAILED) return NULL;
#ifdef MADV_HUGEPAGE
    madvise(p, bytes, MADV_HUGEPAGE);                   /* random probes over gigabytes: fewer TLB misses */
#endif
    return p;
}
void os_discard(void *p, size_t bytes){ if (p && bytes) madvise(p, bytes, MADV_DONTNEED); }

void *os_vm_reserve(size_t bytes){
    if (!bytes) return NULL;
    void *p = mmap(NULL, bytes, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    return p == MAP_FAILED ? NULL : p;
}
bool os_vm_commit(void *p, size_t bytes){ return p && bytes && mprotect(p, bytes, PROT_READ | PROT_WRITE) == 0; }
void os_vm_release(void *p, size_t bytes){ if (p && bytes) munmap(p, bytes); }
void os_vm_discard(void *p, size_t bytes){ if (p && bytes) madvise(p, bytes, MADV_DONTNEED); }

static pthread_key_t tls_exit_key;
static pthread_once_t tls_exit_once = PTHREAD_ONCE_INIT;
static void tls_exit_dtor(void *p){ run_exit_list((os_exit_node *)p); }
static void tls_exit_atexit(void){
    os_exit_node *head = (os_exit_node *)pthread_getspecific(tls_exit_key);
    if (head) { pthread_setspecific(tls_exit_key, NULL); run_exit_list(head); }
}
static void tls_exit_init(void){
    if (pthread_key_create(&tls_exit_key, tls_exit_dtor) == 0) atexit(tls_exit_atexit);
}
int os_at_thread_exit(void (*fn)(void *), void *arg){
    if (!fn) { errno = EINVAL; return -1; }
    pthread_once(&tls_exit_once, tls_exit_init);
    os_exit_node *n = malloc(sizeof *n);
    if (!n) { errno = ENOMEM; return -1; }
    n->fn = fn; n->arg = arg;
    n->next = (os_exit_node *)pthread_getspecific(tls_exit_key);
    if (pthread_setspecific(tls_exit_key, n) != 0) { free(n); errno = EINVAL; return -1; }
    return 0;
}

FILE *os_tmpfile(void){
    /* A hardened service may have exactly one writable directory. libc
     * tmpfile() chooses /tmp even when the service has its own work root.
     * Keep seekable report and model streams private and disk-backed. */
    const char *work = getenv("LAPLACE_WORK");
    if (!work || !*work) return tmpfile();
    char *name = NULL;
    if (asprintf(&name, "%s/.laplace-XXXXXX", work) < 0) return NULL;
    int fd = mkostemp(name, O_CLOEXEC);
    if (fd < 0 || unlink(name) != 0) {
        int saved = errno;
        if (fd >= 0) close(fd);
        free(name);
        errno = saved;
        return NULL;
    }
    free(name);
    FILE *stream = fdopen(fd, "w+b");
    if (!stream) { int saved = errno; close(fd); errno = saved; }
    return stream;
}
int os_fseek64(FILE *f, int64_t offset, int origin){ return fseeko(f, (off_t)offset, origin); }
int64_t os_ftell64(FILE *f){ return (int64_t)ftello(f); }
int64_t os_fsize(FILE *f){
    if (!f) { errno = EINVAL; return -1; }
    int64_t cur = os_ftell64(f);
    if (cur < 0) return -1;
    if (os_fseek64(f, 0, SEEK_END) != 0) return -1;
    int64_t sz = os_ftell64(f);
    int saved = errno;
    os_fseek64(f, cur, SEEK_SET);
    errno = saved;
    return sz;
}
void os_stdio_linebuf(FILE *f){ if (f) setvbuf(f, NULL, _IOLBF, 0); }

uint64_t os_monotonic_ns(void){
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec;
}

int os_self_exe(char *buf, size_t cap){
    if (!buf || cap == 0) { errno = EINVAL; return -1; }
    ssize_t k = readlink("/proc/self/exe", buf, cap);
    if (k < 0) return -1;
    if ((size_t)k >= cap) { errno = ENAMETOOLONG; return -1; }
    buf[k] = 0;
    return (int)k;
}

int os_run_logged(const char *exe, char *const argv[], const char *log, const char *var, const char *value){
    if (!exe || !argv || !argv[0]) { errno = EINVAL; return -1; }
    int lfd = log ? open(log, O_WRONLY | O_CREAT | O_TRUNC, 0666) : fcntl(STDERR_FILENO, F_DUPFD, 3);
    if (lfd < 0) return -1;
    int nfd = open("/dev/null", O_RDONLY);
    int errpipe[2];
    if (pipe(errpipe) != 0) { int s = errno; close(lfd); if (nfd >= 0) close(nfd); errno = s; return -1; }
    fcntl(errpipe[0], F_SETFD, FD_CLOEXEC);
    fcntl(errpipe[1], F_SETFD, FD_CLOEXEC);
    pid_t pid = fork();
    if (pid < 0) {
        int s = errno; close(lfd); if (nfd >= 0) close(nfd); close(errpipe[0]); close(errpipe[1]); errno = s; return -1;
    }
    if (pid == 0) {
        close(errpipe[0]);
        if (nfd >= 0) { dup2(nfd, 0); close(nfd); }
        if (dup2(lfd, 1) < 0 || dup2(lfd, 2) < 0) _exit(126);
        if (lfd > 2) close(lfd);
        if (var) {
            if (value) setenv(var, value, 1);
            else unsetenv(var);
        }
        execv(exe, argv);
        int e = errno;
        ssize_t ignored = write(errpipe[1], &e, sizeof e); (void)ignored;
        _exit(127);
    }
    close(errpipe[1]); close(lfd); if (nfd >= 0) close(nfd);
    int child_err = 0;
    ssize_t r;
    do { r = read(errpipe[0], &child_err, sizeof child_err); } while (r < 0 && errno == EINTR);
    close(errpipe[0]);
    int st = 0;
    while (waitpid(pid, &st, 0) < 0) if (errno != EINTR) return -1;
    if (r == (ssize_t)sizeof child_err) { errno = child_err; return -1; }
    return WIFEXITED(st) ? WEXITSTATUS(st) : 128;
}

/* The child in its own process group, so a timeout stops everything it started too. */
int os_run_captured(char *const argv[], int timeout_s, size_t cap, char **out, int *code){
    int fds[2];
    if (pipe(fds) != 0) return 0;
    pid_t pid = fork();
    if (pid < 0) { close(fds[0]); close(fds[1]); return 0; }
    if (pid == 0) {
        setpgid(0, 0);
        dup2(fds[1], 1); dup2(fds[1], 2);
        close(fds[0]); close(fds[1]);
        execv(argv[0], argv);
        _exit(127);
    }
    setpgid(pid, pid);
    close(fds[1]);
    Captured capture = {0};
    char chunk[BUFSIZ];
    uint64_t deadline = timeout_s > 0 ? os_monotonic_ns() + (uint64_t)timeout_s * 1000000000ull : 0;
    int timed = 0;
    int ok = 1;
    for (;;) {
        int left = -1;
        if (timeout_s > 0) {
            int64_t ms = ((int64_t)deadline - (int64_t)os_monotonic_ns()) / 1000000ll;
            if (ms <= 0) { timed = 1; break; }
            left = (int)ms;
        }
        struct pollfd p = { .fd = fds[0], .events = POLLIN };
        int w = poll(&p, 1, left);
        if (w == 0) { timed = 1; break; }
        if (w < 0) { if (errno == EINTR) continue; ok = 0; break; }
        ssize_t r = read(fds[0], chunk, sizeof chunk);
        if (!r) break;
        if (r < 0) { if (errno == EINTR) continue; ok = 0; break; }
        if (!capture_append(&capture, chunk, (size_t)r, cap)) { ok = 0; break; }
    }
    close(fds[0]);
    if (timed || !ok) kill(-pid, SIGKILL);
    int st = 0;
    while (waitpid(pid, &st, 0) < 0) if (errno != EINTR) { ok = 0; break; }
    *code = timed ? 124 : WIFEXITED(st) ? WEXITSTATUS(st) : 128;
    return finish_capture(&capture, ok, cap, timed, timeout_s, out);
}

#else
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <process.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

static wchar_t *wide(const char *s){
    if (!s) return NULL;
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, NULL, 0); if (n <= 0) return NULL;
    wchar_t *w = malloc(sizeof(wchar_t) * (size_t)n); if (w) MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, w, n);
    return w;
}
static char *narrow(const wchar_t *w){
    if (!w) return NULL;
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL); if (n <= 0) return NULL;
    char *s = malloc((size_t)n); if (s) WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL);
    return s;
}

int os_stat(const char *path, struct stat *info){
    wchar_t *w = wide(path);
    if (!w) { errno = EINVAL; return -1; }
    int rc = _wstat64(w, info);
    free(w);
    return rc;
}
FILE *os_fopen(const char *path, const char *mode){
    wchar_t *w = wide(path), *m = wide(mode);
    FILE *file = NULL;
    if (w && m) file = _wfopen(w, m);
    else errno = EINVAL;
    free(m);
    free(w);
    return file;
}
int os_open_read(const char *path){
    wchar_t *w = wide(path);
    if (!w) { errno = EINVAL; return -1; }
    int fd = _wopen(w, _O_RDONLY | _O_BINARY | _O_NOINHERIT);
    free(w);
    return fd;
}

static char dl_err[512];
void *os_dl_open(const char *path){
    wchar_t *w = wide(path); HMODULE h = w ? LoadLibraryExW(w, NULL, LOAD_WITH_ALTERED_SEARCH_PATH) : NULL; free(w);
    if (!h) FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, GetLastError(), 0, dl_err, sizeof dl_err, NULL);
    return (void *)h;
}
void *os_dl_sym(void *lib, const char *symbol){ return (void *)GetProcAddress((HMODULE)lib, symbol); }
const char *os_dl_error(void){ return dl_err; }

void os_slashes(char *path){ if (!path) return; for (char *c = path; *c; c++) if (*c == '\\') *c = '/'; }

int os_exists(const char *path){
    wchar_t *w = wide(path); DWORD a = w ? GetFileAttributesW(w) : INVALID_FILE_ATTRIBUTES; free(w);
    return a != INVALID_FILE_ATTRIBUTES;
}
int os_is_dir(const char *path){
    wchar_t *w = wide(path); DWORD a = w ? GetFileAttributesW(w) : INVALID_FILE_ATTRIBUTES; free(w);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
}
int os_rename(const char *from, const char *to){
    wchar_t *f = wide(from), *t = wide(to); BOOL ok = f && t && MoveFileExW(f, t, MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED); free(f); free(t);
    if (!ok) { errno = GetLastError() == ERROR_FILE_NOT_FOUND ? ENOENT : EACCES; return -1; }
    return 0;
}

int os_list_dir(const char *dir, os_list *out){
    out->item = NULL; out->n = 0;
    char pat[4096]; snprintf(pat, sizeof pat, "%s/*", dir);
    wchar_t *w = wide(pat); WIN32_FIND_DATAW fd; HANDLE h = w ? FindFirstFileW(w, &fd) : INVALID_HANDLE_VALUE; free(w);
    if (h == INVALID_HANDLE_VALUE) { errno = ENOENT; return -1; }
    do { char *s = narrow(fd.cFileName); if (s) { list_add(out, s); free(s); } } while (FindNextFileW(h, &fd));
    FindClose(h); return 0;
}

/* fnmatch with flags 0: '*' and '?' match any character including '/', '[...]' a set ('!' or '^' negates, ranges),
 * '\' escapes the next character. */
static int bracket(const char **pp, char c){
    const char *p = *pp; int neg = 0, hit = 0;
    if (*p == '!' || *p == '^') { neg = 1; p++; }
    int first = 1;
    while (*p && (first || *p != ']')) {
        first = 0; char lo = *p == '\\' && p[1] ? *++p : *p; p++;
        if (*p == '-' && p[1] && p[1] != ']') { p++; char hi = *p == '\\' && p[1] ? *++p : *p; p++; if (lo <= c && c <= hi) hit = 1; }
        else if (lo == c) hit = 1;
    }
    if (*p != ']') return -1;                            /* no closing bracket: '[' is literal */
    *pp = p + 1; return hit != neg;
}
int os_fnmatch(const char *p, const char *s){
    for (;; p++, s++) {
        switch (*p) {
        case 0: return *s ? 1 : 0;
        case '?': if (!*s) return 1; break;
        case '*': {
            while (p[1] == '*') p++;
            if (!p[1]) return 0;
            for (const char *t = s; ; t++) { if (!os_fnmatch(p + 1, t)) return 0; if (!*t) return 1; }
        }
        case '[': {
            if (!*s) return 1; const char *q = p + 1; int r = bracket(&q, *s);
            if (r < 0) { if (*s != '[') return 1; break; }
            if (!r) return 1; p = q - 1; break;
        }
        case '\\': if (p[1]) p++; /* fall through: the escaped character, literally */
        default: if (*p != *s) return 1;
        }
    }
}

static int has_magic(const char *s, size_t n){ for (size_t i = 0; i < n; i++) if (strchr("*?[", s[i])) return 1; return 0; }
static int by_bytes(const void *a, const void *b){ return strcmp(*(char *const *)a, *(char *const *)b); }
static void expand(const char *base, const char *rest, os_list *out){
    while (*rest == '/') rest++;
    if (!*rest) { if (os_exists(base)) list_add(out, base); return; }
    const char *end = strchr(rest, '/'); size_t n = end ? (size_t)(end - rest) : strlen(rest);
    char comp[1024]; if (n >= sizeof comp) return; memcpy(comp, rest, n); comp[n] = 0;
    char next[4096];
    if (!has_magic(comp, n)) {
        snprintf(next, sizeof next, "%s%s%s", base, (*base && base[strlen(base) - 1] != '/') ? "/" : "", comp);
        expand(next, rest + n, out); return;
    }
    os_list names; if (os_list_dir(*base ? base : ".", &names)) return;
    for (size_t i = 0; i < names.n; i++) {
        const char *nm = names.item[i];
        if (nm[0] == '.' && comp[0] != '.') continue;                 /* '.' and '..' too, as glob(3) gives them */
        if (os_fnmatch(comp, nm)) continue;
        snprintf(next, sizeof next, "%s%s%s", base, (*base && base[strlen(base) - 1] != '/') ? "/" : "", nm);
        expand(next, rest + n, out);
    }
    os_list_free(&names);
}
void os_glob(const char *pattern, os_list *out){
    out->item = NULL; out->n = 0;
    char p[4096]; snprintf(p, sizeof p, "%s", pattern); os_slashes(p);
    char base[16] = "";
    const char *rest = p;
    if (((p[0] | 32) >= 'a' && (p[0] | 32) <= 'z') && p[1] == ':') { base[0] = p[0]; base[1] = ':'; base[2] = '/'; base[3] = 0; rest = p + 2; }
    else if (p[0] == '/') { base[0] = '/'; base[1] = 0; }
    expand(base, rest, out);
    qsort(out->item, out->n, sizeof(char *), by_bytes);
}

#define OS_REGIONS 64
static struct { char *base; size_t bytes; } region[OS_REGIONS];
static volatile LONG nregion;
static LONG CALLBACK commit_on_touch(PEXCEPTION_POINTERS e){
    if (e->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || e->ExceptionRecord->NumberParameters < 2) return EXCEPTION_CONTINUE_SEARCH;
    char *at = (char *)e->ExceptionRecord->ExceptionInformation[1];
    LONG count = nregion;
    for (LONG i = 0; i < count && i < OS_REGIONS; i++)
        if (at >= region[i].base && at < region[i].base + region[i].bytes) {
            char *page = region[i].base + ((size_t)(at - region[i].base) & ~(size_t)0xFFFF);      /* 64 KB at a time */
            size_t n = region[i].base + region[i].bytes - page; if (n > 0x10000) n = 0x10000;
            return VirtualAlloc(page, n, MEM_COMMIT, PAGE_READWRITE) ? EXCEPTION_CONTINUE_EXECUTION : EXCEPTION_CONTINUE_SEARCH;
        }
    return EXCEPTION_CONTINUE_SEARCH;
}
void *os_reserve(size_t bytes){
    if (!bytes) return NULL;
    static volatile LONG handler; if (!InterlockedExchange(&handler, 1)) AddVectoredExceptionHandler(1, commit_on_touch);
    void *p = VirtualAlloc(NULL, bytes, MEM_RESERVE, PAGE_READWRITE); if (!p) return NULL;
    LONG i = InterlockedIncrement(&nregion) - 1; if (i >= OS_REGIONS) { VirtualFree(p, 0, MEM_RELEASE); return NULL; }
    region[i].bytes = bytes; region[i].base = p;
    return p;
}
void os_discard(void *p, size_t bytes){
    if (!p || !bytes) return;
    SYSTEM_INFO si; GetSystemInfo(&si); size_t page = si.dwPageSize, whole = bytes / page * page;
    if (whole) VirtualFree(p, whole, MEM_DECOMMIT);                                  /* committed again, zero, when next touched */
    if (bytes > whole) memset((char *)p + whole, 0, bytes - whole);
}

void *os_vm_reserve(size_t bytes){
    if (!bytes) return NULL;
    return VirtualAlloc(NULL, bytes, MEM_RESERVE, PAGE_NOACCESS);
}
bool os_vm_commit(void *p, size_t bytes){
    return p && bytes && VirtualAlloc(p, bytes, MEM_COMMIT, PAGE_READWRITE) != NULL;
}
void os_vm_release(void *p, size_t bytes){
    (void)bytes;
    if (p) VirtualFree(p, 0, MEM_RELEASE);
}
void os_vm_discard(void *p, size_t bytes){
    if (!p || !bytes) return;
    SYSTEM_INFO si; GetSystemInfo(&si); size_t page = si.dwPageSize, whole = bytes / page * page;
    if (whole) VirtualFree(p, whole, MEM_DECOMMIT);
}

static DWORD fls_exit_key = FLS_OUT_OF_INDEXES;
static INIT_ONCE fls_exit_once = INIT_ONCE_STATIC_INIT;
static VOID WINAPI fls_exit_cb(PVOID data){ run_exit_list((os_exit_node *)data); }
static BOOL CALLBACK fls_exit_init(PINIT_ONCE once, PVOID param, PVOID *ctx){
    (void)once; (void)param; (void)ctx;
    fls_exit_key = FlsAlloc(fls_exit_cb);
    return fls_exit_key != FLS_OUT_OF_INDEXES;
}
int os_at_thread_exit(void (*fn)(void *), void *arg){
    if (!fn) { errno = EINVAL; return -1; }
    if (!InitOnceExecuteOnce(&fls_exit_once, fls_exit_init, NULL, NULL) || fls_exit_key == FLS_OUT_OF_INDEXES) {
        errno = ENOMEM; return -1;
    }
    os_exit_node *n = malloc(sizeof *n);
    if (!n) { errno = ENOMEM; return -1; }
    n->fn = fn; n->arg = arg;
    n->next = (os_exit_node *)FlsGetValue(fls_exit_key);
    if (!FlsSetValue(fls_exit_key, n)) { free(n); errno = EINVAL; return -1; }
    return 0;
}

FILE *os_tmpfile(void){
    static volatile LONG tmp_seq;
    wchar_t dir[MAX_PATH];
    DWORD dlen = GetTempPathW(MAX_PATH, dir);
    if (!dlen || dlen >= MAX_PATH) wcscpy(dir, L".\\");
    DWORD pid = GetCurrentProcessId();
    DWORD tid = GetCurrentThreadId();
    for (int tries = 0; tries < 64; tries++) {
        LONG seq = InterlockedIncrement(&tmp_seq);
        wchar_t path[MAX_PATH + 64];
        swprintf(path, MAX_PATH + 64, L"%slp-tmp-%lu-%lu-%ld.bin", dir, (unsigned long)pid, (unsigned long)tid, (long)seq);
        HANDLE h = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_NEW,
                               FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
        if (h == INVALID_HANDLE_VALUE) {
            if (GetLastError() == ERROR_FILE_EXISTS) continue;
            errno = EACCES; return NULL;
        }
        int fd = _open_osfhandle((intptr_t)h, _O_RDWR | _O_BINARY);
        if (fd < 0) { CloseHandle(h); errno = EMFILE; return NULL; }
        FILE *f = _fdopen(fd, "w+b");
        if (!f) { _close(fd); return NULL; }
        return f;
    }
    errno = EEXIST;
    return NULL;
}

int os_fseek64(FILE *f, int64_t offset, int origin){ return _fseeki64(f, offset, origin); }
int64_t os_ftell64(FILE *f){ return _ftelli64(f); }
int64_t os_fsize(FILE *f){
    if (!f) { errno = EINVAL; return -1; }
    int64_t cur = _ftelli64(f);
    if (cur < 0) return -1;
    if (_fseeki64(f, 0, SEEK_END) != 0) return -1;
    int64_t sz = _ftelli64(f);
    int saved = errno;
    _fseeki64(f, cur, SEEK_SET);
    errno = saved;
    return sz;
}
void os_stdio_linebuf(FILE *f){
    if (!f) return;
    int fd = _fileno(f);
    if (fd >= 0 && _isatty(fd)) setvbuf(f, NULL, _IOLBF, 4096);
    else setvbuf(f, NULL, _IONBF, 0);
}

uint64_t os_monotonic_ns(void){
    static LARGE_INTEGER freq;
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER c; QueryPerformanceCounter(&c);
    uint64_t q = (uint64_t)c.QuadPart, f = (uint64_t)freq.QuadPart;
    return (q / f) * 1000000000ull + ((q % f) * 1000000000ull) / f;
}

int os_self_exe(char *buf, size_t cap){
    if (!buf || cap == 0) { errno = EINVAL; return -1; }
    wchar_t w[4096];
    DWORD n = GetModuleFileNameW(NULL, w, 4096);
    if (!n || n >= 4096) { errno = ENAMETOOLONG; return -1; }
    int k = WideCharToMultiByte(CP_UTF8, 0, w, (int)n, NULL, 0, NULL, NULL);
    if (k <= 0 || (size_t)k >= cap) { errno = ENAMETOOLONG; return -1; }
    int written = WideCharToMultiByte(CP_UTF8, 0, w, (int)n, buf, (int)(cap - 1), NULL, NULL);
    if (written <= 0 || (size_t)written >= cap) { errno = ENAMETOOLONG; return -1; }
    for (int i = 0; i < written; i++) if (buf[i] == '\\') buf[i] = '/';
    buf[written] = 0;
    return written;
}

int pthread_mutex_init(pthread_mutex_t *m, const void *attr){ (void)attr; InitializeSRWLock((PSRWLOCK)m); return 0; }
int pthread_mutex_lock(pthread_mutex_t *m){ AcquireSRWLockExclusive((PSRWLOCK)m); return 0; }
int pthread_mutex_unlock(pthread_mutex_t *m){ ReleaseSRWLockExclusive((PSRWLOCK)m); return 0; }
int pthread_mutex_destroy(pthread_mutex_t *m){ (void)m; return 0; }

void *memmem(const void *hay, size_t hn, const void *needle, size_t nn){
    if (nn == 0) return (void *)hay;
    if (nn > hn) return NULL;
    const unsigned char *h = hay, *n = needle, *end = h + (hn - nn) + 1;
    for (const unsigned char *p = h; (p = memchr(p, n[0], (size_t)(end - p))) != NULL; p++)
        if (!memcmp(p, n, nn)) return (void *)p;
    return NULL;
}
char *strndup(const char *s, size_t n){
    size_t k = 0; while (k < n && s[k]) k++;
    char *d = malloc(k + 1); if (d) { memcpy(d, s, k); d[k] = 0; }
    return d;
}
ssize_t getline(char **line, size_t *cap, FILE *f){
    size_t n = 0; int c;
    if (!*line || !*cap) { *cap = 128; *line = realloc(*line, *cap); if (!*line) return -1; }
    while ((c = getc(f)) != EOF) {
        if (n + 2 > *cap) { size_t nc = *cap * 2; char *l = realloc(*line, nc); if (!l) return -1; *line = l; *cap = nc; }
        (*line)[n++] = (char)c;
        if (c == '\n') break;
    }
    if (n == 0) return -1;
    (*line)[n] = 0; return (ssize_t)n;
}
int rand_r(unsigned int *seed){
    unsigned int next = *seed; int result;
    next *= 1103515245; next += 12345; result = (unsigned int)(next / 65536) % 2048;
    next *= 1103515245; next += 12345; result <<= 10; result ^= (unsigned int)(next / 65536) % 1024;
    next *= 1103515245; next += 12345; result <<= 10; result ^= (unsigned int)(next / 65536) % 1024;
    *seed = next; return result;
}
static void merge_sort(char *a, char *t, size_t n, size_t sz, int (*cmp)(const void *, const void *, void *), void *arg){
    if (n < 2) return;
    size_t h = n / 2; merge_sort(a, t, h, sz, cmp, arg); merge_sort(a + h * sz, t, n - h, sz, cmp, arg);
    size_t i = 0, j = h, k = 0;
    while (i < h && j < n) { if (cmp(a + j * sz, a + i * sz, arg) < 0) memcpy(t + k++ * sz, a + j++ * sz, sz); else memcpy(t + k++ * sz, a + i++ * sz, sz); }
    while (i < h) memcpy(t + k++ * sz, a + i++ * sz, sz);
    while (j < n) memcpy(t + k++ * sz, a + j++ * sz, sz);
    memcpy(a, t, n * sz);
}
void qsort_r(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *, void *), void *arg){
    char *t = malloc(n * size ? n * size : 1); if (!t) abort();
    merge_sort(base, t, n, size, cmp, arg); free(t);
}
static struct statx_timestamp unix_time(FILETIME f){
    uint64_t t = ((uint64_t)f.dwHighDateTime << 32 | f.dwLowDateTime) - 116444736000000000ull;
    struct statx_timestamp s = { (int64_t)(t / 10000000ull), (uint32_t)(t % 10000000ull) * 100u, 0 }; return s;
}
int statx(int dirfd, const char *path, int flags, unsigned int mask, struct statx *x){
    (void)dirfd; (void)flags; (void)mask; memset(x, 0, sizeof *x);
    wchar_t *w = wide(path); if (!w) { errno = ENOMEM; return -1; }
    HANDLE h = CreateFileW(w, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    free(w); if (h == INVALID_HANDLE_VALUE) { errno = ENOENT; return -1; }
    BY_HANDLE_FILE_INFORMATION i; BOOL ok = GetFileInformationByHandle(h, &i); CloseHandle(h);
    if (!ok) { errno = EIO; return -1; }
    x->stx_mask = STATX_TYPE | STATX_MODE | STATX_NLINK | STATX_INO | STATX_SIZE | STATX_ATIME | STATX_MTIME | STATX_BTIME;
    x->stx_mode = (i.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? 0040755 : (i.dwFileAttributes & FILE_ATTRIBUTE_READONLY) ? 0100444 : 0100644;
    x->stx_nlink = i.nNumberOfLinks; x->stx_ino = (uint64_t)i.nFileIndexHigh << 32 | i.nFileIndexLow;
    x->stx_size = (uint64_t)i.nFileSizeHigh << 32 | i.nFileSizeLow; x->stx_blksize = 4096;
    x->stx_atime = unix_time(i.ftLastAccessTime); x->stx_mtime = unix_time(i.ftLastWriteTime); x->stx_btime = unix_time(i.ftCreationTime);
    x->stx_dev_major = i.dwVolumeSerialNumber;
    return 0;
}

#include <ftw.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <glob.h>
static int walk(char *path, size_t len, int level, int (*fn)(const char *, const struct stat *, int, struct FTW *), int flags){
    struct stat st; int type = os_stat(path, &st) ? FTW_NS : S_ISDIR(st.st_mode) ? FTW_D : FTW_F;
    const char *slash = strrchr(path, '/'); struct FTW fw = { slash ? (int)(slash - path + 1) : 0, level };
    int r = fn(path, &st, type, &fw);
    if (flags & FTW_ACTIONRETVAL) { if (r == FTW_STOP) return FTW_STOP; if (r == FTW_SKIP_SUBTREE || r == FTW_SKIP_SIBLINGS || type != FTW_D) return r == FTW_SKIP_SIBLINGS ? r : 0; }
    else if (r) return r;
    if (type != FTW_D) return 0;
    wchar_t *w = wide(path); DWORD a = w ? GetFileAttributesW(w) : INVALID_FILE_ATTRIBUTES; free(w);
    if ((flags & FTW_PHYS) && a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT)) return 0;
    os_list names; if (os_list_dir(path, &names)) return 0;
    qsort(names.item, names.n, sizeof(char *), by_bytes);
    int out = 0;
    for (size_t i = 0; i < names.n && !out; i++) {
        if (!strcmp(names.item[i], ".") || !strcmp(names.item[i], "..")) continue;
        size_t nl = strlen(names.item[i]); if (len + 1 + nl >= 4096) continue;
        path[len] = '/'; memcpy(path + len + 1, names.item[i], nl + 1);
        int rr = walk(path, len + 1 + nl, level + 1, fn, flags); path[len] = 0;
        if (rr == FTW_STOP || (!(flags & FTW_ACTIONRETVAL) && rr)) out = rr;
        else if (rr == FTW_SKIP_SIBLINGS) break;
    }
    os_list_free(&names); return out;
}
int nftw(const char *path, int (*fn)(const char *, const struct stat *, int, struct FTW *), int fds, int flags){
    (void)fds; char p[4096]; snprintf(p, sizeof p, "%s", path); os_slashes(p);
    size_t n = strlen(p); while (n > 1 && p[n - 1] == '/') p[--n] = 0;
    int r = walk(p, n, 0, fn, flags); return r == FTW_STOP ? FTW_STOP : r < 0 ? -1 : r;
}
int statvfs(const char *path, struct statvfs *v){
    wchar_t *w = wide(path); ULARGE_INTEGER avail, total, free_; BOOL ok = w && GetDiskFreeSpaceExW(w, &avail, &total, &free_); free(w);
    if (!ok) { errno = ENOENT; return -1; }
    v->f_bsize = v->f_frsize = 1; v->f_blocks = total.QuadPart; v->f_bfree = free_.QuadPart; v->f_bavail = avail.QuadPart;
    return 0;
}
pid_t fork(void){ errno = ENOSYS; return -1; }
static int quote(wchar_t *out, size_t *n, size_t cap, const char *arg){
    wchar_t *w = wide(arg);
    if (!w) return 0;
    if (*n >= cap) goto too_long;
    out[(*n)++] = L'"';
    for (const wchar_t *p = w; ; p++) {
        size_t bs = 0;
        while (*p == L'\\') { bs++; p++; }
        size_t copies = !*p ? 2*bs : *p == L'"' ? 2*bs+1 : bs;
        if (copies >= cap - *n) goto too_long;
        for (size_t i = 0; i < copies; i++) out[(*n)++] = L'\\';
        if (!*p) break;
        out[(*n)++] = *p;
    }
    out[(*n)++] = L'"';
    free(w);
    return 1;
too_long:
    free(w);
    errno = E2BIG;
    return 0;
}
static SRWLOCK env_lock = SRWLOCK_INIT;
static int run_logged(const char *exe, char *const argv[], const char *log, const char *var, const char *value,
                      DWORD wait_ms, int *timed){
    if (timed) *timed = 0;
    /* CreateProcessW counts the NUL in its 32767 UTF-16 code-unit
     * command line. Reject the whole command if escaping exceeds it. */
    const size_t capacity = 32767;
    wchar_t *cmd = malloc(sizeof(wchar_t) * capacity);
    if (!cmd) { errno = ENOMEM; return -1; }
    size_t n = 0;
    for (int i = 0; argv[i]; i++) {
        if (i && n < capacity - 1) cmd[n++] = L' ';
        if (!quote(cmd, &n, capacity - 1, argv[i])) { free(cmd); return -1; }
    }
    cmd[n] = 0;
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    wchar_t *wl = log ? wide(log) : NULL, *we = wide(exe);
    if ((log && !wl) || !we) { free(cmd); free(wl); free(we); errno = ENOMEM; return -1; }
    HANDLE h = INVALID_HANDLE_VALUE;
    if (log) {
        h = CreateFileW(wl, GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        free(wl);
    } else if (!DuplicateHandle(GetCurrentProcess(), GetStdHandle(STD_ERROR_HANDLE),
                                GetCurrentProcess(), &h, 0, TRUE, DUPLICATE_SAME_ACCESS)) {
        h = INVALID_HANDLE_VALUE;
    }
    if (h == INVALID_HANDLE_VALUE) { free(cmd); free(we); errno = EACCES; return -1; }
    HANDLE in = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);
    STARTUPINFOW si = { .cb = sizeof si }; si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = in; si.hStdOutput = h; si.hStdError = h;
    AcquireSRWLockExclusive(&env_lock);
    const char *existing = var ? getenv(var) : NULL;
    char *was = existing ? _strdup(existing) : NULL;
    if (var) _putenv_s(var, value ? value : "");
    PROCESS_INFORMATION pi; BOOL ok = CreateProcessW(we, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi);
    DWORD err = ok ? 0 : GetLastError();
    if (var) _putenv_s(var, was ? was : "");
    ReleaseSRWLockExclusive(&env_lock);
    free(was); free(we); free(cmd); CloseHandle(h); if (in != INVALID_HANDLE_VALUE) CloseHandle(in);
    if (!ok) { fprintf(stderr, "%s: the process was not started (Windows error %lu)\n", exe, (unsigned long)err);
               errno = err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND ? ENOENT : ENOEXEC; return -1; }
    if (WaitForSingleObject(pi.hProcess, wait_ms) == WAIT_TIMEOUT) {
        TerminateProcess(pi.hProcess, 124); WaitForSingleObject(pi.hProcess, INFINITE);
        CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
        if (timed) *timed = 1;
        return 124;
    }
    DWORD code = 1; GetExitCodeProcess(pi.hProcess, &code); CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    if ((code & 0xC0000000u) == 0xC0000000u) { fprintf(stderr, "%s: ended with status 0x%08lX\n", exe, (unsigned long)code); return 128; }
    return (int)code;
}
int os_run_logged(const char *exe, char *const argv[], const char *log, const char *var, const char *value){
    return run_logged(exe, argv, log, var, value, INFINITE, NULL);
}
int os_run_captured(char *const argv[], int timeout_s, size_t cap, char **out, int *code){
    static volatile long serial;
    const char *tmp = getenv("TEMP"); if (!tmp || !*tmp) tmp = getenv("TMP"); if (!tmp || !*tmp) tmp = ".";
    char log[1024];
    int log_len = snprintf(log, sizeof log, "%s/laplace-run-%lu-%ld.log", tmp, (unsigned long)GetCurrentProcessId(), InterlockedIncrement(&serial));
    if (log_len < 0 || (size_t)log_len >= sizeof log) { errno = ENAMETOOLONG; return 0; }
    int timed = 0;
    int rc = run_logged(argv[0], argv, log, NULL, NULL, timeout_s > 0 ? (DWORD)timeout_s * 1000u : INFINITE, &timed);
    if (rc < 0) { remove(log); return 0; }
    Captured capture = {0};
    char chunk[BUFSIZ];
    FILE *f = fopen(log, "rb");
    int ok = f != NULL;
    if (f) {
        size_t n;
        while ((n = fread(chunk, 1, sizeof chunk, f)) > 0) {
            if (!capture_append(&capture, chunk, n, cap)) { ok = 0; break; }
            if (cap && capture.len == cap - 1) break;
        }
        if (ferror(f)) ok = 0;
        fclose(f);
    }
    remove(log);
    *code = rc;
    return finish_capture(&capture, ok, cap, timed, timeout_s, out);
}
pid_t waitpid(pid_t pid, int *status, int options){ (void)pid; (void)status; (void)options; errno = ECHILD; return -1; }
int pipe(int fd[2]){ return _pipe(fd, 1 << 16, _O_BINARY); }
long long readlink(const char *path, char *buf, size_t size){
    if (strcmp(path, "/proc/self/exe")) { errno = EINVAL; return -1; }
    wchar_t w[4096]; DWORD n = GetModuleFileNameW(NULL, w, 4096); if (!n || n >= 4096) { errno = ENAMETOOLONG; return -1; }
    int k = WideCharToMultiByte(CP_UTF8, 0, w, (int)n, buf, (int)size, NULL, NULL); if (k <= 0) { errno = ENAMETOOLONG; return -1; }
    for (int i = 0; i < k; i++) if (buf[i] == '\\') buf[i] = '/';
    return k;                                           /* not terminated, as readlink(2) */
}
int setenv(const char *name, const char *value, int overwrite){ if (!overwrite && getenv(name)) return 0; return _putenv_s(name, value) ? -1 : 0; }
char *realpath(const char *path, char *resolved){
    /* Resolve existing files and directories through the handle so that
     * junctions and symlinks cannot be mistaken for children of the root. */
    wchar_t *w = wide(path);
    if (!w) { errno = EINVAL; return NULL; }
    HANDLE h = CreateFileW(w, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    free(w);
    if (h == INVALID_HANDLE_VALUE) { errno = ENOENT; return NULL; }
    wchar_t full[4096];
    DWORD n = GetFinalPathNameByHandleW(h, full, 4096, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    CloseHandle(h);
    if (!n || n >= 4096) { errno = n ? ENAMETOOLONG : EIO; return NULL; }
    wchar_t *start = full;
    if (!wcsncmp(full, L"\\\\?\\UNC\\", 8)) { start = full + 6; *start = L'\\'; }
    else if (!wcsncmp(full, L"\\\\?\\", 4)) start += 4;
    char *s = narrow(start);
    if (!s) { errno = EILSEQ; return NULL; }
    size_t size = strlen(s) + 1;
    if (size > 4096) { free(s); errno = ENAMETOOLONG; return NULL; }
    os_slashes(s);
    if (!resolved) return s;
    memcpy(resolved, s, size);
    free(s);
    return resolved;
}
int glob(const char *pattern, int flags, int (*errfunc)(const char *, int), glob_t *g){
    (void)flags; (void)errfunc; os_list l; os_glob(pattern, &l);
    g->gl_pathc = l.n; g->gl_pathv = l.item; g->gl_offs = 0; return l.n ? 0 : 3;   /* GLOB_NOMATCH */
}
void globfree(glob_t *g){ os_list l = { g->gl_pathv, g->gl_pathc }; os_list_free(&l); g->gl_pathv = NULL; g->gl_pathc = 0; }

#undef snprintf
#undef fprintf
#undef printf
static int group(char *s, int cap, int len){
    int a = 0; while (a < len && (s[a] == ' ' || s[a] == '+' || s[a] == '-')) a++;
    int b = a; while (b < len && s[b] >= '0' && s[b] <= '9') b++;
    int digits = b - a, commas = digits > 3 ? (digits - 1) / 3 : 0;
    if (!commas || len + commas >= cap) return len;
    memmove(s + b + commas, s + b, (size_t)(len - b + 1));
    for (int i = digits - 1, w = b + commas - 1, k = 0; i >= 0; i--, k++) {
        if (k && k % 3 == 0) s[w--] = ',';
        s[w--] = s[a + i];
    }
    return len + commas;
}
int os_vsnprintf(char *out, size_t cap, const char *fmt, va_list ap){
    size_t n = 0; char spec[64], piece[512];
    for (const char *p = fmt; *p; ) {
        if (*p != '%') { if (n + 1 < cap) out[n] = *p; n++; p++; continue; }
        const char *start = p++; int grouped = 0, width = -1, left = 0; size_t sl = 1; spec[0] = '%';
        while (*p && strchr("'-+ #0", *p)) {
            if (*p == '\'') grouped = 1;
            else { if (*p == '-') left = 1; if (sl + 2 < sizeof spec) spec[sl++] = *p; }
            p++;
        }
        if (*p == '*') {
            width = va_arg(ap, int);
            if (width < 0) { left = 1; width = width == INT_MIN ? INT_MAX : -width; if (!grouped && sl + 2 < sizeof spec) spec[sl++] = '-'; }
            if (!grouped) {
                int wlen = snprintf(spec + sl, sizeof spec - sl - 1, "%d", width);
                if (wlen > 0 && sl + (size_t)wlen < sizeof spec - 1) sl += (size_t)wlen;
            }
            p++;
        } else {
            if (*p >= '0' && *p <= '9') width = atoi(p);
            while (*p >= '0' && *p <= '9') { if (!grouped && sl + 2 < sizeof spec) spec[sl++] = *p; p++; }
        }
        if (*p == '.') {
            if (sl + 2 < sizeof spec) spec[sl++] = *p;
            p++;
            if (*p == '*') {
                int prec = va_arg(ap, int);
                int plen = snprintf(spec + sl, sizeof spec - sl - 1, "%d", prec);
                if (plen > 0 && sl + (size_t)plen < sizeof spec - 1) sl += (size_t)plen;
                p++;
            } else {
                while (*p >= '0' && *p <= '9') { if (sl + 2 < sizeof spec) spec[sl++] = *p; p++; }
            }
        }
        char len[3] = ""; int ll = 0;
        while (*p && strchr("hlLzjt", *p) && ll < 2) { len[ll++] = *p; if (sl + 2 < sizeof spec) spec[sl++] = *p; p++; }
        char c = *p ? *p++ : 0;
        if (sl + 1 < sizeof spec) spec[sl++] = c;
        spec[sl] = 0;
        int k;
        char *heap = NULL;
        size_t pcap = sizeof piece;
        char *buf = piece;
        switch (c) {
        case '%': k = 1; piece[0] = '%'; piece[1] = 0; break;
        case 'd': case 'i':
            if (len[0] == 'l' && len[1] == 'l') k = snprintf(piece, sizeof piece, spec, va_arg(ap, long long));
            else if (len[0] == 'z') k = snprintf(piece, sizeof piece, spec, va_arg(ap, ssize_t));
            else if (len[0] == 'j') k = snprintf(piece, sizeof piece, spec, va_arg(ap, intmax_t));
            else if (len[0] == 't') k = snprintf(piece, sizeof piece, spec, va_arg(ap, ptrdiff_t));
            else if (len[0] == 'l') k = snprintf(piece, sizeof piece, spec, va_arg(ap, long));
            else k = snprintf(piece, sizeof piece, spec, va_arg(ap, int));
            break;
        case 'u': case 'x': case 'X': case 'o':
            if (len[0] == 'l' && len[1] == 'l') k = snprintf(piece, sizeof piece, spec, va_arg(ap, unsigned long long));
            else if (len[0] == 'z') k = snprintf(piece, sizeof piece, spec, va_arg(ap, size_t));
            else if (len[0] == 'j') k = snprintf(piece, sizeof piece, spec, va_arg(ap, uintmax_t));
            else if (len[0] == 't') k = snprintf(piece, sizeof piece, spec, va_arg(ap, size_t));
            else if (len[0] == 'l') k = snprintf(piece, sizeof piece, spec, va_arg(ap, unsigned long));
            else k = snprintf(piece, sizeof piece, spec, va_arg(ap, unsigned int));
            break;
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': case 'a': case 'A':
            k = len[0] == 'L' ? snprintf(piece, sizeof piece, spec, va_arg(ap, long double)) : snprintf(piece, sizeof piece, spec, va_arg(ap, double)); break;
        case 'c': k = snprintf(piece, sizeof piece, spec, va_arg(ap, int)); break;
        case 'p': k = snprintf(piece, sizeof piece, spec, va_arg(ap, void *)); break;
        case 's': {
            const char *str = va_arg(ap, const char *); int need = snprintf(NULL, 0, spec, str);
            if (need >= (int)sizeof piece) { char *big = malloc((size_t)need + 1); if (big) { snprintf(big, (size_t)need + 1, spec, str);
                for (int i = 0; i < need; i++) { if (n + 1 < cap) out[n] = big[i]; n++; } free(big); } continue; }
            k = snprintf(piece, sizeof piece, spec, str); break; }
        case 'n': *va_arg(ap, int *) = (int)n; continue;
        default: {
            size_t raw = (size_t)(p - start);
            if (raw >= sizeof piece) raw = sizeof piece - 1;
            k = (int)raw; memcpy(piece, start, raw); piece[k] = 0; break;
        }
        }
        if (k < 0) k = 0;
        if (k >= (int)sizeof piece) { k = (int)sizeof piece - 1; piece[k] = 0; }
        if (grouped && strchr("diufFgG", c)) {
            int t = 0; while (t < k && buf[t] == ' ') t++;
            memmove(buf, buf + t, (size_t)(k - t + 1)); k -= t;
            int need_cap = k + k / 3 + 2;
            if (width > need_cap - 1) need_cap = width + 1;
            if ((size_t)need_cap > pcap) {
                heap = malloc((size_t)need_cap);
                if (heap) { memcpy(heap, buf, (size_t)k + 1); buf = heap; pcap = (size_t)need_cap; }
            }
            k = group(buf, (int)pcap, k);
            if (width > k) {
                int target_w = width < (int)pcap ? width : (int)pcap - 1;
                if (target_w > k) {
                    int pad = target_w - k;
                    if (left) { memset(buf + k, ' ', (size_t)pad); buf[target_w] = 0; }
                    else { memmove(buf + pad, buf, (size_t)k + 1); memset(buf, ' ', (size_t)pad); }
                    k = target_w;
                }
            }
        }
        for (int i = 0; i < k; i++) { if (n + 1 < cap) out[n] = buf[i]; n++; }
        free(heap);
    }
    if (cap) out[n < cap ? n : cap - 1] = 0;
    return (int)n;
}
int os_snprintf(char *out, size_t cap, const char *fmt, ...){ va_list ap; va_start(ap, fmt); int n = os_vsnprintf(out, cap, fmt, ap); va_end(ap); return n; }
static int os_vfprintf(FILE *f, const char *fmt, va_list ap){
    char small[4096]; va_list again; va_copy(again, ap);
    int n = os_vsnprintf(small, sizeof small, fmt, ap);
    if (n < (int)sizeof small) { fwrite(small, 1, (size_t)n, f); va_end(again); return n; }
    char *big = malloc((size_t)n + 1); os_vsnprintf(big, (size_t)n + 1, fmt, again); va_end(again);
    fwrite(big, 1, (size_t)n, f); free(big); return n;
}
int os_fprintf(FILE *f, const char *fmt, ...){ va_list ap; va_start(ap, fmt); int n = os_vfprintf(f, fmt, ap); va_end(ap); return n; }
int os_printf(const char *fmt, ...){ va_list ap; va_start(ap, fmt); int n = os_vfprintf(stdout, fmt, ap); va_end(ap); return n; }

int clock_gettime(int clock, struct timespec *ts){
    if (!ts) { errno = EINVAL; return -1; }
    if (clock == CLOCK_REALTIME) {
        FILETIME ft;
        GetSystemTimePreciseAsFileTime(&ft);
        uint64_t ticks = ((uint64_t)ft.dwHighDateTime << 32) | (uint64_t)ft.dwLowDateTime;
        const uint64_t unix_epoch = UINT64_C(116444736000000000);
        if (ticks < unix_epoch) { ts->tv_sec = 0; ts->tv_nsec = 0; return 0; }
        uint64_t rel = ticks - unix_epoch;
        ts->tv_sec = (time_t)(rel / UINT64_C(10000000));
        ts->tv_nsec = (long)((rel % UINT64_C(10000000)) * 100u);
        return 0;
    }
    if (clock == CLOCK_MONOTONIC) {
        uint64_t ns = os_monotonic_ns();
        ts->tv_sec = (time_t)(ns / 1000000000ull);
        ts->tv_nsec = (long)(ns % 1000000000ull);
        return 0;
    }
    errno = EINVAL;
    return -1;
}
#endif

double now(void){ return (double)os_monotonic_ns() * 1e-9; }
void *xrealloc(void *p, size_t n){ p = realloc(p, n ? n : 1); if (!p) { perror("realloc"); exit(1); } return p; }

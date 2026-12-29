/* Force a slot-table rebuild while concurrent readers revisit real mapped files. */
#include "check.h"
#include "laplace/os.h"
#include "../src/core/internal.h"
#ifdef _WIN32
#include <windows.h>
#ifdef _DEBUG
#include <crtdbg.h>
static _CrtMemState start;
static void check_heap(void){
    _CrtMemState finish, delta;
    _CrtMemCheckpoint(&finish);
    if (_CrtMemDifference(&delta, &start, &finish) && delta.lCounts[_NORMAL_BLOCK]) {
        _CrtMemDumpStatistics(&delta);
        fprintf(stderr, "mapping test leaked %zu heap blocks\n", delta.lCounts[_NORMAL_BLOCK]);
        abort();
    }
    puts("mapping test: zero outstanding CRT heap blocks");
}
#endif
#endif

enum { FILES = 257, READERS = 8 };
static const char *const kinds[] = {"mapped-shard-format-A", "mapped-shard-format-B"};
static char names[FILES][80];
static unsigned opens[FILES];
static const uint32_t *views[READERS][2][FILES];

static const void *open_shard(const char *path){
    const uint32_t *p = lp_map_file(path, sizeof *p, NULL);
    if (p && *p < FILES) opens[*p]++; /* lp_cached serializes first publication */
    return p;
}

#ifdef _WIN32
static DWORD WINAPI visit(LPVOID arg){
#else
static void *visit(void *arg){
#endif
    size_t lane = (size_t)(uintptr_t)arg;
    for (size_t j = 0; j < FILES; j++) {
        size_t i = (j + lane * 13) % FILES;
        char alias[96];
        snprintf(alias, sizeof alias, "./%s", names[i]);
        for (size_t k = 0; k < 2; k++)
            views[lane][k][i] = lp_cached(kinds[k], lane % 2 ? alias : names[i], open_shard);
    }
    return 0;
}

int main(void){
    unsigned long long run = (unsigned long long)os_monotonic_ns();
    for (uint32_t i = 0; i < FILES; i++) {
        snprintf(names[i], sizeof names[i], "mapped_%llu_%u.bin", run, i);
        if (!i) CHECK(!lp_cached(kinds[0], names[i], open_shard), "absent file is retryable");
        FILE *f = fopen(names[i], "wbx");
        if (!f || fwrite(&i, sizeof i, 1, f) != 1 || fclose(f)) return 1;
    }
#if defined(_WIN32) && defined(_DEBUG)
    _CrtMemCheckpoint(&start);
    if (atexit(check_heap)) return 1;
#endif
#ifdef _WIN32
    HANDLE threads[READERS];
    for (uintptr_t i = 0; i < READERS; i++)
        if (!(threads[i] = CreateThread(NULL, 0, visit, (void *)i, 0, NULL))) return 1;
    for (int i = 0; i < READERS; i++) {
        if (WaitForSingleObject(threads[i], INFINITE) != WAIT_OBJECT_0) return 1;
        CloseHandle(threads[i]);
    }
#else
    pthread_t threads[READERS];
    for (uintptr_t i = 0; i < READERS; i++)
        if (pthread_create(&threads[i], NULL, visit, (void *)i)) return 1;
    for (int i = 0; i < READERS; i++) if (pthread_join(threads[i], NULL)) return 1;
#endif
    for (unsigned i = 0; i < FILES; i++) {
        CHECK(opens[i] == 2, "file %u opened %u times for two kinds", i, opens[i]);
        CHECK(views[0][0][i] != views[0][1][i], "long kind names remain distinct");
        for (int k = 0; k < 2; k++) {
            const uint32_t *p = views[0][k][i];
            CHECK(p && *p == i && lp_cached(kinds[k], names[i], open_shard) == p,
                  "stable mapped contents after rehash for file %u", i);
            for (int j = 1; j < READERS; j++) CHECK(views[j][k][i] == p, "lane %d file %u", j, i);
            if (p) lp_unmap_file(p, sizeof *p);
        }
        CHECK(remove(names[i]) == 0, "release temp file %u", i);
    }
    DONE("mapped");
}

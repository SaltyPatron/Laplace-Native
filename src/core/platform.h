/* What differs between POSIX and Windows, in one place: a file mapped read-only, a lock that needs no setup call,
 * reading a line, and splitting a line. Everything else in Laplace-Native is standard C17. */
#ifndef LP_PLATFORM_H
#define LP_PLATFORM_H
#include <stddef.h>
#include <stdio.h>

/* lp_map_file and lp_unmap_file: declared in laplace/laplace.h, where every Laplace program finds them. */
#include "laplace/laplace.h"

/* Absolute UTF-8 path with room for a binary key suffix. The last component
 * may name a shard set or include a profile and need not exist on disk. */
char *lp_mapping_path(const char *path, size_t extra);

#ifdef _WIN32
typedef struct { void *state; } lp_lock;            /* an SRWLOCK: one pointer, all zero when unlocked */
#define LP_LOCK_INIT { 0 }
ptrdiff_t lp_getline(char **line, size_t *cap, FILE *f);
#define getline lp_getline
#define strtok_r strtok_s                             /* the same contract under Microsoft's name */
#else
#include <pthread.h>
typedef pthread_mutex_t lp_lock;
#define LP_LOCK_INIT PTHREAD_MUTEX_INITIALIZER
#endif
void lp_lock_take(lp_lock *l);
void lp_lock_give(lp_lock *l);

#endif

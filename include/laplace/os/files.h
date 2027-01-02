/* UTF-8 paths throughout the admission pipeline, including the metadata probe
 * that precedes a memory map. The Windows compatibility header selects stat64. */
#ifndef LAPLACE_OS_FILES_H
#define LAPLACE_OS_FILES_H
#include <stdio.h>
#include <sys/stat.h>
#ifdef __cplusplus
extern "C" {
#endif
int os_stat(const char *path, struct stat *info);
FILE *os_fopen(const char *path, const char *mode);
int os_open_read(const char *path);
#ifdef __cplusplus
}
#endif
#endif

/* fd_dentcpu.h - DentNet radiograph inference on any CPU (no GPU, no SIMD
 * requirement, about 50 MB of memory). Same preprocessing, weights file and
 * TSV output as dentharness/dentasm, which needs an NVIDIA GPU. */
#ifndef FD_DENTCPU_H
#define FD_DENTCPU_H

#include <stdint.h>
#include <stdio.h>

/* 16-bit presentation image: DICOM (native little endian, grayscale), or raw
 * u16 with w x h. NULL on failure, after writing "# ERR: ..." to `out`. */
uint16_t *fd_dentcpu_load(const char *path, int *w, int *h, FILE *out);

/* Diagnose `image`; TSV goes to `out`. Exit codes as dentasm: 0 ok,
 * 1 unreadable radiograph, 2 bad input, 0xE0 weights unreadable, 0xE1 weights
 * hash mismatch, 0xE5 out of memory. */
int fd_dentcpu_run(const char *image, int w, int h, const char *weights,
                   FILE *out);

#endif

/* Copyright (C) 2026-2027 Big M Lab. SPDX-License-Identifier: GPL-3.0-only */
/* Open Download Accelerator on Linux - inside src/posix only */
#ifndef ODA_POSIX_NET_H
#define ODA_POSIX_NET_H
#include "../oda.h"

/* tls.c: one encrypted connection over a non-blocking socket */
typedef struct oda_tls oda_tls;
enum { TLS_ERROR = -1, TLS_WANT_READ = -2, TLS_WANT_WRITE = -3 };
/* key: what a later connection to the same place is recognized by (its handshake is shorter) */
oda_tls *tls_new(int fd, const char *host, int insecure, const char *key);    /* NULL: GetLastError() */
int      tls_handshake(oda_tls *t);                     /* 0 done, or TLS_* (TLS_ERROR: GetLastError()) */
int      tls_read(oda_tls *t, void *buf, size_t n);     /* > 0 bytes, 0 the end, or TLS_* */
int      tls_write(oda_tls *t, const void *buf, size_t n);
void     tls_free(oda_tls *t, int say_goodbye);

/* inflate.c: a whole gzip / zlib / raw deflate body. malloc'ed (with a 0 behind it), NULL = damaged or over `max` */
unsigned char *inflate_all(const unsigned char *in, size_t n, size_t max, size_t *outlen);

#endif

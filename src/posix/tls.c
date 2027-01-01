/* Copyright (C) 2026-2027 Big M Lab. SPDX-License-Identifier: GPL-3.0-only */
/*
 * Open Download Accelerator on Linux - TLS 1.2 / 1.3 with Mbed TLS. Certificates are
 * checked against the list the system keeps (the "ca-certificates" package).
 */
#include "net.h"
#include <pthread.h>
#include "mbedtls/ssl.h"
#include "mbedtls/net_sockets.h"
#include "psa/crypto.h"

struct oda_tls {
    mbedtls_ssl_context ssl;
    int   fd;
    char *key;
};

static pthread_mutex_t    g_lock = PTHREAD_MUTEX_INITIALIZER;
static int                g_ready, g_have_ca;
static mbedtls_x509_crt   g_ca;
static mbedtls_ssl_config g_conf[2];              /* [1]: certificates are not checked (-k) */

/* Mbed TLS asks here for random numbers, everywhere */
psa_status_t mbedtls_psa_external_get_random(mbedtls_psa_external_random_context_t *ctx, uint8_t *out, size_t n, size_t *got)
{
    (void)ctx;
    if (oda_random(out, n) != 0) return PSA_ERROR_INSUFFICIENT_ENTROPY;
    *got = n;
    return PSA_SUCCESS;
}

static int rng(void *ctx, unsigned char *out, size_t n)
{
    (void)ctx;
    return oda_random(out, n) == 0 ? 0 : -1;
}

static int load_ca(const char *path)
{
    size_t n;
    char *pem = path ? read_file(path, &n) : NULL;
    if (!pem) return 0;
    /* > 0: that many could not be read (an unknown kind of key); the others count */
    int r = mbedtls_x509_crt_parse(&g_ca, (unsigned char *)pem, n + 1);
    free(pem);
    return r >= 0 && g_ca.version != 0;
}

static void load_cas(void)
{
    static const char *const paths[] = {
        "/etc/ssl/certs/ca-certificates.crt", "/etc/pki/tls/certs/ca-bundle.crt", "/etc/ssl/cert.pem",
        "/etc/ssl/ca-bundle.pem", "/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem", "/etc/ssl/certs/ca-bundle.crt",
        "/opt/etc/ssl/certs/ca-certificates.crt", "/opt/etc/ssl/cert.pem",
    };
    const char *env = getenv("SSL_CERT_FILE");
    if (env && *env) { g_have_ca = load_ca(env); return; }
    for (size_t i = 0; i < sizeof paths / sizeof *paths && !g_have_ca; i++) g_have_ca = load_ca(paths[i]);
    if (!g_have_ca) {                              /* a device without one: a file next to oda */
        char *d = exe_dir(), *p = path_join(d, "cacert.pem");
        g_have_ca = load_ca(p);
        free(d);
        free(p);
    }
}

static int setup(void)
{
    static const char *alpn[] = { "http/1.1", NULL };
    pthread_mutex_lock(&g_lock);
    if (!g_ready) {
        int ok = psa_crypto_init() == PSA_SUCCESS;
        mbedtls_x509_crt_init(&g_ca);
        load_cas();
        for (int i = 0; i < 2; i++) {
            mbedtls_ssl_config *c = &g_conf[i];
            mbedtls_ssl_config_init(c);
            ok &= mbedtls_ssl_config_defaults(c, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                              MBEDTLS_SSL_PRESET_DEFAULT) == 0;
            mbedtls_ssl_conf_rng(c, rng, NULL);
            mbedtls_ssl_conf_authmode(c, i ? MBEDTLS_SSL_VERIFY_NONE : MBEDTLS_SSL_VERIFY_REQUIRED);
            mbedtls_ssl_conf_ca_chain(c, &g_ca, NULL);
            mbedtls_ssl_conf_alpn_protocols(c, alpn);
#if defined(MBEDTLS_SSL_PROTO_TLS1_3) && defined(MBEDTLS_SSL_SESSION_TICKETS)
            mbedtls_ssl_conf_tls13_enable_signal_new_session_tickets(
                c, MBEDTLS_SSL_TLS1_3_SIGNAL_NEW_SESSION_TICKETS_ENABLED);
#endif
        }
        g_ready = ok ? 1 : -1;
    }
    int r = g_ready;
    pthread_mutex_unlock(&g_lock);
    return r > 0;
}

/* ---- sessions: the next connection to the same place skips the certificates ---- */
typedef struct { char *key; unsigned char *data; size_t n; } saved;
static saved g_saved[16];
static int   g_nextsaved;

static void session_keep(oda_tls *t)
{
    mbedtls_ssl_session s;
    mbedtls_ssl_session_init(&s);
    size_t n = 0;
    unsigned char *d = NULL;
    if (mbedtls_ssl_get_session(&t->ssl, &s) == 0) {
        mbedtls_ssl_session_save(&s, NULL, 0, &n);
        if (n && n < 65536) {
            d = xmalloc(n);
            if (mbedtls_ssl_session_save(&s, d, n, &n) != 0) { free(d); d = NULL; }
        }
    }
    mbedtls_ssl_session_free(&s);
    if (!d) return;
    pthread_mutex_lock(&g_lock);
    int i = 0;
    while (i < 16 && !(g_saved[i].key && !strcmp(g_saved[i].key, t->key))) i++;
    if (i == 16) { i = g_nextsaved; g_nextsaved = (g_nextsaved + 1) % 16; }
    free(g_saved[i].key);
    free(g_saved[i].data);
    g_saved[i] = (saved){ xstrdup(t->key), d, n };
    pthread_mutex_unlock(&g_lock);
}

static void session_use(oda_tls *t)
{
    mbedtls_ssl_session s;
    mbedtls_ssl_session_init(&s);
    int have = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < 16 && !have; i++)
        if (g_saved[i].key && !strcmp(g_saved[i].key, t->key))
            have = mbedtls_ssl_session_load(&s, g_saved[i].data, g_saved[i].n) == 0;
    pthread_mutex_unlock(&g_lock);
    if (have) mbedtls_ssl_set_session(&t->ssl, &s);
    mbedtls_ssl_session_free(&s);
}

/* ---- the connection ---- */
static int io_send(void *ctx, const unsigned char *p, size_t n)
{
    ssize_t r = send(*(int *)ctx, p, n, MSG_NOSIGNAL | MSG_DONTWAIT);
    if (r >= 0) return (int)r;
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? MBEDTLS_ERR_SSL_WANT_WRITE : MBEDTLS_ERR_NET_SEND_FAILED;
}

static int io_recv(void *ctx, unsigned char *p, size_t n)
{
    ssize_t r = recv(*(int *)ctx, p, n, MSG_DONTWAIT);
    if (r >= 0) return (int)r;
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? MBEDTLS_ERR_SSL_WANT_READ : MBEDTLS_ERR_NET_CONN_RESET;
}

oda_tls *tls_new(int fd, const char *host, int insecure, const char *key)
{
    if (!setup()) { SetLastError(ERROR_WINHTTP_SECURE_FAILURE); return NULL; }
    if (!insecure && !g_have_ca) { SetLastError(ODA_ERROR_NO_CERTIFICATES); return NULL; }
    oda_tls *t = xcalloc(1, sizeof *t);
    t->fd = fd;
    t->key = xstrdup(key);
    mbedtls_ssl_init(&t->ssl);
    if (mbedtls_ssl_setup(&t->ssl, &g_conf[insecure ? 1 : 0]) != 0 || mbedtls_ssl_set_hostname(&t->ssl, host) != 0) {
        tls_free(t, 0);
        SetLastError(ERROR_WINHTTP_SECURE_FAILURE);
        return NULL;
    }
    mbedtls_ssl_set_bio(&t->ssl, &t->fd, io_send, io_recv, NULL);
    session_use(t);
    return t;
}

static int want(int r)
{
    return r == MBEDTLS_ERR_SSL_WANT_READ ? TLS_WANT_READ : r == MBEDTLS_ERR_SSL_WANT_WRITE ? TLS_WANT_WRITE : TLS_ERROR;
}

int tls_handshake(oda_tls *t)
{
    int r = mbedtls_ssl_handshake(&t->ssl);
    if (r == 0) {
        if (mbedtls_ssl_get_version_number(&t->ssl) == MBEDTLS_SSL_VERSION_TLS1_2) session_keep(t);
        return 0;
    }
    int w = want(r);
    if (w != TLS_ERROR) return w;
    DWORD e = ERROR_WINHTTP_SECURE_FAILURE;
    uint32_t f = mbedtls_ssl_get_verify_result(&t->ssl);
    if (r == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED && f != (uint32_t)-1) {
        if (f & (MBEDTLS_X509_BADCERT_EXPIRED | MBEDTLS_X509_BADCERT_FUTURE)) e = ERROR_WINHTTP_SECURE_CERT_DATE_INVALID;
        else if (f & MBEDTLS_X509_BADCERT_NOT_TRUSTED) e = ERROR_WINHTTP_SECURE_INVALID_CA;
        else if (f & MBEDTLS_X509_BADCERT_CN_MISMATCH) e = ERROR_WINHTTP_SECURE_CERT_CN_INVALID;
    } else if (r == MBEDTLS_ERR_NET_CONN_RESET || r == MBEDTLS_ERR_SSL_CONN_EOF || r == MBEDTLS_ERR_NET_SEND_FAILED) {
        e = ERROR_WINHTTP_CONNECTION_ERROR;
    }
    SetLastError(e);
    return TLS_ERROR;
}

int tls_read(oda_tls *t, void *buf, size_t n)
{
    for (;;) {
        int r = mbedtls_ssl_read(&t->ssl, buf, n);
        if (r > 0) return r;
#if defined(MBEDTLS_SSL_PROTO_TLS1_3) && defined(MBEDTLS_SSL_SESSION_TICKETS)
        if (r == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) { session_keep(t); continue; }
#endif
        if (r == 0 || r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY || r == MBEDTLS_ERR_SSL_CONN_EOF) return 0;
        int w = want(r);
        if (w == TLS_ERROR) SetLastError(ERROR_WINHTTP_CONNECTION_ERROR);
        return w;
    }
}

int tls_write(oda_tls *t, const void *buf, size_t n)
{
    int r = mbedtls_ssl_write(&t->ssl, buf, n);
    if (r > 0) return r;
    int w = want(r);
    if (w == TLS_ERROR) SetLastError(ERROR_WINHTTP_CONNECTION_ERROR);
    return w;
}

void tls_free(oda_tls *t, int say_goodbye)
{
    if (!t) return;
    if (say_goodbye) mbedtls_ssl_close_notify(&t->ssl);
    mbedtls_ssl_free(&t->ssl);
    free(t->key);
    free(t);
}

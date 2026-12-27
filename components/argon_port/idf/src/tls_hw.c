/*
 * ArgonOS port: ESP-IDF - TLS client over esp_tls.
 *
 * esp_tls does the handshake and the record crypto; this wraps it in the same
 * recv_now / send / wait_readable shape the plain socket port has, so the
 * kernel's buffered reader drives http and https through one branch.  The peer
 * is verified against the certificate bundle esp_crt_bundle compiles in.
 *
 * Sessions are resumed (RFC 5077 tickets, CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS):
 * a full handshake on the S3 is ~2.1 s to ru.wikipedia.org, ~1.7 s of it the
 * chip checking three P-384 signatures up the chain and doing the key
 * exchange in software; a resumed one skips all of that and costs the round
 * trips.  The last ticket of a few hosts is kept here, in the kernel, so it
 * outlives the program that dialled - the next run of the browser resumes.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "sdkconfig.h"

#if defined(CONFIG_ARGON_NET_TLS) && CONFIG_ARGON_NET_TLS

#include <stdlib.h>
#include <string.h>

#include <argon/port/tls.h>
#include <argon/port/net.h> /* reuse nonblock + wait_readable on the raw fd */

#include "esp_crt_bundle.h"
#include "esp_tls.h"
#include "esp_log.h"
#include "esp_heap_caps.h"

#include "mbedtls/asn1.h"
#include "mbedtls/bignum.h"
#include "mbedtls/cipher.h"
#include "mbedtls/dhm.h"
#include "mbedtls/ecp.h"
#include "mbedtls/md.h"
#include "mbedtls/pk.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509.h"

struct ag_port_tls {
    esp_tls_t *tls;
    int        sockfd;
};

#ifdef CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

/* A handful of hosts: a ticket with the peer's certificate is a couple of KB
 * of internal memory, and a page's resources come from a few hosts at most. */
#define TLS_SESSIONS 4
#define TLS_HOST_MAX 64

static struct {
    char host[TLS_HOST_MAX];
    uint16_t port;
    uint32_t used;
    esp_tls_client_session_t *session;
} s_sessions[TLS_SESSIONS];
static uint32_t s_session_clock;
static StaticSemaphore_t s_session_lock_buf;
static SemaphoreHandle_t s_session_lock;

static void session_lock(void)
{
    /* first use is from a task, never from an interrupt; two tasks racing
     * here both get the same static buffer initialised to the same state */
    if (s_session_lock == NULL) {
        s_session_lock = xSemaphoreCreateMutexStatic(&s_session_lock_buf);
    }
    xSemaphoreTake(s_session_lock, portMAX_DELAY);
}

static void session_unlock(void)
{
    xSemaphoreGive(s_session_lock);
}

static int session_find(const char *host, uint16_t port)
{
    for (int i = 0; i < TLS_SESSIONS; i++) {
        if (s_sessions[i].session != NULL && s_sessions[i].port == port &&
            strcmp(s_sessions[i].host, host) == 0) {
            return i;
        }
    }
    return -1;
}

/* Take the stored ticket out (a ticket is good for one resumption attempt
 * at a time; a new one comes back with every handshake). */
static esp_tls_client_session_t *session_take(const char *host, uint16_t port)
{
    session_lock();
    esp_tls_client_session_t *s = NULL;
    const int i = session_find(host, port);
    if (i >= 0) {
        s = s_sessions[i].session;
        s_sessions[i].session = NULL;
    }
    session_unlock();
    return s;
}

static void session_store(const char *host, uint16_t port, esp_tls_client_session_t *s)
{
    if (s == NULL) {
        return;
    }
    if (strlen(host) >= TLS_HOST_MAX) {
        esp_tls_free_client_session(s);
        return;
    }
    esp_tls_client_session_t *old = NULL;
    session_lock();
    int slot = session_find(host, port);
    if (slot < 0) {
        slot = 0;
        for (int i = 0; i < TLS_SESSIONS; i++) {
            if (s_sessions[i].session == NULL) {
                slot = i;
                break;
            }
            if (s_sessions[i].used < s_sessions[slot].used) {
                slot = i;
            }
        }
    }
    old = s_sessions[slot].session;
    strcpy(s_sessions[slot].host, host);
    s_sessions[slot].port = port;
    s_sessions[slot].used = ++s_session_clock;
    s_sessions[slot].session = s;
    session_unlock();
    if (old != NULL) {
        esp_tls_free_client_session(old);
    }
}
#endif /* CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS */

/*
 * Whether a failed handshake failed for want of memory.  mbedTLS has a code
 * for it per module, and a low one can come added to a high one.
 */
static bool out_of_memory(esp_err_t last, int tls_code)
{
    if (last == ESP_ERR_NO_MEM) {
        return true;
    }
    const int code = (tls_code > 0) ? -tls_code : tls_code;
    const int low = -((-code) & 0x7F);
    const int high = code - low;
    return low == MBEDTLS_ERR_MPI_ALLOC_FAILED ||
           low == MBEDTLS_ERR_ASN1_ALLOC_FAILED ||
           high == MBEDTLS_ERR_SSL_ALLOC_FAILED ||
           high == MBEDTLS_ERR_X509_ALLOC_FAILED ||
           high == MBEDTLS_ERR_PK_ALLOC_FAILED ||
           high == MBEDTLS_ERR_ECP_ALLOC_FAILED ||
           high == MBEDTLS_ERR_DHM_ALLOC_FAILED ||
           high == MBEDTLS_ERR_MD_ALLOC_FAILED ||
           high == MBEDTLS_ERR_CIPHER_ALLOC_FAILED;
}

ag_port_tls_t ag_port_tls_connect(const char *host, uint16_t port,
                                  uint32_t timeout_ms, ag_err_t *why)
{
    ag_err_t ignored;
    if (why == NULL) {
        why = &ignored;
    }
    *why = -AG_EIO;
    if (host == NULL || host[0] == '\0') {
        return NULL;
    }
    if (timeout_ms == 0) {
        timeout_ms = 15000;
    }

    struct ag_port_tls *h = calloc(1, sizeof(*h));
    if (h == NULL) {
        *why = -AG_ENOMEM;
        return NULL;
    }
    h->sockfd = -1;

    h->tls = esp_tls_init();
    if (h->tls == NULL) {
        *why = -AG_ENOMEM;
        free(h);
        return NULL;
    }

    esp_tls_cfg_t cfg = {
        .crt_bundle_attach = esp_crt_bundle_attach, /* verify against the bundle */
        .timeout_ms = (int)timeout_ms,
    };
#ifdef CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS
    esp_tls_client_session_t *resume = session_take(host, port);
    cfg.client_session = resume;
#endif

    /* Blocking connect + handshake, bounded by timeout_ms.  1 = up.  A
     * ticket the server no longer takes just means a full handshake. */
    const int up = esp_tls_conn_new_sync(host, (int)strlen(host), (int)port,
                                         &cfg, h->tls);
#ifdef CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS
    if (resume != NULL) {
        esp_tls_free_client_session(resume);
    }
    if (up == 1) {
        session_store(host, port, esp_tls_get_client_session(h->tls));
    }
#endif
    if (up != 1) {
        /* Why, in the journal: an application only sees -AG_EIO. */
        esp_tls_error_handle_t eh = NULL;
        int tls_code = 0, tls_flags = 0;
        esp_err_t last = ESP_OK;
        if (esp_tls_get_error_handle(h->tls, &eh) == ESP_OK && eh != NULL) {
            last = esp_tls_get_and_clear_last_error(eh, &tls_code, &tls_flags);
        }
        if (out_of_memory(last, tls_code)) {
            *why = -AG_ENOMEM;
        }
        ESP_LOGW("tls", "%s:%u failed: esp-tls 0x%x, mbedtls %d, flags 0x%x, "
                 "internal free %u largest %u", host, (unsigned)port,
                 (unsigned)last, tls_code, (unsigned)tls_flags,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
        esp_tls_conn_destroy(h->tls);
        free(h);
        return NULL;
    }

    /* Past the handshake, run non-blocking so recv_now never waits inside the
     * TLS library - the kernel's reader does the waiting and the Ctrl+C check. */
    if (esp_tls_get_conn_sockfd(h->tls, &h->sockfd) == ESP_OK && h->sockfd >= 0) {
        (void)ag_port_net_nonblock(h->sockfd, true);
    }
    return h;
}

int32_t ag_port_tls_recv_now(ag_port_tls_t h, void *buf, size_t len)
{
    if (h == NULL || h->tls == NULL) {
        return -AG_EBADF;
    }
    const ssize_t n = esp_tls_conn_read(h->tls, buf, len);
    if (n > 0) {
        return (int32_t)n;
    }
    if (n == 0) {
        return 0; /* peer closed */
    }
    if (n == ESP_TLS_ERR_SSL_WANT_READ || n == ESP_TLS_ERR_SSL_WANT_WRITE) {
        return -AG_EAGAIN; /* nothing decrypted yet, come back later */
    }
    /* Which error, in the journal: -AG_EIO alone hid why a relay update died
     * after the first 20 KB (20 Nov 2026). */
    ESP_LOGW("tls", "read failed: %d (-0x%04x)", (int)n, (unsigned)(-n));
    return -AG_EIO;
}

int32_t ag_port_tls_send(ag_port_tls_t h, const void *buf, size_t len)
{
    if (h == NULL || h->tls == NULL) {
        return -AG_EBADF;
    }
    const ssize_t n = esp_tls_conn_write(h->tls, buf, len);
    if (n > 0) {
        return (int32_t)n;
    }
    if (n == ESP_TLS_ERR_SSL_WANT_READ || n == ESP_TLS_ERR_SSL_WANT_WRITE) {
        return -AG_EAGAIN;
    }
    return -AG_EIO;
}

int ag_port_tls_wait_readable(ag_port_tls_t h, uint32_t timeout_ms)
{
    if (h == NULL || h->sockfd < 0) {
        return -AG_EBADF;
    }
    return ag_port_net_wait_readable(h->sockfd, timeout_ms);
}

size_t ag_port_tls_pending(ag_port_tls_t h)
{
    if (h == NULL || h->tls == NULL) {
        return 0;
    }
    const ssize_t avail = esp_tls_get_bytes_avail(h->tls);
    return (avail > 0) ? (size_t)avail : 0;
}

void ag_port_tls_close(ag_port_tls_t h)
{
    if (h == NULL) {
        return;
    }
    if (h->tls != NULL) {
        esp_tls_conn_destroy(h->tls);
    }
    free(h);
}

#endif /* CONFIG_ARGON_NET_TLS */

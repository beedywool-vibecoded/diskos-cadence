/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
/* Cadence on the Disc: a small blocking HTTP/1.1 client for WORKER THREADS only (never the LVGL thread).
 * Plain sockets, or TLS through remote_tls (mbedTLS, verified against cadence_ca.h plus an optional
 * /usr/data/cadence/ca.pem). One request per connection (Connection: close). Plain http:// is refused unless the
 * server's address is private (RFC 1918, loopback, link-local): the user typed http:// for a server on the LAN. */
#ifndef DISKOS_CADENCE_HTTP_H
#define DISKOS_CADENCE_HTTP_H
#include "cadence_proto.h"
#include <stddef.h>

enum {
    CH_OK = 0, CH_E_DNS = -1, CH_E_CONNECT = -2, CH_E_TLS = -3, CH_E_VERIFY = -4, CH_E_TIMEOUT = -5, CH_E_IO = -6,
    CH_E_CANCEL = -7, CH_E_PROTO = -8, CH_E_SINK = -9, CH_E_INSECURE = -10, CH_E_ARG = -11,
};
typedef struct {
    const cad_url *url;
    const char *method, *path;      /* path after the server's prefix, e.g. "/api/device/v1/hello" */
    const char *token;              /* bearer token or NULL */
    const char *headers;            /* extra "Name: value\r\n" lines or NULL */
    const void *body; size_t body_len;
    const char *ctype;              /* body type, default application/json */
    int connect_ms, idle_ms;        /* 0 = 8 s / 30 s */
    int (*cancel)(void *); void *cctx;
    /* the body, decoded: to sink when set (return < 0 to stop), else into buf (cut at cap - 1, NUL-ended) */
    int (*sink)(void *, const char *, size_t); void *sctx;
    int (*on_head)(void *, const cad_resp *);   /* optional: after the head, before the body (< 0 = stop) */
    char *buf; size_t cap, len; int truncated;
    int64_t t_sent_ms, t_head_ms;   /* out: CLOCK_MONOTONIC ms when the request went and the head came (clock samples) */
} cad_req;
/* 0 = a response arrived (any status; the body read fully or stopped by the sink), < 0 = CH_E_*. */
int cad_http_do(cad_req *rq, cad_resp *resp);
const char *cad_http_err(int e);   /* short log text */
int64_t cad_mono_ms(void);
#endif

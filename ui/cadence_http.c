/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
/* Cadence on the Disc: the HTTP/1.1 client. See cadence_http.h. */
#include "cadence_http.h"
#include "cadence_ca.h"
#include "remote_tls.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef CADENCE_CA_FILE
#define CADENCE_CA_FILE "/usr/data/cadence/ca.pem"   /* an extra root for a LAN server (PEM or DER), optional */
#endif
#define HEAD_MAX 16384

int64_t cad_mono_ms(void){ struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000; }

const char *cad_http_err(int e){
    switch(e){
    case CH_OK: return "ok"; case CH_E_DNS: return "dns"; case CH_E_CONNECT: return "connect"; case CH_E_TLS: return "tls";
    case CH_E_VERIFY: return "certificate"; case CH_E_TIMEOUT: return "timeout"; case CH_E_IO: return "io";
    case CH_E_CANCEL: return "cancelled"; case CH_E_PROTO: return "protocol"; case CH_E_SINK: return "stopped";
    case CH_E_INSECURE: return "plain http to a public address"; default: return "error";
    }
}

/* ---- the extra root (read once) ---- */
static pthread_mutex_t g_ca_mu = PTHREAD_MUTEX_INITIALIZER;
static unsigned char *g_extra[4]; static size_t g_extra_len[4]; static int g_extra_n, g_extra_read;
static void load_extra_ca(void){
    pthread_mutex_lock(&g_ca_mu);
    if(g_extra_read){ pthread_mutex_unlock(&g_ca_mu); return; }
    g_extra_read = 1;
    FILE *f = fopen(CADENCE_CA_FILE, "rb");
    if(f){
        unsigned char *b = malloc(65536); size_t n = b ? fread(b, 1, 65535, f) : 0;
        if(b){
            b[n] = 0;
            if(n > 11 && !memcmp(b, "-----BEGIN", 10)){
                for(char *p = (char *)b; g_extra_n < 4 && (p = strstr(p, "-----BEGIN CERTIFICATE-----")); ){
                    p += 27;
                    char *e = strstr(p, "-----END CERTIFICATE-----");
                    if(!e) break;
                    unsigned char *der = malloc((size_t)(e - p));
                    int k = der ? cad_base64_decode(p, (size_t)(e - p), der, (size_t)(e - p)) : -1;
                    if(k > 0){ g_extra[g_extra_n] = der; g_extra_len[g_extra_n++] = (size_t)k; } else free(der);
                    p = e;
                }
                free(b);
            } else if(n > 0 && b[0] == 0x30){ g_extra[0] = b; g_extra_len[0] = n; g_extra_n = 1; }
            else free(b);
        }
        fclose(f);
    }
    pthread_mutex_unlock(&g_ca_mu);
}

/* ---- the connection ---- */
typedef struct { int fd; remote_tls *tls; cad_req *rq; } conn;
static int conn_cancelled(void *ctx){ conn *c = ctx; return c->rq->cancel && c->rq->cancel(c->rq->cctx); }
/* wait for fd readiness in slices so a cancel is seen within 250 ms; 1 ready, 0 timeout, <0 error/cancel */
static int wait_fd(conn *c, short ev, int64_t deadline){
    for(;;){
        if(conn_cancelled(c)) return CH_E_CANCEL;
        int64_t left = deadline - cad_mono_ms();
        if(left <= 0) return 0;
        struct pollfd p = { c->fd, ev, 0 };
        int r = poll(&p, 1, left > 250 ? 250 : (int)left);
        if(r > 0) return 1;
        if(r < 0 && errno != EINTR) return CH_E_IO;
    }
}
static int addr_private(const struct sockaddr *sa){
    if(sa->sa_family == AF_INET){
        uint32_t a = ntohl(((const struct sockaddr_in *)sa)->sin_addr.s_addr);
        return (a >> 24) == 10 || (a >> 24) == 127 || (a >> 20) == 0xAC1 || (a >> 16) == 0xC0A8 || (a >> 16) == 0xA9FE;
    }
    if(sa->sa_family == AF_INET6){
        const unsigned char *b = ((const struct sockaddr_in6 *)sa)->sin6_addr.s6_addr;
        static const unsigned char lo[16] = {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1};
        return !memcmp(b, lo, 16) || (b[0] & 0xFE) == 0xFC || (b[0] == 0xFE && (b[1] & 0xC0) == 0x80);
    }
    return 0;
}
static int open_conn(conn *c){
    const cad_url *u = c->rq->url;
    char port[8]; snprintf(port, sizeof port, "%d", u->port);
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC; hints.ai_socktype = SOCK_STREAM;
    if(getaddrinfo(u->host, port, &hints, &res) || !res) return CH_E_DNS;
    int err = CH_E_CONNECT, cms = c->rq->connect_ms > 0 ? c->rq->connect_ms : 8000;
    for(struct addrinfo *a = res; a; a = a->ai_next){
        if(!u->https && !addr_private(a->ai_addr)){ err = CH_E_INSECURE; continue; }
        int fd = socket(a->ai_family, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if(fd < 0) continue;
        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
        int one = 1; setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        int r = connect(fd, a->ai_addr, a->ai_addrlen);
        if(r < 0 && errno != EINPROGRESS){ close(fd); continue; }
        c->fd = fd;
        if(r < 0){
            int w = wait_fd(c, POLLOUT, cad_mono_ms() + cms);
            int so = 0; socklen_t sl = sizeof so;
            if(w == CH_E_CANCEL){ close(fd); c->fd = -1; freeaddrinfo(res); return CH_E_CANCEL; }
            if(w <= 0 || getsockopt(fd, SOL_SOCKET, SO_ERROR, &so, &sl) || so){ close(fd); c->fd = -1; err = w == 0 ? CH_E_TIMEOUT : CH_E_CONNECT; continue; }
        }
        freeaddrinfo(res);
        if(!u->https) return CH_OK;
        load_extra_ca();
        const unsigned char *ders[CADENCE_CA_COUNT + 4]; size_t lens[CADENCE_CA_COUNT + 4]; int n = 0;
        for(int i = 0; i < CADENCE_CA_COUNT; i++){ ders[n] = cadence_ca_der[i]; lens[n++] = cadence_ca_len[i]; }
        pthread_mutex_lock(&g_ca_mu);
        for(int i = 0; i < g_extra_n; i++){ ders[n] = g_extra[i]; lens[n++] = g_extra_len[i]; }
        pthread_mutex_unlock(&g_ca_mu);
        remote_tls_hooks h; memset(&h, 0, sizeof h);
        h.ctx = c; h.cancelled = conn_cancelled;
        int64_t dl = cad_mono_ms() + 10000;
        if(remote_tls_open_https(&c->tls, fd, u->host, ders, lens, n, &h, dl) != RT_OK) return CH_E_TLS;
        for(;;){
            int t = remote_tls_handshake(c->tls, dl);
            if(t == RT_OK) return CH_OK;
            if(t == RT_READ || t == RT_WRITE){
                int w = wait_fd(c, t == RT_READ ? POLLIN : POLLOUT, dl);
                if(w == CH_E_CANCEL) return CH_E_CANCEL;
                if(w <= 0) return CH_E_TIMEOUT;
                continue;
            }
            return t == RT_VERIFY ? CH_E_VERIFY : t == RT_CANCEL ? CH_E_CANCEL : t == RT_TIMEOUT ? CH_E_TIMEOUT : CH_E_TLS;
        }
    }
    freeaddrinfo(res);
    return err;
}
static void close_conn(conn *c){
    if(c->tls){
        remote_tls_close(c->tls, cad_mono_ms() + 300);   /* best effort close_notify */
        remote_tls_free(c->tls); c->tls = NULL;
    }
    if(c->fd >= 0){ close(c->fd); c->fd = -1; }
}
static int send_all(conn *c, const char *p, size_t n, int idle){
    while(n){
        int64_t dl = cad_mono_ms() + idle;
        if(c->tls){
            int r = remote_tls_write(c->tls, p, n, dl);
            if(r > 0){ p += r; n -= (size_t)r; continue; }
            if(r == RT_READ || r == RT_WRITE){
                int w = wait_fd(c, r == RT_READ ? POLLIN : POLLOUT, dl);
                if(w == CH_E_CANCEL) return CH_E_CANCEL;
                if(w <= 0) return CH_E_TIMEOUT;
                continue;
            }
            return r == RT_CANCEL ? CH_E_CANCEL : CH_E_IO;
        }
        ssize_t r = send(c->fd, p, n, MSG_NOSIGNAL | MSG_DONTWAIT);
        if(r > 0){ p += r; n -= (size_t)r; continue; }
        if(r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)){
            int w = wait_fd(c, POLLOUT, dl);
            if(w == CH_E_CANCEL) return CH_E_CANCEL;
            if(w <= 0) return CH_E_TIMEOUT;
            continue;
        }
        return CH_E_IO;
    }
    return CH_OK;
}
/* > 0 bytes, 0 = closed by the peer, < 0 = CH_E_* */
static int recv_some(conn *c, char *p, size_t n, int idle){
    int64_t dl = cad_mono_ms() + idle;
    for(;;){
        if(c->tls){
            int r = remote_tls_read(c->tls, p, n, dl);
            if(r > 0) return r;
            if(r == RT_CLOSED) return 0;
            if(r == RT_READ || r == RT_WRITE){
                int w = wait_fd(c, r == RT_READ ? POLLIN : POLLOUT, dl);
                if(w == CH_E_CANCEL) return CH_E_CANCEL;
                if(w <= 0) return CH_E_TIMEOUT;
                continue;
            }
            return r == RT_CANCEL ? CH_E_CANCEL : r == RT_TIMEOUT ? CH_E_TIMEOUT : CH_E_IO;
        }
        ssize_t r = recv(c->fd, p, n, MSG_DONTWAIT);
        if(r > 0) return (int)r;
        if(r == 0) return 0;
        if(errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR){
            int w = wait_fd(c, POLLIN, dl);
            if(w == CH_E_CANCEL) return CH_E_CANCEL;
            if(w <= 0) return CH_E_TIMEOUT;
            continue;
        }
        return CH_E_IO;
    }
}
static int body_out(void *ctx, const char *p, size_t n){
    cad_req *rq = ctx;
    if(rq->sink) return rq->sink(rq->sctx, p, n) < 0 ? -1 : 0;
    if(!rq->buf || !rq->cap) return 0;
    size_t room = rq->cap - 1 - rq->len;
    if(n > room){ n = room; rq->truncated = 1; }
    memcpy(rq->buf + rq->len, p, n); rq->len += n; rq->buf[rq->len] = 0;
    return 0;
}
int cad_http_do(cad_req *rq, cad_resp *resp){
    memset(resp, 0, sizeof *resp);
    if(!rq || !rq->url || !rq->method || !rq->path) return CH_E_ARG;
    rq->len = 0; rq->truncated = 0;
    if(rq->buf && rq->cap) rq->buf[0] = 0;
    int idle = rq->idle_ms > 0 ? rq->idle_ms : 30000;
    /* the head: method, path and every header value must be free of CR/LF */
    if(strpbrk(rq->path, "\r\n ") || (rq->token && strpbrk(rq->token, "\r\n"))) return CH_E_ARG;
    char *head = malloc(HEAD_MAX);
    if(!head) return CH_E_IO;
    char hostport[300];
    int ipv6 = strchr(rq->url->host, ':') != NULL;
    int defport = rq->url->port == (rq->url->https ? 443 : 80);
    snprintf(hostport, sizeof hostport, "%s%s%s", ipv6 ? "[" : "", rq->url->host, ipv6 ? "]" : "");
    if(!defport){ size_t l = strlen(hostport); snprintf(hostport + l, sizeof hostport - l, ":%d", rq->url->port); }
    int hl = snprintf(head, HEAD_MAX,
        "%s %s%s HTTP/1.1\r\nHost: %s\r\nUser-Agent: diskOS-Cadence/%d (diskOS; FW V2.57)\r\n"
        "X-Device-Client: %d\r\nAccept-Encoding: identity\r\nConnection: close\r\n",
        rq->method, rq->url->prefix, rq->path, hostport, CAD_CLIENT_VERSION, CAD_CLIENT_VERSION);
    if(rq->token) hl += snprintf(head + hl, HEAD_MAX - (size_t)hl, "Authorization: Bearer %s\r\n", rq->token);
    if(rq->headers) hl += snprintf(head + hl, HEAD_MAX - (size_t)hl, "%s", rq->headers);
    if(rq->body || !strcmp(rq->method, "POST") || !strcmp(rq->method, "PUT"))
        hl += snprintf(head + hl, HEAD_MAX - (size_t)hl, "Content-Type: %s\r\nContent-Length: %zu\r\n",
                       rq->ctype ? rq->ctype : "application/json", rq->body_len);
    hl += snprintf(head + hl, HEAD_MAX - (size_t)hl, "\r\n");
    if(hl >= HEAD_MAX){ free(head); return CH_E_ARG; }
    conn c = { -1, NULL, rq };
    int r = open_conn(&c);
    if(r == CH_OK){ rq->t_sent_ms = cad_mono_ms(); r = send_all(&c, head, (size_t)hl, idle); }
    if(r == CH_OK && rq->body_len) r = send_all(&c, rq->body, rq->body_len, idle);
    /* read the head */
    size_t got = 0; char *end = NULL;
    while(r == CH_OK && !end){
        if(got >= HEAD_MAX - 1){ r = CH_E_PROTO; break; }
        int k = recv_some(&c, head + got, HEAD_MAX - 1 - got, idle);
        if(k < 0){ r = k; break; }
        if(k == 0){ r = CH_E_PROTO; break; }
        got += (size_t)k; head[got] = 0;
        end = strstr(head, "\r\n\r\n");
        if(end){
            /* a 1xx interim answer (100 Continue): drop it and read on */
            if(!strncmp(head, "HTTP/1.1 1", 10) || !strncmp(head, "HTTP/1.0 1", 10)){
                size_t used = (size_t)(end + 4 - head);
                memmove(head, end + 4, got - used); got -= used; head[got] = 0; end = strstr(head, "\r\n\r\n");
            }
        }
    }
    if(r == CH_OK){
        rq->t_head_ms = cad_mono_ms();
        size_t used = (size_t)(end + 4 - head);
        if(!cad_http_parse_head(head, used, resp)) r = CH_E_PROTO;
        else if(rq->on_head && rq->on_head(rq->sctx, resp) < 0) r = CH_E_SINK;
        else {
            int no_body = !strcmp(rq->method, "HEAD") || resp->status == 204 || resp->status == 304;
            char *rest = head + used; size_t rl = got - used;
            if(!no_body){
                if(resp->chunked){
                    cad_chunked ck; memset(&ck, 0, sizeof ck);
                    if(rl && cad_chunked_feed(&ck, rest, rl, body_out, rq) < 0) r = rq->sink ? CH_E_SINK : CH_E_PROTO;
                    while(r == CH_OK && !ck.done){
                        int k = recv_some(&c, head, HEAD_MAX, idle);
                        if(k < 0){ r = k; break; }
                        if(k == 0){ r = CH_E_PROTO; break; }
                        if(cad_chunked_feed(&ck, head, (size_t)k, body_out, rq) < 0) r = CH_E_SINK;
                    }
                } else {
                    int64_t left = resp->has_length ? resp->content_length : -1;
                    if(rl){
                        size_t k = left >= 0 && (int64_t)rl > left ? (size_t)left : rl;
                        if(body_out(rq, rest, k) < 0) r = CH_E_SINK;
                        if(left >= 0) left -= (int64_t)k;
                    }
                    while(r == CH_OK && left != 0){
                        size_t want = HEAD_MAX;
                        if(left > 0 && (int64_t)want > left) want = (size_t)left;
                        int k = recv_some(&c, head, want, idle);
                        if(k < 0){ r = k; break; }
                        if(k == 0){ if(left > 0) r = CH_E_PROTO; break; }   /* close-delimited ends here */
                        if(body_out(rq, head, (size_t)k) < 0) r = CH_E_SINK;
                        if(left > 0) left -= k;
                    }
                }
            }
        }
    }
    close_conn(&c);
    free(head);
    return r;
}

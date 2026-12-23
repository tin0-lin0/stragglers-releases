/* libSceHttp requests (multiplayer research). By default every transfer fails as unplugged, as
 * before. GOW3_HTTP_FILES=<folder> answers GET requests from files instead of the network:
 * http://<host>[:port]/<path> is <folder>/<host>/<path> ("./" parts dropped, the query ignored).
 * A file that exists is a 200 response with Content-Length and Last-Modified; any other URL
 * still fails. Opt-in GOW3_PROFILE_PORT/TOKEN routes only profile.21 requests
 * to an authenticated loopback helper, which owns the gateway connection.
 *
 * Non-blocking requests complete at once: sceHttpWaitRequest reports a served request as
 * readable (SCE_HTTP_NB_EVENT_IN) until its body has been read. An empty response
 * is readable until a nonzero-length read observes EOF. */
#define _GNU_SOURCE
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#endif
#include "runtime.h"
#include <ctype.h>
#include <strings.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#ifndef _WIN32
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif
#ifdef _WIN32
#include <windows.h>
#endif

#define HTTP_NETWORK ((int32_t)0x80431063)
#define HTTP_INVALID_ID ((int32_t)0x80431100)
#define HTTP_INVALID_VALUE ((int32_t)0x80431077)
#define HTTP_BEFORE_SEND ((int32_t)0x80431071)
#define HTTP_NB_EVENT_IN 0x1

#define HTTP_OBJECTS 64
typedef struct {
    int32_t id;          /* 0: free slot */
    int kind;            /* 1 template, 2 connection, 3 request */
    char url[1024];
    unsigned char *body; /* served file */
    uint64_t size, offset;
    int sent, served, empty_pending;
    int method, status;
    int64_t mtime;
    uintptr_t epoll;     /* handle it is registered with, 0 = none */
    void *user_arg;
    char headers[256];
} HttpObject;
static HttpObject objects[HTTP_OBJECTS];
static pthread_mutex_t http_lock = PTHREAD_MUTEX_INITIALIZER;
static int32_t next_object = 0x200;

static const char *files_root(void) {
    const char *v = getenv("GOW3_HTTP_FILES");
    return v && *v ? v : NULL;
}

static HttpObject *object_new(int kind, const char *url) {
    pthread_mutex_lock(&http_lock);
    HttpObject *o = NULL;
    for (int i = 0; i < HTTP_OBJECTS; ++i)
        if (!objects[i].id) { o = &objects[i]; break; }
    if (o) {
        memset(o, 0, sizeof(*o));
        o->id = next_object++;
        o->kind = kind;
        if (url) snprintf(o->url, sizeof(o->url), "%s", url);
    }
    pthread_mutex_unlock(&http_lock);
    return o;
}

static HttpObject *object_get(int32_t id) {
    for (int i = 0; i < HTTP_OBJECTS; ++i)
        if (objects[i].id == id && id) return &objects[i];
    return NULL;
}

static void object_free(HttpObject *o) {
    free(o->body);
    memset(o, 0, sizeof(*o));
}

/* <root>/<host>/<path> for an http(s) URL; 0 if the URL cannot name a file. */
int runtime_http_url_file(const char *root, const char *url, char *out, size_t size) {
    const char *p = strstr(url, "://");
    if (!p) return 0;
    p += 3;
    size_t host_len = strcspn(p, ":/?#");
    if (!host_len || host_len > 255) return 0;
    char host[256];
    memcpy(host, p, host_len); host[host_len] = 0;
    p += host_len;
    if (*p == ':') p += strcspn(p, "/?#");
    size_t n = (size_t)snprintf(out, size, "%s/%s", root, host);
    while (*p == '/') {
        ++p;
        size_t len = strcspn(p, "/?#");
        if (len == 2 && p[0] == '.' && p[1] == '.') return 0; /* never outside the folder */
        if (len && !(len == 1 && p[0] == '.')) {
            if (n + 1 + len >= size) return 0;
            out[n++] = '/';
            memcpy(out + n, p, len); n += len; out[n] = 0;
        }
        p += len;
    }
    for (size_t i = 0; host[i]; ++i)
        if (!isalnum((unsigned char)host[i]) && host[i] != '.' && host[i] != '-') return 0;
    return 1;
}

/* Small bounded local RPC, never a general-purpose URL fetcher. Numeric fields
 * are network endian; the helper validates exact host/path/account before I/O. */
#define PROFILE_MAX (4u * 1024u * 1024u)
#ifdef _WIN32
typedef SOCKET ProfileSocket;
#define PROFILE_INVALID INVALID_SOCKET
#define profile_close closesocket
#else
typedef int ProfileSocket;
#define PROFILE_INVALID (-1)
#define profile_close close
#endif

static int profile_transfer(ProfileSocket sock, void *data, size_t size, int sending) {
    unsigned char *p = data;
    while (size) {
        int part = (int)(size > 32768 ? 32768 : size);
        int n;
        if (sending) {
#ifdef MSG_NOSIGNAL
            n = (int)send(sock, (const char *)p, part, MSG_NOSIGNAL);
#else
            n = (int)send(sock, (const char *)p, part, 0);
#endif
        } else n = (int)recv(sock, (char *)p, part, 0);
        if (n <= 0) return 0;
        p += n; size -= (size_t)n;
    }
    return 1;
}

static void serve_profile(HttpObject *o, const void *data, uint64_t size) {
    const char *port = getenv("GOW3_PROFILE_PORT"), *token = getenv("GOW3_PROFILE_TOKEN");
    char *end = NULL;
    long number = port ? strtol(port, &end, 10) : 0;
    if (!port || !*port || *end || number < 1 || number > 65535 || !token || strlen(token) != 64 ||
        (o->method != 0 && o->method != 2 && o->method != 4) || size > PROFILE_MAX || (size && !data)) return;
#ifdef _WIN32
    WSADATA ws;
    if (WSAStartup(MAKEWORD(2, 2), &ws)) return;
#endif
    ProfileSocket sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock == PROFILE_INVALID) goto done;
#ifdef _WIN32
    DWORD timeout = 15000;
#else
    struct timeval timeout = {15, 0};
#endif
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof(timeout));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, (const char *)&timeout, sizeof(timeout));
    struct sockaddr_in address;
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET; address.sin_port = htons((uint16_t)number);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(sock, (struct sockaddr *)&address, sizeof(address))) goto close_socket;
    unsigned char header[80] = "FPR1";
    uint32_t method = htonl((uint32_t)o->method), url_size = htonl((uint32_t)strlen(o->url));
    uint32_t body_size = htonl((uint32_t)size);
    memcpy(header + 4, &method, 4); memcpy(header + 8, &url_size, 4);
    memcpy(header + 12, &body_size, 4); memcpy(header + 16, token, 64);
    if (!profile_transfer(sock, header, sizeof(header), 1) ||
        !profile_transfer(sock, o->url, strlen(o->url), 1) ||
        !profile_transfer(sock, (void *)data, (size_t)size, 1) ||
        !profile_transfer(sock, header, 12, 0) || memcmp(header, "FPR1", 4)) goto close_socket;
    uint32_t status;
    memcpy(&status, header + 4, 4); status = ntohl(status);
    memcpy(&body_size, header + 8, 4); body_size = ntohl(body_size);
    if (status < 200 || status > 599 || body_size > PROFILE_MAX) goto close_socket;
    unsigned char *body = malloc(body_size ? body_size : 1);
    if (!body) goto close_socket;
    if (!profile_transfer(sock, body, body_size, 0)) { free(body); goto close_socket; }
    o->body = body; o->size = body_size; o->status = (int)status;
    o->served = 1; o->empty_pending = body_size == 0;
    snprintf(o->headers, sizeof(o->headers), "Content-Length: %u\r\nContent-Type: application/octet-stream\r\n\r\n", body_size);
close_socket:
    profile_close(sock);
done:
#ifdef _WIN32
    WSACleanup();
#else
    ;
#endif
    printf("Runtime: profile HTTP method=%d status=%d uploaded=%llu received=%llu\n",
           o->method, o->served ? o->status : 0, (unsigned long long)size, (unsigned long long)o->size);
}

static void serve(HttpObject *o, const void *data, uint64_t upload_size) {
    const char *root = files_root();
    char path[1400];
    /* A resend replaces the response, even if the next file lookup fails. Keep the request's
     * identity and epoll registration, but never reuse its body or read position. */
    free(o->body);
    o->body = NULL;
    o->size = o->offset = 0;
    o->mtime = 0;
    o->headers[0] = 0;
    o->served = 0;
    o->status = 0;
    o->empty_pending = 0;
    if (getenv("GOW3_PROFILE_PORT") && strstr(o->url, "/profile.21")) {
        serve_profile(o, data, upload_size);
        return; /* A failed profile request must never fall back to the empty fixture. */
    }
    if (o->method != 0 && o->method != 2) {
        printf("Runtime: HTTP method=%d upload=%llu unsupported for %s\n", o->method,
               (unsigned long long)upload_size, o->url);
        return;
    }
    if (!root || !runtime_http_url_file(root, o->url, path, sizeof(path))) {
        printf("Runtime: HTTP %s: no network (GOW3_HTTP_FILES %s)\n", o->url, root ? "has no such path" : "not set");
        return;
    }
    FILE *f = fopen(path, "rb");
    if (!f) { printf("Runtime: HTTP %s: not served (no %s)\n", o->url, path); return; }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    o->body = malloc(size > 0 ? (size_t)size : 1);
    o->size = size > 0 && fread(o->body, 1, (size_t)size, f) == (size_t)size ? (uint64_t)size : 0;
    fclose(f);
    struct stat st;
    o->mtime = stat(path, &st) ? 0 : (int64_t)st.st_mtime;
    time_t t = (time_t)o->mtime;
    struct tm tm;
#ifdef _WIN32
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    char date[64];
    strftime(date, sizeof(date), "%a, %d %b %Y %H:%M:%S GMT", &tm);
    snprintf(o->headers, sizeof(o->headers),
             "Content-Length: %llu\r\nContent-Type: application/octet-stream\r\nLast-Modified: %s\r\n\r\n",
             (unsigned long long)o->size, date);
    o->served = 1;
    o->status = 200;
    o->empty_pending = o->size == 0;
    printf("Runtime: HTTP %s: served from %s (%llu bytes)\n", o->url, path, (unsigned long long)o->size);
}

static ABI int32_t http_template(int32_t ctx, const char *agent, int32_t version, int32_t proxy) {
    (void)ctx; (void)agent; (void)version; (void)proxy;
    HttpObject *o = object_new(1, NULL);
    return o ? o->id : HTTP_INVALID_VALUE;
}
static ABI int32_t http_connection(int32_t tmpl, const char *url, int32_t keepalive) {
    (void)tmpl; (void)keepalive;
    HttpObject *o = object_new(2, url);
    return o ? o->id : HTTP_INVALID_VALUE;
}
static ABI int32_t http_request(int32_t conn, int32_t method, const char *url, uint64_t length) {
    (void)conn; (void)length;
    if (!url || strlen(url) >= sizeof(objects[0].url)) return HTTP_INVALID_VALUE;
    HttpObject *o = object_new(3, url);
    if (o) o->method = method;
    return o ? o->id : HTTP_INVALID_VALUE;
}
static ABI int32_t http_delete(int32_t id) {
    pthread_mutex_lock(&http_lock);
    HttpObject *o = object_get(id);
    if (o) object_free(o);
    pthread_mutex_unlock(&http_lock);
    return o ? 0 : HTTP_INVALID_ID;
}
static ABI int32_t http_send(int32_t id, const void *data, uint64_t size) {
    pthread_mutex_lock(&http_lock);
    HttpObject *o = object_get(id);
    int32_t r = HTTP_INVALID_ID;
    if (o) { o->sent = 1; serve(o, data, size); r = o->served ? 0 : HTTP_NETWORK; }
    pthread_mutex_unlock(&http_lock);
    fflush(stdout);
    return r;
}
static ABI int32_t http_status(int32_t id, int32_t *code) {
    pthread_mutex_lock(&http_lock);
    HttpObject *o = object_get(id);
    int32_t r = !o ? HTTP_INVALID_ID : !o->sent ? HTTP_BEFORE_SEND : !o->served ? HTTP_NETWORK : 0;
    if (!r && code) *code = o->status;
    pthread_mutex_unlock(&http_lock);
    return r;
}
/* result: 0 = the length is known (SCE_HTTP_CONTENTLEN_EXIST). */
static ABI int32_t http_length(int32_t id, int32_t *result, uint64_t *length) {
    pthread_mutex_lock(&http_lock);
    HttpObject *o = object_get(id);
    int32_t r = !o ? HTTP_INVALID_ID : !o->sent ? HTTP_BEFORE_SEND : !o->served ? HTTP_NETWORK : 0;
    if (!r) { if (result) *result = 0; if (length) *length = o->size; }
    pthread_mutex_unlock(&http_lock);
    return r;
}
static ABI int32_t http_read(int32_t id, void *data, uint64_t size) {
    pthread_mutex_lock(&http_lock);
    HttpObject *o = object_get(id);
    int32_t r;
    if (!o) r = HTTP_INVALID_ID;
    else if (!o->sent) r = HTTP_BEFORE_SEND;
    else if (!o->served) r = HTTP_NETWORK;
    else {
        if (size) o->empty_pending = 0;
        uint64_t n = o->size - o->offset;
        if (n > size) n = size;
        if (n > 0x7fffffff) n = 0x7fffffff;
        if (n && data) memcpy(data, o->body + o->offset, (size_t)n);
        o->offset += n;
        r = (int32_t)n;
    }
    pthread_mutex_unlock(&http_lock);
    return r;
}
static ABI int32_t http_headers(int32_t id, char **header, uint64_t *size) {
    pthread_mutex_lock(&http_lock);
    HttpObject *o = object_get(id);
    int32_t r = !o ? HTTP_INVALID_ID : !o->sent ? HTTP_BEFORE_SEND : !o->served ? HTTP_NETWORK : 0;
    if (!r) { if (header) *header = o->headers; if (size) *size = strlen(o->headers); }
    pthread_mutex_unlock(&http_lock);
    return r;
}
/* sceHttpParseResponseHeader(header, len, field, &value, &value_len): the field's value. */
#define HTTP_PARSE_NOT_FOUND ((int32_t)0x80432025)
int32_t runtime_http_parse_header(const char *header, uint64_t len, const char *field, const char **value, uint64_t *value_len) {
    if (!header || !field) return HTTP_INVALID_VALUE;
    size_t flen = strlen(field);
    const char *end = header + len, *line = header;
    while (line < end) {
        const char *eol = line;
        while (eol < end && *eol != '\r' && *eol != '\n') ++eol;
        if ((size_t)(eol - line) > flen && line[flen] == ':' && !strncasecmp(line, field, flen)) {
            const char *v = line + flen + 1;
            while (v < eol && (*v == ' ' || *v == '\t')) ++v;
            if (value) *value = v;
            if (value_len) *value_len = (uint64_t)(eol - v);
            return 0;
        }
        line = eol;
        while (line < end && (*line == '\r' || *line == '\n')) ++line;
    }
    return HTTP_PARSE_NOT_FOUND;
}
static ABI int32_t http_parse_header(const char *header, uint64_t len, const char *field, const char **value, uint64_t *value_len) {
    return runtime_http_parse_header(header, len, field, value, value_len);
}
static ABI int32_t http_epoll_create(int32_t ctx, void **handle) {
    (void)ctx;
    if (!handle) return HTTP_INVALID_VALUE;
    static int32_t next_handle = 0x100;
    pthread_mutex_lock(&http_lock);
    *handle = (void *)(uintptr_t)(next_handle++);
    pthread_mutex_unlock(&http_lock);
    return 0;
}
static ABI int32_t http_set_epoll(int32_t id, void *handle, void *arg) {
    pthread_mutex_lock(&http_lock);
    HttpObject *o = object_get(id);
    if (o) { o->epoll = (uintptr_t)handle; o->user_arg = arg; }
    pthread_mutex_unlock(&http_lock);
    return o ? 0 : HTTP_INVALID_ID;
}
static ABI int32_t http_unset_epoll(int32_t id) {
    pthread_mutex_lock(&http_lock);
    HttpObject *o = object_get(id);
    if (o) { o->epoll = 0; o->user_arg = NULL; }
    pthread_mutex_unlock(&http_lock);
    return o ? 0 : HTTP_INVALID_ID;
}
/* SceHttpNBEvent: uint32 events, uint32 detail, int32 id, (pad), void *userArg: 24 bytes. */
static ABI int32_t http_wait(void *handle, unsigned char *events, int32_t max, int64_t timeout) {
    int32_t n = 0;
    pthread_mutex_lock(&http_lock);
    for (int i = 0; i < HTTP_OBJECTS && events && n < max; ++i) {
        HttpObject *o = &objects[i];
        if (!o->id || o->epoll != (uintptr_t)handle || !o->sent || !o->served ||
            (o->offset >= o->size && !o->empty_pending)) continue;
        unsigned char *e = events + 24 * n++;
        uint32_t flags = HTTP_NB_EVENT_IN, detail = 0;
        memcpy(e, &flags, 4); memcpy(e + 4, &detail, 4); memcpy(e + 8, &o->id, 4);
        memset(e + 12, 0, 4); memcpy(e + 16, &o->user_arg, 8);
    }
    pthread_mutex_unlock(&http_lock);
    if (!n && timeout > 0) {
#ifdef _WIN32
        compat_sleep_ns((uint64_t)timeout * 1000);
#else
        struct timespec t = {timeout / 1000000, (timeout % 1000000) * 1000};
        nanosleep(&t, NULL);
#endif
    }
    return n;
}
static ABI int32_t http_ok(void) { return 0; }

static const RuntimeExport exports[] = {
    {"sceHttpCreateTemplate", http_template}, {"sceHttpDeleteTemplate", http_delete},
    {"sceHttpCreateConnectionWithURL", http_connection}, {"sceHttpDeleteConnection", http_delete},
    {"sceHttpCreateRequestWithURL", http_request}, {"sceHttpDeleteRequest", http_delete},
    {"sceHttpSendRequest", http_send}, {"sceHttpGetStatusCode", http_status},
    {"sceHttpGetResponseContentLength", http_length}, {"sceHttpReadData", http_read},
    {"sceHttpGetAllResponseHeaders", http_headers}, {"sceHttpParseResponseHeader", http_parse_header},
    {"sceHttpCreateEpoll", http_epoll_create}, {"sceHttpDestroyEpoll", http_ok},
    {"sceHttpSetEpoll", http_set_epoll}, {"sceHttpUnsetEpoll", http_unset_epoll},
    {"sceHttpWaitRequest", http_wait}, {"sceHttpAbortWaitRequest", http_ok},
};
uintptr_t runtime_http_resolve(const char *name) { return RUNTIME_LOOKUP(exports, name); }
// Stragglers Online changes on 2026-11-16. See CHANGES.md.

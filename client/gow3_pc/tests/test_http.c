/* libSceHttp requests: unplugged by default; GOW3_HTTP_FILES serves GETs from files. */
#undef NDEBUG
#include "../src/runtime_http.c"
#include <assert.h>

uintptr_t runtime_lookup(const RuntimeExport *table, size_t count, const char *nid) { (void)table; (void)count; (void)nid; return 0; }
#ifdef _WIN32
void compat_sleep_ns(uint64_t ns) { (void)ns; }
#endif

static void set_env(const char *name, const char *value) {
#ifdef _WIN32
    _putenv_s(name, value ? value : "");
#else
    if (value) setenv(name, value, 1); else unsetenv(name);
#endif
}

static int profile_test(const char *mode) {
    const char *account = getenv("GOW3_PROFILE_TEST_ACCOUNT");
    assert(account && strlen(account) == 16);
    char url[256];
    snprintf(url, sizeof(url), "http://127.0.0.1/s3/t1ps4.final.prod/profiles/%s/profile.21", account);
    int32_t tmpl = http_template(1, "test", 2, 0);
    int32_t conn = http_connection(tmpl, url, 0);
    unsigned char payload[70001], result[70001];
    for (size_t i=0;i<sizeof(payload);++i) payload[i]=(unsigned char)(i*31);
    int putting = !strcmp(mode,"profile-put") || !strcmp(mode,"profile-conflict");
    int32_t req = http_request(conn, putting ? 4 : 0, url, putting ? sizeof(payload) : 0);
    assert(http_send(req, putting ? payload : NULL, putting ? sizeof(payload) : 0)==0);
    int32_t status = 0;
    assert(http_status(req,&status)==0);
    if (!strcmp(mode,"profile-conflict")) assert(status==409);
    else if (!strcmp(mode,"profile-denied")) assert(status==403);
    else {
        assert(status==200);
        if (!putting) {
            size_t total=0;
            while (total<sizeof(result)) {
                int n=http_read(req,result+total,113);
                assert(n>0);total+=(size_t)n;
            }
            assert(total==sizeof(payload) && !memcmp(result,payload,total));
            assert(http_read(req,result,1)==0);
        }
    }
    http_delete(req);http_delete(conn);http_delete(tmpl);
    puts("native profile transport: passed");
    return 0;
}

int main(int argc, char **argv) {
    if (argc>1) return profile_test(argv[1]);
    set_env("GOW3_PROFILE_PORT", NULL);
    char path[512];
    /* URL -> file: host folder, "./" dropped, query ignored, ".." refused. */
    assert(runtime_http_url_file("root", "http://t1ps4.final.prod.s3.amazonaws.com/./net10.bin.psarc.crypt", path, sizeof(path)));
    assert(!strcmp(path, "root/t1ps4.final.prod.s3.amazonaws.com/net10.bin.psarc.crypt"));
    assert(runtime_http_url_file("root", "https://host:8080/a/b.txt?x=1", path, sizeof(path)) && !strcmp(path, "root/host/a/b.txt"));
    assert(!runtime_http_url_file("root", "http://host/../secret", path, sizeof(path)));
    assert(!runtime_http_url_file("root", "http://bad\\host/x", path, sizeof(path)));
    assert(!runtime_http_url_file("root", "no-scheme", path, sizeof(path)));

    /* Unplugged: objects exist, the transfer fails. */
    set_env("GOW3_HTTP_FILES", NULL);
    int32_t tmpl = http_template(1, "agent", 2, 1);
    int32_t conn = http_connection(tmpl, "http://example.test/file.bin", 1);
    int32_t req = http_request(conn, 0, "http://example.test/file.bin", 0);
    assert(tmpl > 0 && conn > 0 && req > 0);
    int32_t code = 0, result = -1; uint64_t length = 0;
    assert(http_status(req, &code) == HTTP_BEFORE_SEND);
    assert(http_send(req, NULL, 0) == HTTP_NETWORK);
    assert(http_status(req, &code) == HTTP_NETWORK && http_read(req, path, 8) == HTTP_NETWORK);
    assert(http_delete(req) == 0 && http_delete(req) == HTTP_INVALID_ID);

    /* Served from a file. */
    mkdir("http-test", 0755); mkdir("http-test/example.test", 0755);
    FILE *f = fopen("http-test/example.test/file.bin", "wb");
    assert(f); fputs("0123456789", f); fclose(f);
    set_env("GOW3_HTTP_FILES", "http-test");
    req = http_request(conn, 0, "http://example.test/./file.bin", 0);
    void *eh = NULL; assert(http_epoll_create(1, &eh) == 0 && eh);
    assert(http_set_epoll(req, eh, (void *)(uintptr_t)0x1234) == 0);
    unsigned char events[48];
    assert(http_wait(eh, events, 2, 0) == 0); /* nothing sent yet */
    assert(http_send(req, NULL, 0) == 0);
    assert(http_status(req, &code) == 0 && code == 200);
    assert(http_length(req, &result, &length) == 0 && result == 0 && length == 10);
    assert(http_wait(eh, events, 2, 0) == 1);
    uint32_t flags; int32_t id; void *arg;
    memcpy(&flags, events, 4); memcpy(&id, events + 8, 4); memcpy(&arg, events + 16, 8);
    assert(flags == HTTP_NB_EVENT_IN && id == req && arg == (void *)(uintptr_t)0x1234);
    char *headers = NULL; uint64_t header_size = 0;
    assert(http_headers(req, &headers, &header_size) == 0 && header_size == strlen(headers));
    const char *value; uint64_t value_len;
    assert(runtime_http_parse_header(headers, header_size, "content-length", &value, &value_len) == 0);
    assert(value_len == 2 && !strncmp(value, "10", 2));
    assert(runtime_http_parse_header(headers, header_size, "Last-Modified", &value, &value_len) == 0 && value_len > 20);
    assert(runtime_http_parse_header(headers, header_size, "Etag", &value, &value_len) == HTTP_PARSE_NOT_FOUND);
    char body[16] = {0};
    assert(http_read(req, body, 4) == 4 && !memcmp(body, "0123", 4));
    /* Resending a partially read request starts a fresh response, keeping its epoll binding. */
    assert(http_send(req, NULL, 0) == 0);
    assert(http_wait(eh, events, 2, 0) == 1);
    assert(http_read(req, body, 4) == 4 && !memcmp(body, "0123", 4));
    assert(http_read(req, body, 16) == 6 && !memcmp(body, "456789", 6));
    assert(http_read(req, body, 16) == 0);
    assert(http_wait(eh, events, 2, 0) == 0); /* all read */

    /* A shorter replacement must not subtract the old offset from the new length. */
    f = fopen("http-test/example.test/file.bin", "wb");
    assert(f); fputs("new", f); fclose(f);
    assert(http_send(req, NULL, 0) == 0);
    assert(http_length(req, &result, &length) == 0 && length == 3);
    assert(http_wait(eh, events, 2, 0) == 1);
    assert(http_read(req, body, sizeof(body)) == 3 && !memcmp(body, "new", 3));
    assert(http_read(req, body, sizeof(body)) == 0);
    assert(http_wait(eh, events, 2, 0) == 0);

    /* An empty replacement is EOF, and a failed resend must not expose the old response. */
    f = fopen("http-test/example.test/file.bin", "wb");
    assert(f); fclose(f);
    assert(http_send(req, NULL, 0) == 0);
    assert(http_length(req, &result, &length) == 0 && length == 0);
    /* Empty HTTP 200 is a completed response, not a transport error or a stall.
     * Report it until the consumer reads EOF, including after a zero-byte read. */
    assert(http_wait(eh, events, 2, 0) == 1);
    assert(http_read(req, body, 0) == 0);
    assert(http_wait(eh, events, 2, 0) == 1);
    assert(http_read(req, body, sizeof(body)) == 0);
    assert(http_wait(eh, events, 2, 0) == 0);
    assert(http_send(req, NULL, 0) == 0);
    assert(http_wait(eh, events, 2, 0) == 1);
    assert(remove("http-test/example.test/file.bin") == 0);
    assert(http_send(req, NULL, 0) == HTTP_NETWORK);
    assert(http_status(req, &code) == HTTP_NETWORK);
    assert(http_length(req, &result, &length) == HTTP_NETWORK);
    assert(http_headers(req, &headers, &header_size) == HTTP_NETWORK);
    assert(http_read(req, body, sizeof(body)) == HTTP_NETWORK);
    assert(http_wait(eh, events, 2, 0) == 0);

    /* The same request can recover when its fixture becomes available again. */
    f = fopen("http-test/example.test/file.bin", "wb");
    assert(f); fputs("recovered", f); fclose(f);
    assert(http_send(req, NULL, 0) == 0);
    assert(http_status(req, &code) == 0 && code == 200);
    assert(http_length(req, &result, &length) == 0 && length == 9);
    assert(http_wait(eh, events, 2, 0) == 1);
    assert(http_read(req, body, sizeof(body)) == 9 && !memcmp(body, "recovered", 9));
    assert(http_read(req, body, sizeof(body)) == 0);
    assert(http_unset_epoll(req) == 0 && http_delete(req) == 0);

    /* An unsupported upload must not fake success by returning the GET fixture. */
    req = http_request(conn, 4, "http://example.test/file.bin", 4);
    assert(http_send(req, "lost", 4) == HTTP_NETWORK);
    http_delete(req);

    /* A path the folder lacks still fails. */
    req = http_request(conn, 0, "http://example.test/other.bin", 0);
    assert(http_send(req, NULL, 0) == HTTP_NETWORK);
    http_delete(req); http_delete(conn); http_delete(tmpl);
    remove("http-test/example.test/file.bin"); rmdir("http-test/example.test"); rmdir("http-test");
    puts("http test: ok");
    return 0;
}
// Stragglers Online changes on 2026-11-16. See CHANGES.md.

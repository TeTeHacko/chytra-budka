/* coredump_push_core.h — the coredump push's upload loop (#214). */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "coredump_push_core.h"

typedef struct { size_t got, fail_after; int calls; size_t max_n; } fake_t;

static bool fake_send(void *c, const uint8_t *p, size_t n) {
    fake_t *f = c;
    (void)p;
    f->calls++;
    if (n > f->max_n) f->max_n = n;
    if (f->got + n > f->fail_after) return false;
    f->got += n;
    return true;
}

static int64_t s_now;
static int64_t clock_fn(void) { s_now += 1000000; return s_now; }   /* +1 s per chunk */

int main(void) {
    static uint8_t buf[13440];   /* ex02's dump size */
    size_t sent;
    /* all of it, in ≤ 1 KB chunks */
    fake_t f = {.fail_after = (size_t)-1};
    s_now = 0;
    assert(cdp_send_all(fake_send, &f, buf, sizeof(buf), clock_fn, 60000000, &sent) == CDP_SENT_ALL);
    assert(sent == sizeof(buf) && f.got == sizeof(buf) && f.max_n == CDP_CHUNK && f.calls == 14);
    /* the link drops half way: stops at once, reports how far it got, no retry */
    fake_t g = {.fail_after = 5000};
    s_now = 0;
    assert(cdp_send_all(fake_send, &g, buf, sizeof(buf), clock_fn, 60000000, &sent) == CDP_IO);
    assert(sent == 4096 && g.calls == 5);
    /* a crawling link: the deadline ends it (5 s at 1 s per chunk: 5 chunks go) */
    fake_t h = {.fail_after = (size_t)-1};
    s_now = 0;
    assert(cdp_send_all(fake_send, &h, buf, sizeof(buf), clock_fn, 5000000, &sent) == CDP_TIMEOUT);
    assert(sent == 5 * CDP_CHUNK && h.calls == 5);
    /* empty: nothing sent, nothing called */
    fake_t z = {.fail_after = (size_t)-1};
    assert(cdp_send_all(fake_send, &z, buf, 0, clock_fn, 1, &sent) == CDP_SENT_ALL && z.calls == 0);
    /* the request head: Content-Length, no chunked, CB-Sig lines verbatim */
    char hd[512];
    int hn = cdp_head(hd, sizeof(hd), "cb.example.com", "/ingest/cb-0a1b2c/coredump",
                      "Authorization: CB-Sig x\r\n", "eed67783c", "1a2b3c4d", 13440);
    assert(hn > 0 && (size_t)hn == strlen(hd));
    assert(strncmp(hd, "POST /ingest/cb-0a1b2c/coredump HTTP/1.1\r\nHost: cb.example.com\r\n", 59) == 0);
    assert(strstr(hd, "Authorization: CB-Sig x\r\nX-Coredump-Sha: eed67783c\r\n"));
    assert(strstr(hd, "X-Coredump-Crc: 1a2b3c4d\r\n") && strstr(hd, "Content-Length: 13440\r\n"));
    assert(!strstr(hd, "chunked") && strcmp(hd + hn - 4, "\r\n\r\n") == 0);
    /* no crc (old board): the header is left out, not sent empty */
    hn = cdp_head(hd, sizeof(hd), "h", "/p", NULL, "eed67783c", "", 1);
    assert(hn > 0 && !strstr(hd, "X-Coredump-Crc"));
    volatile size_t small = 40;   /* runtime size: no compile-time truncation warning */
    assert(cdp_head(hd, small, "h", "/p", NULL, "eed67783c", "", 1) == -1);   /* doesn't fit */
    /* real CB-Sig lines are several KB (cert + CA in base64): the head is
     * sized from them and fits whole host, path and both coredump headers */
    static char auth[4096], big[8192];
    memset(auth, 'A', 3600);
    memcpy(auth, "X-Cert: ", 8);
    memcpy(auth + 3598, "\r\n", 3);
    size_t cap = cdp_head_cap(auth);
    assert(cap <= sizeof(big));
    hn = cdp_head(big, cap, "cb.example.com", "/ingest/cb-0a1b2c/coredump", auth, "eed67783c",
                  "1a2b3c4d", 41536);
    assert(hn > 0 && strstr(big, "Content-Length: 41536\r\n"));
    assert(cdp_head(big, 640, "cb.example.com", "/p", auth, "eed67783c", "1a2b3c4d", 1) == -1);
    /* the answer's status line */
    assert(cdp_status("HTTP/1.1 202 Accepted\r\ncontent-type: x\r\n") == 202);
    assert(cdp_status("HTTP/1.1 409 Conflict\r\n") == 409);
    assert(cdp_status("HTTP/1.1 202 Acc") == 0);      /* incomplete: keep reading */
    assert(cdp_status("garbage\r\n") == 0 && cdp_status("") == 0);
    printf("test_coredump_push: OK\n");
    return 0;
}

#include "cb/chunked_poster.h"

#include <cstdio>
#include <cstring>

#include "cb/transport.h"

namespace cb {

namespace {
bool write_all(Transport &tx, const void *buf, size_t n) {
  const uint8_t *p = static_cast<const uint8_t *>(buf);
  size_t left = n;
  while (left > 0) {
    int w = tx.write(p, left);
    if (w <= 0) return false;
    p += w;
    left -= static_cast<size_t>(w);
  }
  return true;
}

bool write_str(Transport &tx, const char *s) {
  return write_all(tx, s, std::strlen(s));
}
}  // namespace

bool ChunkedPoster::begin(const char *host, uint16_t port, const char *path,
                          const char *content_type, const char *extra_headers) {
  if (headers_sent_) return false;
  if (!tx_.connect(host, port)) return false;

  // Request line + Host first, then the caller's lines (CB-Sig carries ~2 KB
  // of certificates, so they are written straight through instead of being
  // copied into this stack buffer), then the fixed tail.
  // Host without the port when it is the default one (RFC 7230 §5.4): the
  // edge HAProxy in front of the manager rejects "Host: cb.example.com:443" with
  // a 403 "forbidden by administrative rules" (#67); the relay's :8765 stays.
  char hdr[384];
  int n = (port == 80 || port == 443)
              ? std::snprintf(hdr, sizeof(hdr), "POST %s HTTP/1.1\r\nHost: %s\r\n", path, host)
              : std::snprintf(hdr, sizeof(hdr), "POST %s HTTP/1.1\r\nHost: %s:%u\r\n", path, host,
                              static_cast<unsigned>(port));
  int m = n > 0 && static_cast<size_t>(n) < sizeof(hdr)
              ? std::snprintf(hdr + n, sizeof(hdr) - n,
                              "Content-Type: %s\r\n"
                              "Transfer-Encoding: chunked\r\n"
                              "Connection: close\r\n"
                              "\r\n",
                              content_type)
              : -1;
  if (m <= 0 || static_cast<size_t>(n + m) >= sizeof(hdr)) {
    tx_.close();
    return false;
  }
  if (!write_all(tx_, hdr, static_cast<size_t>(n)) ||
      (extra_headers && !write_str(tx_, extra_headers)) ||
      !write_all(tx_, hdr + n, static_cast<size_t>(m))) {
    tx_.close();
    return false;
  }
  headers_sent_ = true;
  return true;
}

bool ChunkedPoster::send(const void *buf, size_t n) {
  if (!headers_sent_ || n == 0) return false;
  char hex[24];
  int hn = std::snprintf(hex, sizeof(hex), "%zx\r\n", n);
  if (hn <= 0) return false;
  if (!write_all(tx_, hex, static_cast<size_t>(hn))) return false;
  if (!write_all(tx_, buf, n)) return false;
  if (!write_all(tx_, "\r\n", 2)) return false;
  bytes_sent_ += n;
  return true;
}

bool ChunkedPoster::end() {
  if (!headers_sent_) return false;
  bool ok = write_str(tx_, "0\r\n\r\n");
  // best-effort response read: the status line, plus the start of the body
  // (a refusing server says why there, e.g. the manager's {"detail": …})
  body_[0] = '\0';
  if (ok) {
    char resp[384] = {0};
    size_t got = 0;
    for (int i = 0; i < 4 && got < sizeof(resp) - 1; i++) {  // a few short reads
      int r = tx_.read(resp + got, sizeof(resp) - 1 - got);
      if (r <= 0) break;
      got += static_cast<size_t>(r);
      if (std::strstr(resp, "\r\n\r\n") && got > 64) break;
    }
    if (got > 0) {
      // expect "HTTP/1.1 NNN ..."
      int code = 0;
      if (std::sscanf(resp, "HTTP/1.%*d %d", &code) == 1) {
        status_code_ = code;
      }
      if (const char *b = std::strstr(resp, "\r\n\r\n")) {
        std::snprintf(body_, sizeof(body_), "%s", b + 4);
      }
    }
  }
  tx_.close();
  headers_sent_ = false;
  return ok;
}

}  // namespace cb

// transport_tls.h — cb::Transport over esp-tls (HTTPS), for pushing to the
// manager over WAN (#67 live video → https://<manager>/ingest/<id>).
// Header-only like transport_idf.h. Server trust = the same CA bundle the OTA
// client uses (the push goes through the same nginx).
#pragma once

#include <cstdio>
#include <cstring>

#include "cb/transport.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"
#include "esp_tls.h"

namespace cb {

class TlsTransport : public Transport {
 public:
  TlsTransport() = default;
  ~TlsTransport() override { TlsTransport::close(); }

  bool connect(const char *host, uint16_t port) override {
    close();
    tls_ = esp_tls_init();
    if (tls_ == nullptr) return false;
    esp_tls_cfg_t cfg = {};
    cfg.crt_bundle_attach = esp_crt_bundle_attach;
    // bounded like IdfTransport's connect: the caller is a TWDT-free task, but
    // a dead peer must not park it for lwIP's SYN retransmit minutes
    cfg.timeout_ms = CONNECT_TIMEOUT_MS;
    if (esp_tls_conn_new_sync(host, static_cast<int>(std::strlen(host)), port, &cfg, tls_) != 1) {
      ESP_LOGW("transport", "TLS connect(%s:%u) failed", host, static_cast<unsigned>(port));
      close();
      return false;
    }
    return true;
  }

  int write(const void *buf, size_t n) override {
    if (tls_ == nullptr) return -1;
    auto *p = static_cast<const uint8_t *>(buf);
    size_t total = 0;
    while (total < n) {
      ssize_t w = esp_tls_conn_write(tls_, p + total, n - total);
      if (w == ESP_TLS_ERR_SSL_WANT_READ || w == ESP_TLS_ERR_SSL_WANT_WRITE) continue;
      if (w <= 0) return -1;
      total += static_cast<size_t>(w);
    }
    return static_cast<int>(total);
  }

  int read(void *buf, size_t n) override {
    if (tls_ == nullptr) return -1;
    ssize_t r = esp_tls_conn_read(tls_, buf, n);
    if (r < 0) return 0;  // WANT_READ / timeout → no bytes available
    return static_cast<int>(r);
  }

  void close() override {
    if (tls_ != nullptr) {
      esp_tls_conn_destroy(tls_);
      tls_ = nullptr;
    }
  }

  bool connected() const override { return tls_ != nullptr; }

 private:
  static constexpr int CONNECT_TIMEOUT_MS = 8000;
  esp_tls_t *tls_ = nullptr;
};

}  // namespace cb

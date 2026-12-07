// flac_encoder.cpp — micro-flac block encoder wrapper.
#include "cb/flac_encoder.h"

#include <cstring>
#include <memory>
#include <new>

#include "micro_flac/flac_encoder.h"

// micro-flac takes packed little-endian PCM; we hand it int16_t memory as-is.
static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__,
              "FlacEncoder passes native int16 PCM as little-endian bytes");

namespace cb {

struct FlacEncoder::Impl {
  micro_flac::FLACEncoder enc{micro_flac::PcmFormat{}};
  WriteCallback write_cb = nullptr;
  void *write_user = nullptr;
  // One block of PCM waiting for the next full encode() (input arrives in
  // smaller pieces than a block), and one frame's worth of output. Grown in
  // begin(), never shrunk.
  std::unique_ptr<uint8_t[]> in, out;
  size_t in_cap = 0, out_cap = 0;
  size_t in_len = 0;
};

namespace {

// Compression level → micro-flac options; see Config::compression_level.
micro_flac::FLACEncoderOptions options_for(const FlacEncoder::Config &cfg) {
  micro_flac::FLACEncoderOptions o;
  o.block_size = cfg.blocksize;
  const uint32_t lvl = cfg.compression_level;
  o.lpc = lvl >= 3;
  o.max_lpc_order = lvl >= 7 ? 12 : 8;
  o.lpc_stereo_search = lvl >= 8;
  o.max_rice_partition_order = lvl >= 5 ? 6 : (lvl >= 3 ? 3 : 0);
  return o;
}

}  // namespace

FlacEncoder::FlacEncoder() : impl_(new (std::nothrow) Impl()) {}

FlacEncoder::~FlacEncoder() {
  if (active_) finish();
  delete impl_;
}

bool FlacEncoder::emit(const uint8_t *data, size_t bytes) {
  if (bytes == 0) return true;
  if (!impl_->write_cb(data, bytes, impl_->write_user)) return false;
  bytes_out_ += bytes;
  return true;
}

bool FlacEncoder::begin(const Config &cfg, WriteCallback cb, void *user) {
  if (active_ || !impl_ || !cb) return false;
  if (cfg.bits_per_sample != 16) return false;
  if (cfg.channels < 1 || cfg.channels > 8) return false;

  Impl &im = *impl_;
  im.enc.reset(micro_flac::PcmFormat{cfg.sample_rate, cfg.channels,
                                     cfg.bits_per_sample},
               options_for(cfg));
  const size_t in_bytes = im.enc.get_input_block_bytes();
  const size_t out_bytes = im.enc.get_max_output_bytes();
  if (in_bytes == 0 || out_bytes == 0) return false;  // unsupported config

  // Buffers are reused across bursts; only grow for a bigger config. A
  // failed allocation leaves the encoder inactive (audio.cpp falls back to
  // PCM) — nothrow, as the firmware builds without C++ exceptions.
  if (im.in_cap < in_bytes) {
    im.in.reset(new (std::nothrow) uint8_t[in_bytes]);
    im.in_cap = im.in ? in_bytes : 0;
  }
  if (im.out_cap < out_bytes) {
    im.out.reset(new (std::nothrow) uint8_t[out_bytes]);
    im.out_cap = im.out ? out_bytes : 0;
  }
  if (!im.in || !im.out) return false;

  im.write_cb = cb;
  im.write_user = user;
  im.in_len = 0;
  samples_in_ = 0;
  bytes_out_ = 0;

  size_t written = 0;
  if (im.enc.write_header(im.out.get(), im.out_cap, written) !=
          micro_flac::FLAC_ENCODER_SUCCESS ||
      !emit(im.out.get(), written)) {
    return false;
  }
  active_ = true;
  return true;
}

bool FlacEncoder::process(const int16_t *samples, size_t frames) {
  if (!active_) return false;
  if (frames == 0) return true;

  Impl &im = *impl_;
  const size_t block = im.enc.get_input_block_bytes();
  const auto *src = reinterpret_cast<const uint8_t *>(samples);
  size_t left = frames * im.enc.get_pcm_format().bytes_per_frame();

  while (left > 0) {
    const uint8_t *blk = nullptr;
    if (im.in_len == 0 && left >= block) {
      // Whole block straight from the caller's buffer, no copy.
      blk = src;
      src += block;
      left -= block;
    } else {
      size_t take = block - im.in_len;
      if (take > left) take = left;
      std::memcpy(im.in.get() + im.in_len, src, take);
      im.in_len += take;
      src += take;
      left -= take;
      if (im.in_len < block) break;  // wait for more input
      blk = im.in.get();
      im.in_len = 0;
    }
    size_t consumed = 0, written = 0;
    if (im.enc.encode(blk, block, im.out.get(), im.out_cap, consumed,
                      written) != micro_flac::FLAC_ENCODER_SUCCESS ||
        !emit(im.out.get(), written)) {
      return false;
    }
  }
  samples_in_ += frames;
  return true;
}

bool FlacEncoder::finish() {
  if (!active_) return false;
  active_ = false;
  Impl &im = *impl_;
  size_t written = 0;
  const bool ok = im.enc.finish(im.in.get(), im.in_len, im.out.get(),
                                im.out_cap, written) ==
                      micro_flac::FLAC_ENCODER_SUCCESS &&
                  emit(im.out.get(), written);
  im.in_len = 0;
  return ok;
}

}  // namespace cb

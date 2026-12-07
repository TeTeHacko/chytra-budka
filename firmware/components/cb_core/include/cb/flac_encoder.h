// flac_encoder.h — streaming FLAC encoder wrapper for cb_core.
//
// Pure C++17. Wraps micro-flac's block encoder (esphome/micro-flac, ESP
// Component Registry) behind a callback that receives encoded byte runs
// (STREAMINFO header, then one FLAC frame per call), so the caller decides
// where the bytes go (TCP socket, file, ring buffer, …).
//
// micro-flac encodes exactly one block per call; this wrapper owns the
// block-sized input accumulator and the output frame buffer, so callers can
// push any number of frames per process(). Both buffers are heap-allocated
// once in begin() and reused across bursts (on the S3 they are >4 KB, so
// SPIRAM_USE_MALLOC places them in PSRAM).
//
// Wire format choice: native FLAC stream (fLaC magic + STREAMINFO + frames),
// not OGG-FLAC. Each VAD burst opens a fresh TCP connection → STREAMINFO
// header is re-sent every burst, so resync is implicit. STREAMINFO keeps
// total samples / frame sizes "unknown" (no seekable sink to patch it).
//
// Usage:
//   cb::FlacEncoder enc;
//   cb::FlacEncoder::Config c;  // 48k mono s16 defaults
//   enc.begin(c, [](const uint8_t* p, size_t n, void* u) -> bool {
//       return ((MySink*)u)->write(p, n);
//   }, &sink);
//   while (have_frames) enc.process(samples, n_frames);
//   enc.finish();
#pragma once

#include <cstddef>
#include <cstdint>

namespace cb {

class FlacEncoder {
 public:
  // Callback signature: encoder hands you `bytes` of FLAC stream data.
  // Return false to abort the encode (next process() call will fail).
  using WriteCallback = bool (*)(const uint8_t *data, size_t bytes,
                                 void *user);

  struct Config {
    uint32_t sample_rate = 48000;
    uint8_t channels = 1;
    // Only 16 is accepted: process() takes int16 PCM.
    uint8_t bits_per_sample = 16;
    // FLAC blocksize in samples-per-channel. 4096 is the subset-compliant
    // default and yields good compression on long predictable signal (bird
    // audio = bursts of harmonics + silence).
    uint32_t blocksize = 4096;
    // 0 = fastest / largest, 8 = slowest / smallest, in the spirit of
    // libFLAC's levels (mapped onto micro-flac options in flac_encoder.cpp):
    //   0-2  fixed predictors only
    //   3-4  + LPC order 8, Rice partition order 3
    //   5-6  + Rice partition order 6
    //   7-8  + LPC order 12 (8: LPC stereo search)
    uint32_t compression_level = 5;
  };

  FlacEncoder();
  ~FlacEncoder();

  FlacEncoder(const FlacEncoder &) = delete;
  FlacEncoder &operator=(const FlacEncoder &) = delete;

  // Configure, allocate buffers (first call / larger config only), write
  // `fLaC` magic + STREAMINFO via cb. Returns false on a bad config, an
  // allocation failure, a write failure, or if already active.
  bool begin(const Config &cfg, WriteCallback cb, void *user);

  // Push `frames` samples-per-channel of interleaved int16 PCM. Full blocks
  // are encoded and written immediately, the remainder waits for the next
  // call. Returns false on encode error or write callback failure.
  bool process(const int16_t *samples, size_t frames);

  // Encode the buffered remainder as the final (short) frame and end the
  // stream. You may call begin() again for the next burst on a new TCP
  // connection.
  bool finish();

  bool active() const { return active_; }
  uint64_t samples_in() const { return samples_in_; }
  uint64_t bytes_out() const { return bytes_out_; }

  // Definition is hidden in the .cpp file (keeps micro-flac headers out of
  // every includer).
  struct Impl;

 private:
  bool emit(const uint8_t *data, size_t bytes);

  Impl *impl_ = nullptr;
  bool active_ = false;
  uint64_t samples_in_ = 0;
  uint64_t bytes_out_ = 0;
};

}  // namespace cb

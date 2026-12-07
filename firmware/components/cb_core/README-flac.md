# FLAC encoder (micro-flac)

`cb::FlacEncoder` (in `cb_core`) wraps
[`esphome/micro-flac`](https://components.espressif.com/components/esphome/micro-flac),
a FLAC encoder written for the ESP32-S3: Xtensa assembly for LPC, no heap
allocation of its own (≈2.1 KB object + up to ≈4.3 KB task stack),
joint-stereo channel assignment, optional LPC and Rice partitioning,
Apache-2.0. It replaced the vendored libFLAC 1.5.0 (issue #26).

## Where it comes from

- **Firmware:** ESP Component Registry dependency in
  `firmware/main/idf_component.yml`, pinned to an exact version (0.x API).
  `cb_core` lists it in `PRIV_REQUIRES`. Kconfig: Ogg off in
  `sdkconfig.defaults` (native FLAC framing only); Xtensa asm, LPC and Rice
  partitioning stay at their default (compiled in).
- **Native tests** (`firmware/tests/native`): the Makefile downloads the same
  pinned version from the registry and compiles its portable C++ encoder
  sources. `test_flac_encoder` decodes with the system libFLAC, so the encoder
  is checked against an independent decoder, bit-exact.

A version bump is one line in `idf_component.yml` (Renovate does it); the
firmware PR check builds it and the native tests download it.

## How the wrapper uses it

micro-flac encodes exactly one block per `encode()` call and never buffers.
`audio.cpp` feeds 256 frames at a time, so the wrapper owns a one-block input
accumulator (4096 × 2 ch × 2 B = 16 KB) and a frame output buffer
(`get_max_output_bytes()`). Both are allocated once in `begin()` with
`new (std::nothrow)` and reused across bursts; at >4 KB they land in PSRAM
(`SPIRAM_MALLOC_ALWAYSINTERNAL=4096`). An allocation failure makes `begin()`
return false and `audio.cpp` falls back to PCM. Whole blocks that arrive
aligned are encoded straight from the caller's buffer.

The stream is native FLAC: `fLaC` + STREAMINFO, then frames. The header is
written once at `begin()` with total samples, frame sizes and MD5 "unknown"
(nothing to seek back to on an HTTP POST); ffmpeg and `flac -t` accept that.

`Config::compression_level` keeps libFLAC's 0–8 scale and maps it onto
micro-flac options (see `flac_encoder.h`). The firmware uses 5: LPC order 8,
Rice partition order 6.

## Bench numbers (2026-10-26, `ex01`, 16 kHz stereo L == R, level 5)

| | libFLAC 1.5.0 | micro-flac 0.3.0 |
| --- | --- | --- |
| `audio` task CPU, continuous stream (core 1, 5 min) | 9.2 % | 6.4 % |
| `audio` task free stack (of 8 KB) | 5956 B | 4108 B |
| Library flash (`idf.py size-components`) | 78.6 KB | 50.2 KB |
| Whole image | 2 206 528 B | 2 169 376 B (−37 KB) |
| Static DRAM | — | unchanged |
| Real 39 s bench recording, size vs PCM | 15.02 % | 14.69 % |

CPU was measured with `CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS` from the
FreeRTOS run-time counters (delta over the window), same procedure for both
builds, `power_profile=max`. The `audio` figure includes I²S reads, VAD and
the HTTP send, not only the encoder. Levels 8 vs 5 differ by <0.1 % on the
recording, so 5 stays the default.

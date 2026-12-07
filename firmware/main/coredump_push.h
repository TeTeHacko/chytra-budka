/* coredump_push.h — send the stored coredump to the manager (#214).
 *
 * cmd/coredump {"send":true} → one signed (CB-Sig) POST of the raw dump to
 * <ingest>/<device id>/coredump with Content-Length (no chunked upload),
 * headers X-Coredump-Sha / X-Coredump-Crc. One attempt: the upload is capped
 * at 60 s, the answer at 150 s (the manager decodes + reports before it
 * answers, 202). Refused while a stream push runs. Never erases: the dump stays until the manager has
 * decoded + reported it and sends {"erase":true}. Not the old MQTT shipper
 * (forced off in field builds: it crashed a weak-link unit).
 *
 * Status, retained, no secrets, on <id>/diag/coredump_send:
 *   {"status":"sending"|"sent"|"none"|"busy"|"no-cert"|"no-url"|"too-big"|
 *             "nomem"|"connect"|"io"|"timeout"|"http","http":N,"bytes":N} */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* MQTT task (internal-RAM stack): reads the dump into PSRAM and starts the
 * upload task. Never blocks on the network. */
void coredump_push_command(void);

#ifdef __cplusplus
}
#endif

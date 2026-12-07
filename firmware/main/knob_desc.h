/* knob_desc.h — one or two sentences per config knob, Czech + English (#187).
 *
 * Published as "dcs" / "den" in meta/cfg/<key>, next to "def", so the manager
 * can say what a number means and offer "reset to default". Pure C (string
 * table + pattern match), so firmware/tests/native checks every knob has a
 * text and that the texts fit the meta buffer. Strings live in flash.
 *
 * Patterns: '#' = one or more digits (soil#_dry → soil1_dry … soil4_dry),
 * '*' = one or more [a-z0-9] (pin_*_inv → pin_d3_inv, pin_x12_inv). The
 * first match in table order wins, so list exact keys before patterns that
 * would also match them. */
#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Upper bound on one text in bytes (UTF-8, before JSON escaping — the texts
 * contain no character that needs escaping; the native test enforces both). */
#define KNOB_DESC_MAX 300

/* meta/cfg/<key> body buffer: labels (2 × 160) + texts (2 × KNOB_DESC_MAX) +
 * schema fields + the longest select option list. Heap, transient. */
#define KNOB_META_BODY_CAP 1536

typedef struct {
    const char *pat;
    const char *cs;
    const char *en;
} knob_desc_t;

/* The description for `key`, or NULL when the table has none. */
const knob_desc_t *knob_desc_for(const char *key);

/* Pattern match as described above (exposed for the native test). */
int knob_desc_match(const char *pat, const char *key);

/* Table access for the native test. */
size_t knob_desc_count(void);
const knob_desc_t *knob_desc_at(size_t i);

#ifdef __cplusplus
}
#endif

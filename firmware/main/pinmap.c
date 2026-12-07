/* pinmap.c — pin map v2 model. See pinmap.h and firmware/PINMAP_V2.md. */
#include "pinmap.h"

#include <stdio.h>
#include <stdarg.h>
#include <string.h>

/* ── slots ─────────────────────────────────────────────────────────────── */

/* d0..d7 = GPIO 1–6, 43, 44; d8..d10 = GPIO 7, 8, 9 (Sense microSD: CLK,
 * DAT0, CMD — config.h's comment swaps D9/D10, CMD is GPIO9 = d10). */
static const int8_t NATIVE_GPIO[PM_NATIVE_SLOTS] = {1, 2, 3, 4, 5, 6, 43, 44, 7, 8, 9};

int pm_slot_from_name(const char *n) {
    if (!n || !n[0] || !n[1]) return -1;
    if (n[0] == 'd') {
        int v = 0, i = 1;
        for (; n[i] >= '0' && n[i] <= '9' && i < 3; i++) v = v * 10 + (n[i] - '0');
        if (n[i] || i == 1 || v >= PM_NATIVE_SLOTS || (i == 3 && n[1] == '0')) return -1;
        return v;
    }
    if (n[0] == 'x' && n[1] >= '1' && n[1] <= '0' + PM_XP_MAX && n[2] >= '0' && n[2] <= '7' &&
        !n[3])
        return PM_NATIVE_SLOTS + (n[1] - '1') * PM_XP_PINS + (n[2] - '0');
    return -1;
}

void pm_slot_name(int s, char out[PM_SLOT_NAME_MAX]) {
    if (s < 0 || s >= PM_SLOTS)
        snprintf(out, PM_SLOT_NAME_MAX, "?");
    /* The % only bounds the digits for gcc's -Wformat-truncation (gcc 13
     * can't see the range checks; #243): native slots < 100, xp ≤ 9, pin ≤ 7. */
    else if (s < PM_NATIVE_SLOTS)
        snprintf(out, PM_SLOT_NAME_MAX, "d%u", (unsigned)s % 100u);
    else
        snprintf(out, PM_SLOT_NAME_MAX, "x%u%u", (unsigned)pm_slot_xp(s) % 10u,
                 (unsigned)pm_slot_xp_pin(s) % 10u);
}

bool pm_slot_is_native(int s) { return s >= 0 && s < PM_NATIVE_SLOTS; }
int pm_slot_gpio(int s) { return pm_slot_is_native(s) ? NATIVE_GPIO[s] : -1; }
int pm_slot_xp(int s) {
    return (s >= PM_NATIVE_SLOTS && s < PM_SLOTS) ? 1 + (s - PM_NATIVE_SLOTS) / PM_XP_PINS : 0;
}
int pm_slot_xp_pin(int s) { return pm_slot_xp(s) ? (s - PM_NATIVE_SLOTS) % PM_XP_PINS : -1; }

unsigned pm_slot_traits(int s) {
    if (s < 0 || s >= PM_SLOTS) return 0;
    if (!pm_slot_is_native(s)) return PM_T_IN;
    int g = NATIVE_GPIO[s];
    unsigned t = PM_T_PWM | PM_T_IN;
    if (g >= 1 && g <= 10) t |= PM_T_ADC;    /* ADC1 */
    if (g >= 0 && g <= 21) t |= PM_T_WAKE;   /* RTC GPIO */
    if (s >= 8) t |= PM_T_SD;
    return t;
}

/* ── kinds ─────────────────────────────────────────────────────────────── */

#define K_IN      0x01
#define K_OUT     0x02
#define K_WAKE    0x04   /* a deep-sleep wake source */
#define K_PWM     0x08   /* needs LEDC/I2S */
#define K_ADC     0x10   /* needs an ADC pad */
#define K_ADCPREF 0x20   /* ADC preferred, digital fallback */
#define K_NATIVE  0x40   /* native pads only (buses, sonar, irq, PWM) */
#define K_XP      0x80   /* expander pins only (chg_ce, #182) */

static const struct {
    const char *name;
    uint8_t     cap;
    uint8_t     flags;
    pm_kind_t   pair;
} KIND[PK__COUNT] = {
    [PK_NONE]        = {"none",        0, 0, PK_NONE},
    [PK_REED]        = {"reed",        4, K_IN | K_WAKE, PK_NONE},
    [PK_PIR]         = {"pir",         4, K_IN | K_WAKE, PK_NONE},
    [PK_BUTTON]      = {"button",      0, K_IN | K_WAKE, PK_NONE},
    [PK_IRQ]         = {"irq",         0, K_IN | K_NATIVE, PK_NONE},
    [PK_IR_LED]      = {"ir_led",      0, K_OUT | K_PWM | K_NATIVE, PK_NONE},
    [PK_BUZZER]      = {"buzzer",      0, K_OUT | K_PWM | K_NATIVE, PK_NONE},
    [PK_PCM]         = {"pcm",         0, K_OUT | K_PWM | K_NATIVE, PK_NONE},
    [PK_CAPTURE_LED] = {"capture_led", 0, K_OUT, PK_NONE},
    [PK_I2C0_SDA]    = {"i2c0_sda",    0, K_NATIVE, PK_I2C0_SCL},
    [PK_I2C0_SCL]    = {"i2c0_scl",    0, K_NATIVE, PK_I2C0_SDA},
    [PK_I2C1_SDA]    = {"i2c1_sda",    0, K_NATIVE, PK_I2C1_SCL},
    [PK_I2C1_SCL]    = {"i2c1_scl",    0, K_NATIVE, PK_I2C1_SDA},
    [PK_UART_TX]     = {"uart_tx",     0, K_NATIVE, PK_UART_RX},
    [PK_UART_RX]     = {"uart_rx",     0, K_NATIVE, PK_UART_TX},
    [PK_MC_TX]       = {"mc_tx",       0, K_NATIVE, PK_NONE},
    [PK_SONAR]       = {"sonar",       0, K_NATIVE, PK_NONE},
    [PK_SOIL]        = {"soil",        4, K_IN | K_ADC, PK_NONE},
    [PK_LEVEL]       = {"level",       4, K_IN | K_ADCPREF, PK_NONE},
    [PK_PUMP]        = {"pump",        4, K_OUT, PK_NONE},
    [PK_POWER]       = {"power",       8, K_OUT, PK_NONE},
    [PK_CHG_CE]      = {"chg_ce",      0, K_OUT | K_XP, PK_NONE},
};

const char *pm_kind_name(pm_kind_t k) { return (k >= 0 && k < PK__COUNT) ? KIND[k].name : "?"; }
int pm_kind_cap(pm_kind_t k) { return (k >= 0 && k < PK__COUNT) ? KIND[k].cap : 0; }
bool pm_kind_is_input(pm_kind_t k) { return k > 0 && k < PK__COUNT && (KIND[k].flags & K_IN); }
bool pm_kind_is_output(pm_kind_t k) { return k > 0 && k < PK__COUNT && (KIND[k].flags & K_OUT); }

bool pm_parse_fn(const char *s, pm_fn_t *out) {
    if (!s) return false;
    const char *dot = strchr(s, '.');
    size_t nl = dot ? (size_t)(dot - s) : strlen(s);
    for (int k = 0; k < PK__COUNT; k++) {
        if (strlen(KIND[k].name) != nl || strncmp(s, KIND[k].name, nl) != 0) continue;
        int ch = 0;
        if (dot) {
            /* exactly one digit 1..cap — "pump.01", "pump.1x" are refused */
            if (!dot[1] || dot[2] || dot[1] < '1' || dot[1] > '9') return false;
            ch = dot[1] - '0';
            if (KIND[k].cap == 0 || ch > KIND[k].cap) return false;
        } else if (KIND[k].cap) {
            ch = 1;   /* a bare repeatable kind means channel 1 */
        }
        out->kind = (pm_kind_t)k;
        out->ch = (uint8_t)ch;
        return true;
    }
    return false;
}

void pm_format_fn(pm_fn_t f, char out[PM_FN_MAX]) {
    if (f.kind <= PK_NONE || f.kind >= PK__COUNT)
        snprintf(out, PM_FN_MAX, "none");
    else if (KIND[f.kind].cap)
        snprintf(out, PM_FN_MAX, "%s.%u", KIND[f.kind].name, (unsigned)f.ch);
    else
        snprintf(out, PM_FN_MAX, "%s", KIND[f.kind].name);
}

/* ── validation ────────────────────────────────────────────────────────── */

/* Is the load on `s` ON while the pin is released? (§3.5 rule 5) */
static bool released_on(const pm_ctx_t *c, int s) {
    int k = pm_slot_xp(s);
    if (k && (c->xp_type[k] == XP_PCF8574 || c->xp_type[k] == XP_PCF8574A))
        return !c->inv[s];   /* a PCF8574 pin powers up high: on unless active-low */
    return c->released_on[s];
}

static pm_check_t refuse(const char *why) { return (pm_check_t){PM_REFUSE, 0, why}; }

pm_check_t pm_check_set(const pm_ctx_t *c, int s, pm_fn_t f) {
    pm_check_t r = {PM_OK, 0, NULL};
    if (s < 0 || s >= PM_SLOTS) return refuse("no such slot");
    if (f.kind <= PK_NONE) return r;
    if (f.kind >= PK__COUNT) return refuse("unknown function");
    uint8_t fl = KIND[f.kind].flags;
    if ((KIND[f.kind].cap == 0) != (f.ch == 0) || f.ch > KIND[f.kind].cap)
        return refuse("bad channel");
    unsigned t = pm_slot_traits(s);
    int k = pm_slot_xp(s);

    if (k) {
        if (c->xp_type[k] == XP_NONE) return refuse("expander not configured");
        if (fl & K_NATIVE) return refuse("native pads only (bus, PWM, sonar, irq)");
        if (fl & K_ADC) return refuse("needs an ADC pad");
        if (fl & K_WAKE) r.warn |= PM_W_WAKE_ON_XP;
        if (fl & K_IN) {
            if (!c->xp_irq[k]) r.warn |= PM_W_POLLED;
            if (c->xp_type[k] == XP_TCA9534 && (f.kind == PK_REED || f.kind == PK_BUTTON))
                r.warn |= PM_W_NEEDS_PULLUP;
        }
        if (f.kind == PK_LEVEL) r.warn |= PM_W_LEVEL_DIGITAL;
    } else {
        /* #182: the charger gate lives on the expander so it survives an ESP
         * reset/deep sleep at its level; the pin layer drives no native one. */
        if (fl & K_XP) return refuse("expander pins only");
        if ((t & PM_T_SD) && c->sd_enabled) return refuse("microSD pin while sd_enabled");
        if ((fl & K_WAKE) && !(t & PM_T_WAKE)) return refuse("wake source needs an RTC pad");
        if ((fl & K_ADC) && !(t & PM_T_ADC)) return refuse("needs an ADC pad");
        if ((fl & K_ADCPREF) && !(t & PM_T_ADC)) r.warn |= PM_W_LEVEL_DIGITAL;
        if ((f.kind == PK_PUMP || f.kind == PK_POWER) && (s == 6 || s == 7))
            r.warn |= PM_W_BOOT_GLITCH;
    }
    if (f.kind == PK_PUMP && released_on(c, s))
        return refuse("pump on a pin that is ON while released (PCF8574 needs inv)");
    if (f.kind == PK_POWER && released_on(c, s)) r.warn |= PM_W_RELEASED_ON;
    /* #182: released must mean "no charging" (R36 holds the Q6 gate low) */
    if (f.kind == PK_CHG_CE && released_on(c, s))
        return refuse("charger /CE on a pin that is ON while released");
    return r;
}

const char *pm_check_xp(const pm_ctx_t *c, int k, pm_xp_type_t t, uint8_t a) {
    if (k < 1 || k > PM_XP_MAX) return "no such expander";
    if (t == XP_NONE) return NULL;
    if (t == XP_PCF8574A) {
        if (a < 0x38 || a > 0x3F) return "PCF8574A address must be 0x38..0x3F";
        if (a == 0x3C) return "0x3C is the OLED";
    } else if (a < 0x20 || a > 0x27) {
        return "TCA9534/PCF8574 address must be 0x20..0x27";
    }
    for (int j = 1; j <= PM_XP_MAX; j++)
        if (j != k && c->xp_type[j] != XP_NONE && c->xp_addr[j] == a)
            return "another expander has this address";
    return NULL;
}

/* ── meta/pins (#127) ──────────────────────────────────────────────────── */

const pm_released_t PM_RELEASED_ON[] = {
    {"rev4", "x17"},     /* radio 5 V, 100 k pull-up */
    {"rev4.4", "x17"},
    {"garden", "d10"},   /* LED enable, 100 k pull-up */
};
const int PM_RELEASED_ON_N = sizeof(PM_RELEASED_ON) / sizeof(PM_RELEASED_ON[0]);

static const struct {
    unsigned bit;
    const char *name;
} WARN_NAMES[] = {
    {PM_W_WAKE_ON_XP, "wake_on_xp"},     {PM_W_POLLED, "polled"},
    {PM_W_NEEDS_PULLUP, "needs_pullup"}, {PM_W_LEVEL_DIGITAL, "level_digital"},
    {PM_W_BOOT_GLITCH, "boot_glitch"},   {PM_W_RELEASED_ON, "released_on"},
    {PM_W_DUPLICATE, "duplicate"},       {PM_W_HALF_PAIR, "half_pair"},
    {PM_W_DANGLING_PWR, "dangling_pwr"}, {PM_W_PUMP_MAX_ON, "pump_max_on"},
    {PM_W_UNGUARDED, "unguarded"},
};

typedef struct {
    char *b;
    size_t cap, n;
    bool ok;
} jb_t;

static void jb(jb_t *j, const char *fmt, ...) {
    if (!j->ok) return;
    va_list ap;
    va_start(ap, fmt);
    int w = vsnprintf(j->b + j->n, j->cap - j->n, fmt, ap);
    va_end(ap);
    if (w < 0 || (size_t)w >= j->cap - j->n) {
        j->ok = false;
        return;
    }
    j->n += (size_t)w;
}

static void jb_flags(jb_t *j, unsigned v, const unsigned *bits, const char *const *names, int n) {
    jb(j, "[");
    bool first = true;
    for (int i = 0; i < n; i++) {
        if (!(v & bits[i])) continue;
        jb(j, "%s\"%s\"", first ? "" : ",", names[i]);
        first = false;
    }
    jb(j, "]");
}

size_t pm_meta_json(char *buf, size_t cap) {
    static const unsigned KB[] = {K_IN, K_OUT, K_WAKE, K_PWM, K_ADC, K_ADCPREF, K_NATIVE, K_XP};
    static const char *const KN[] = {"in", "out", "wake", "pwm", "adc", "adcpref", "native", "xp"};
    static const unsigned TB[] = {PM_T_PWM, PM_T_ADC, PM_T_WAKE, PM_T_IN, PM_T_SD};
    static const char *const TN[] = {"pwm", "adc", "wake", "in", "sd"};
    if (!buf || !cap) return 0;
    jb_t j = {buf, cap, 0, true};
    jb(&j, "{\"v\":%d,\"kinds\":[", PM_META_V);
    for (int k = 1; k < PK__COUNT; k++) {
        jb(&j, "%s{\"n\":\"%s\",\"cap\":%d,\"f\":", k > 1 ? "," : "", KIND[k].name,
           KIND[k].cap);
        jb_flags(&j, KIND[k].flags, KB, KN, 8);
        if (KIND[k].pair != PK_NONE) jb(&j, ",\"pair\":\"%s\"", KIND[KIND[k].pair].name);
        jb(&j, "}");
    }
    jb(&j, "],\"slots\":[");
    for (int s = 0; s < PM_NATIVE_SLOTS; s++) {
        char name[PM_SLOT_NAME_MAX];
        pm_slot_name(s, name);
        jb(&j, "%s{\"s\":\"%s\",\"gpio\":%d,\"t\":", s ? "," : "", name, pm_slot_gpio(s));
        jb_flags(&j, pm_slot_traits(s), TB, TN, 5);
        jb(&j, "}");
    }
    jb(&j, "],\"xslot\":{\"xp\":%d,\"pins\":%d,\"t\":", PM_XP_MAX, PM_XP_PINS);
    jb_flags(&j, pm_slot_traits(PM_NATIVE_SLOTS), TB, TN, 5);
    jb(&j, "},\"warn\":{");
    for (size_t i = 0; i < sizeof(WARN_NAMES) / sizeof(WARN_NAMES[0]); i++)
        jb(&j, "%s\"%u\":\"%s\"", i ? "," : "", WARN_NAMES[i].bit, WARN_NAMES[i].name);
    /* Address rules straight from pm_check_xp on an empty context: the
     * accepted span per type, and what it refuses inside it (0x3C, the OLED). */
    jb(&j, "},\"xp\":{");
    static const struct {
        pm_xp_type_t t;
        const char *n;
    } XT[] = {{XP_TCA9534, "tca9534"}, {XP_PCF8574, "pcf8574"}, {XP_PCF8574A, "pcf8574a"}};
    static pm_ctx_t empty;   /* zeroed: no other expander configured */
    for (size_t i = 0; i < sizeof(XT) / sizeof(XT[0]); i++) {
        int lo = -1, hi = -1;
        for (int a = 0; a < 128; a++)
            if (!pm_check_xp(&empty, 1, XT[i].t, (uint8_t)a)) {
                if (lo < 0) lo = a;
                hi = a;
            }
        jb(&j, "%s\"%s\":{\"min\":%d,\"max\":%d,\"reserved\":[", i ? "," : "", XT[i].n, lo, hi);
        bool first = true;
        for (int a = lo; lo >= 0 && a <= hi; a++)
            if (pm_check_xp(&empty, 1, XT[i].t, (uint8_t)a)) {
                jb(&j, "%s%d", first ? "" : ",", a);
                first = false;
            }
        jb(&j, "]}");
    }
    jb(&j, "},\"released_on\":{");
    for (int i = 0; i < PM_RELEASED_ON_N; i++)
        jb(&j, "%s\"%s\":[\"%s\"]", i ? "," : "", PM_RELEASED_ON[i].board, PM_RELEASED_ON[i].slot);
    jb(&j, "}}");
    return j.ok ? j.n : 0;
}

/* ── whole map ─────────────────────────────────────────────────────────── */

void pm_resolve(const pm_ctx_t *c, const pm_map_t *m, int pump_max_on, pm_resolved_t *o) {
    memset(o, 0, sizeof(*o));
    bool seen[PK__COUNT][9] = {{false}};
    for (int s = 0; s < PM_SLOTS; s++) {
        pm_fn_t f = m->fn[s];
        if (f.kind <= PK_NONE || f.kind >= PK__COUNT) continue;
        pm_check_t ck = pm_check_set(c, s, f);
        o->warn[s] = ck.warn;
        if (ck.verdict == PM_REFUSE) continue;
        if (seen[f.kind][f.ch]) {   /* the first slot in slot order wins */
            o->warn[s] |= PM_W_DUPLICATE;
            continue;
        }
        seen[f.kind][f.ch] = true;
        o->available[s] = true;
    }
    for (int s = 0; s < PM_SLOTS; s++) {
        if (!o->available[s]) continue;
        pm_fn_t f = m->fn[s];
        pm_kind_t pair = KIND[f.kind].pair;
        if (pair != PK_NONE && !seen[pair][0]) o->warn[s] |= PM_W_HALF_PAIR;
        if (f.kind == PK_PUMP && !seen[PK_LEVEL][f.ch] && !seen[PK_LEVEL][1])
            o->warn[s] |= PM_W_UNGUARDED;
    }
    for (int s = 0; s < PM_SLOTS; s++) {
        int rail = m->pwr[s];
        if (rail && m->fn[s].kind != PK_NONE && (rail > 8 || !seen[PK_POWER][rail]))
            o->warn[s] |= PM_W_DANGLING_PWR;
    }
    if (pump_max_on > 1) o->map_warn |= PM_W_PUMP_MAX_ON;
}

int pm_find(const pm_map_t *m, const pm_resolved_t *r, pm_kind_t k, int ch) {
    for (int s = 0; s < PM_SLOTS; s++)
        if (m->fn[s].kind == k && m->fn[s].ch == ch && (!r || r->available[s])) return s;
    return -1;
}

/* ── migration from v1 ─────────────────────────────────────────────────── */

/* The v1 int enum, frozen: main 0..17 + the rev4 branch's irq 18, level 19.
 * Never edit — NVS on fielded boards holds these numbers. */
#define V1_OLED_PWR 12
static const pm_kind_t V1_KIND[] = {
    PK_NONE, PK_REED, PK_PIR, PK_IR_LED, PK_CAPTURE_LED, PK_I2C0_SDA, PK_I2C0_SCL,
    PK_I2C1_SDA, PK_I2C1_SCL, PK_UART_TX, PK_UART_RX, PK_BUTTON,
    PK_NONE /* 12 oled_pwr: becomes a rail, see below */,
    PK_BUZZER, PK_PCM, PK_SONAR, PK_SOIL, PK_MC_TX, PK_IRQ, PK_LEVEL,
};
#define V1_N ((int)(sizeof(V1_KIND) / sizeof(V1_KIND[0])))

/* The v1 compile defaults per build (app_config.c before v2), frozen. */
static const int8_t V1_DEF_RELEASE[PM_V1_SLOTS] = {1, 2, 3, 4, 11, 13, 5, 6};
static const int8_t V1_DEF_BENCH[PM_V1_SLOTS] = {1, 2, 3, 11, 5, 6, 13, 4};

int32_t pm_v1_default(int s, bool debug_build) {
    if (s < 0 || s >= PM_V1_SLOTS) return 0;
    return debug_build ? V1_DEF_BENCH[s] : V1_DEF_RELEASE[s];
}

static int32_t effective(const pm_v1_t *v, int s, bool dbg) {
    return v->stored[s] >= 0 ? v->stored[s] : pm_v1_default(s, dbg);
}

void pm_migrate_v1(const pm_v1_t *v, bool dbg, pm_migrated_t *o) {
    memset(o, 0, sizeof(*o));
    int next_ch[PK__COUNT] = {0};
    for (int s = 0; s < PM_V1_SLOTS; s++) {
        int32_t ord = effective(v, s, dbg);
        pm_fn_t f = {PK_NONE, 0};
        if (ord == V1_OLED_PWR) {
            f = (pm_fn_t){PK_POWER, (uint8_t)(++next_ch[PK_POWER])};
            if (!o->oled_rail) o->oled_rail = f.ch;   /* one OLED supply */
        } else if (ord >= 0 && ord < V1_N) {
            f.kind = V1_KIND[ord];
            if (KIND[f.kind].cap) {
                /* channel = order among the slots of this kind, as v1 does */
                int ch = ++next_ch[f.kind];
                if (ch > KIND[f.kind].cap) {
                    f.kind = PK_NONE;
                    o->unknown++;
                } else {
                    f.ch = (uint8_t)ch;
                }
            }
        } else {
            o->unknown++;
        }
        o->map.fn[s] = f;   /* verbatim: no set-time refusals (§8.4) */
    }
}

bool pm_v1_any_stored(const pm_v1_t *v) {
    for (int s = 0; s < PM_V1_SLOTS; s++)
        if (v->stored[s] >= 0) return true;
    return false;
}

uint32_t pm_v1_hash(const pm_v1_t *v, bool dbg) {
    uint32_t h = 2166136261u;   /* FNV-1a */
    for (int s = 0; s < PM_V1_SLOTS; s++) {
        uint32_t x = (uint32_t)effective(v, s, dbg);
        for (int b = 0; b < 4; b++) {
            h ^= (x >> (8 * b)) & 0xFF;
            h *= 16777619u;
        }
    }
    h ^= dbg ? 0xB5u : 0x5Au;
    h *= 16777619u;
    return h ? h : 1;   /* 0 is reserved for "no marker" */
}

/* ── wiring keys (#134) — keep equal to the manager's DANGER_CFG_RE ──── */
static const char *skip_digits(const char *p) {
    if (*p < '0' || *p > '9') return NULL;
    while (*p >= '0' && *p <= '9') p++;
    return p;
}

bool pm_cfg_is_wiring(const char *key) {
    static const char *const EXACT[] = {
        "xp_poll_ms", "sd_enabled", "oled_pwr", "mc_pwr", "uart_baud", "board",
    };
    if (!key) return false;
    for (size_t i = 0; i < sizeof(EXACT) / sizeof(EXACT[0]); i++)
        if (strcmp(key, EXACT[i]) == 0) return true;
    const char *p;
    if (strncmp(key, "pin_", 4) == 0 && (key[4] == 'd' || key[4] == 'x') &&
        (p = skip_digits(key + 5)) != NULL)
        return *p == 0 || strcmp(p, "_inv") == 0 || strcmp(p, "_pwr") == 0 ||
               (key[4] == 'd' && strcmp(p, "_fn") == 0);
    if (strncmp(key, "xp", 2) == 0 && (p = skip_digits(key + 2)) != NULL)
        return strcmp(p, "_type") == 0 || strcmp(p, "_addr") == 0 || strcmp(p, "_irq") == 0;
    if (strncmp(key, "pwr", 3) == 0 && (p = skip_digits(key + 3)) != NULL)
        return strcmp(p, "_mode") == 0;
    return false;
}

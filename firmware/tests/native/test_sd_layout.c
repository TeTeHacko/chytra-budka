/* test_sd_layout.c — host unit tests for the pure SD layout/retention logic.
 * No FATFS, no ESP-IDF; sd_layout.c is plain libc. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "sd_layout.h"

static int g_checks = 0;
#define CHECK(cond)                                                      \
    do {                                                                 \
        g_checks++;                                                      \
        if (!(cond)) {                                                   \
            fprintf(stderr, "  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            return 1;                                                    \
        }                                                                \
    } while (0)

/* A struct tm with year>=2024 → "valid clock"; else pre-SNTP. */
static struct tm mk_tm(int y, int mo, int d, int h, int mi, int s) {
    struct tm t;
    memset(&t, 0, sizeof(t));
    t.tm_year = y - 1900;
    t.tm_mon = mo - 1;
    t.tm_mday = d;
    t.tm_hour = h;
    t.tm_min = mi;
    t.tm_sec = s;
    return t;
}

static int test_paths(void) {
    char buf[SD_LAYOUT_LEAF_MAX];

    struct tm good = mk_tm(2026, 6, 4, 14, 30, 22);
    CHECK(sd_layout_time_valid(&good));
    char day[SD_LAYOUT_DAY_LEN];
    CHECK(sd_layout_day_for_time(&good, day, sizeof(day)) == true);
    CHECK(strcmp(day, "2026-06-04") == 0);
    sd_layout_leaf_name(&good, "aa_bb", "pir", 42, buf, sizeof(buf));
    CHECK(strcmp(buf, "143022_0000000042_aa_bb_pir.jpg") == 0);

    /* Same wall-clock second, different boot seq → distinct names that still
     * sort chronologically (newer seq sorts later/greater). */
    char a[SD_LAYOUT_LEAF_MAX], b[SD_LAYOUT_LEAF_MAX];
    sd_layout_leaf_name(&good, "aa_bb", "pir", 7, a, sizeof(a));
    sd_layout_leaf_name(&good, "aa_bb", "pir", 8, b, sizeof(b));
    CHECK(strcmp(a, b) != 0);
    CHECK(strcmp(a, b) < 0);  /* seq 7 < seq 8 lexically */

    struct tm pre = mk_tm(1970, 1, 1, 0, 0, 5);
    CHECK(!sd_layout_time_valid(&pre));
    CHECK(sd_layout_day_for_time(&pre, day, sizeof(day)) == false);
    CHECK(strcmp(day, "boot") == 0);
    sd_layout_leaf_name(&pre, "aa_bb", "mqtt", 7, buf, sizeof(buf));
    CHECK(strcmp(buf, "boot-0000000007_aa_bb_mqtt.jpg") == 0);

    /* NULL mac/trig fall back, don't crash. */
    sd_layout_leaf_name(&good, NULL, NULL, 0, buf, sizeof(buf));
    CHECK(strcmp(buf, "143022_0000000000_unknown_unk.jpg") == 0);

    /* The trigger tag is still recoverable from the seq-bearing leaf. */
    char trig[16];
    sd_layout_trigger_of("143022_0000000042_aa_bb_pir.jpg", trig, sizeof(trig));
    CHECK(strcmp(trig, "pir") == 0);
    return 0;
}

static int test_classify(void) {
    CHECK(sd_layout_is_date_dir("2026-06-04"));
    CHECK(!sd_layout_is_date_dir("2026-6-04"));   /* not zero-padded */
    CHECK(!sd_layout_is_date_dir("2026/06/04"));  /* wrong separator */
    CHECK(!sd_layout_is_date_dir("2026-06-040")); /* too long */
    CHECK(!sd_layout_is_date_dir("boot"));

    CHECK(sd_layout_classify("2026-06-04") == SD_BUCKET_DATE);
    CHECK(sd_layout_classify("boot") == SD_BUCKET_BOOT);
    CHECK(sd_layout_classify("20240615-143022_aa_pir.jpg") == SD_BUCKET_ROOT_JPG);
    CHECK(sd_layout_classify("photo.JPG") == SD_BUCKET_ROOT_JPG);  /* case-insens */
    CHECK(sd_layout_classify(".") == SD_BUCKET_OTHER);
    CHECK(sd_layout_classify("..") == SD_BUCKET_OTHER);
    CHECK(sd_layout_classify("System Volume Information") == SD_BUCKET_OTHER);
    CHECK(sd_layout_classify("notes.txt") == SD_BUCKET_OTHER);
    return 0;
}

static int test_ordering(void) {
    /* root < boot < earliest date < later date. */
    CHECK(sd_layout_bucket_cmp_oldest_first("root", "boot") < 0);
    CHECK(sd_layout_bucket_cmp_oldest_first("boot", "2024-01-01") < 0);
    CHECK(sd_layout_bucket_cmp_oldest_first("root", "2024-01-01") < 0);
    CHECK(sd_layout_bucket_cmp_oldest_first("2024-01-01", "2026-06-04") < 0);
    CHECK(sd_layout_bucket_cmp_oldest_first("2026-06-04", "2024-01-01") > 0);
    CHECK(sd_layout_bucket_cmp_oldest_first("2026-06-04", "2026-06-04") == 0);
    CHECK(sd_layout_bucket_cmp_oldest_first("boot", "root") > 0);

    /* descending leaf comparator: newer (lexically larger) first. */
    const char *a = "143000_x_pir.jpg";
    const char *b = "090000_x_pir.jpg";
    const char *pa = a, *pb = b;
    CHECK(sd_layout_name_cmp_desc(&pa, &pb) < 0);  /* a before b (a newer) */
    CHECK(sd_layout_name_cmp_desc(&pb, &pa) > 0);
    return 0;
}

static int test_age(void) {
    struct tm now = mk_tm(2026, 6, 4, 12, 0, 0);
    /* keep_days = 30 */
    CHECK(sd_layout_day_older_than("2026-05-01", &now, 30) == true);   /* 34 d */
    CHECK(sd_layout_day_older_than("2026-05-20", &now, 30) == false);  /* 15 d */
    CHECK(sd_layout_day_older_than("2026-06-04", &now, 30) == false);  /* today */
    /* Exact boundary: keep_days days old is KEPT, keep_days+1 is pruned. */
    CHECK(sd_layout_day_older_than("2026-05-05", &now, 30) == false);  /* exactly 30 d */
    CHECK(sd_layout_day_older_than("2026-05-04", &now, 30) == true);   /* 31 d */
    /* keep_days <= 0 → age prune off. */
    CHECK(sd_layout_day_older_than("2020-01-01", &now, 0) == false);
    /* non-date buckets handled by the space pass, never aged. */
    CHECK(sd_layout_day_older_than("root", &now, 30) == false);
    CHECK(sd_layout_day_older_than("boot", &now, 30) == false);
    /* year boundary sanity */
    struct tm ny = mk_tm(2026, 1, 5, 0, 0, 0);
    CHECK(sd_layout_day_older_than("2025-12-01", &ny, 30) == true);   /* 35 d */
    CHECK(sd_layout_day_older_than("2025-12-20", &ny, 30) == false);  /* 16 d */
    return 0;
}

static int test_validation(void) {
    CHECK(sd_layout_valid_day_param("2026-06-04"));
    CHECK(sd_layout_valid_day_param("root"));
    CHECK(sd_layout_valid_day_param("boot"));
    CHECK(!sd_layout_valid_day_param("../etc"));
    CHECK(!sd_layout_valid_day_param("2026-6-4"));
    CHECK(!sd_layout_valid_day_param(""));

    CHECK(sd_layout_valid_leaf("143022_aa_bb_pir.jpg"));
    CHECK(!sd_layout_valid_leaf("../secret"));
    CHECK(!sd_layout_valid_leaf("a/b.jpg"));
    CHECK(!sd_layout_valid_leaf("a b.jpg"));
    CHECK(!sd_layout_valid_leaf(""));

    char d[SD_LAYOUT_DAY_LEN];
    const char *f = NULL;
    CHECK(sd_layout_photo_ref("/sdcard/2026-10-31/011502_005301_cmd.jpg", d, sizeof(d), &f));
    CHECK(strcmp(d, "2026-10-31") == 0 && strcmp(f, "011502_005301_cmd.jpg") == 0);
    CHECK(sd_layout_photo_ref("/sdcard/boot/boot-3_005301_pir.jpg", d, sizeof(d), &f));
    CHECK(strcmp(d, "boot") == 0 && strcmp(f, "boot-3_005301_pir.jpg") == 0);
    CHECK(sd_layout_photo_ref("/sdcard/20260604-143022_aa_pir.jpg", d, sizeof(d), &f));
    CHECK(strcmp(d, "root") == 0 && strcmp(f, "20260604-143022_aa_pir.jpg") == 0);
    CHECK(!sd_layout_photo_ref("/sdcard/root/x.jpg", d, sizeof(d), &f));
    CHECK(!sd_layout_photo_ref("/sdcard/2026-10-31/a/b.jpg", d, sizeof(d), &f));
    CHECK(!sd_layout_photo_ref("/sdcard/somedir/x.jpg", d, sizeof(d), &f));
    CHECK(!sd_layout_photo_ref("/sdcardx/x.jpg", d, sizeof(d), &f));
    CHECK(!sd_layout_photo_ref("/sdcard/", d, sizeof(d), &f));
    CHECK(!sd_layout_photo_ref("x.jpg", d, sizeof(d), &f));
    CHECK(!sd_layout_photo_ref("/sdcard/a-very-long-bucket-name/x.jpg", d, sizeof(d), &f));
    CHECK(!sd_layout_photo_ref("/sdcard/x.jpg", d, 4, &f));
    return 0;
}

static int test_pagination(void) {
    size_t s, e;
    sd_layout_page_slice(250, 0, 100, &s, &e);
    CHECK(s == 0 && e == 100);
    sd_layout_page_slice(250, 2, 100, &s, &e);
    CHECK(s == 200 && e == 250);   /* last page partial */
    sd_layout_page_slice(250, 9, 100, &s, &e);
    CHECK(s == 250 && e == 250);   /* out of range → empty */
    sd_layout_page_slice(250, -3, 100, &s, &e);
    CHECK(s == 0 && e == 100);     /* negative clamps to 0 */
    sd_layout_page_slice(0, 0, 100, &s, &e);
    CHECK(s == 0 && e == 0);       /* empty set */
    /* Hostile huge page must not wrap the size_t product into a bogus offset. */
    sd_layout_page_slice(250, 2000000000, 100, &s, &e);
    CHECK(s == 250 && e == 250);   /* clamped to end → empty, not wrapped */
    return 0;
}

static int test_trigger(void) {
    char t[16];
    sd_layout_trigger_of("143022_aa_bb_pir.jpg", t, sizeof(t));
    CHECK(strcmp(t, "pir") == 0);
    sd_layout_trigger_of("boot-0000000007_aa_mqtt.jpg", t, sizeof(t));
    CHECK(strcmp(t, "mqtt") == 0);
    sd_layout_trigger_of("noextension", t, sizeof(t));
    CHECK(t[0] == '\0');
    sd_layout_trigger_of("nounderscore.jpg", t, sizeof(t));
    CHECK(t[0] == '\0');
    /* real names: three-pair mactail, multi-part trigger (#140) */
    sd_layout_trigger_of("143022_0000000042_fb_fe_18_pir_2.jpg", t, sizeof(t));
    CHECK(strcmp(t, "pir_2") == 0);
    sd_layout_trigger_of("143022_0000000042_fb_fe_18_pir.jpg", t, sizeof(t));
    CHECK(strcmp(t, "pir") == 0);
    sd_layout_trigger_of("boot-0000000007_fb_fe_18_reed_open.jpg", t, sizeof(t));
    CHECK(strcmp(t, "reed_open") == 0);
    /* a trigger that looks like a hex pair stays whole after a full mactail */
    sd_layout_trigger_of("143022_0000000042_fb_fe_18_be_2.jpg", t, sizeof(t));
    CHECK(strcmp(t, "be_2") == 0);
    /* #144: 6-hex mactail, the form written since; old cards keep the above */
    sd_layout_trigger_of("143022_0000000042_0a1b2c_pir_2.jpg", t, sizeof(t));
    CHECK(strcmp(t, "pir_2") == 0);
    sd_layout_trigger_of("143022_0000000042_0a1b2c_pir.jpg", t, sizeof(t));
    CHECK(strcmp(t, "pir") == 0);
    sd_layout_trigger_of("boot-0000000007_0a1b2d_reed_open.jpg", t, sizeof(t));
    CHECK(strcmp(t, "reed_open") == 0);
    /* a hex-looking trigger after a 6-hex mactail stays whole */
    sd_layout_trigger_of("143022_0000000042_0a1b2c_be_2.jpg", t, sizeof(t));
    CHECK(strcmp(t, "be_2") == 0);
    sd_layout_trigger_of("143022_0000000042_0a1b2c_abcdef.jpg", t, sizeof(t));
    CHECK(strcmp(t, "abcdef") == 0);
    /* MAC read failed at capture */
    sd_layout_trigger_of("143022_0000000042_unknown_pir_2.jpg", t, sizeof(t));
    CHECK(strcmp(t, "pir_2") == 0);
    return 0;
}

static int test_mac_tag(void) {
    char m[12];
    sd_layout_mac_tag("00:00:5e:00:53:18", m, sizeof(m));
    CHECK(strcmp(m, "005318") == 0);
    sd_layout_mac_tag("00:00:5E:00:53:2A", m, sizeof(m));
    CHECK(strcmp(m, "00532a") == 0);
    sd_layout_mac_tag("", m, sizeof(m));
    CHECK(strcmp(m, "unknown") == 0);
    sd_layout_mac_tag(NULL, m, sizeof(m));
    CHECK(strcmp(m, "unknown") == 0);
    sd_layout_mac_tag("00:00:5e:00:53:1", m, sizeof(m));
    CHECK(strcmp(m, "unknown") == 0);
    sd_layout_mac_tag("00:00:5e:00:53:zz", m, sizeof(m));
    CHECK(strcmp(m, "unknown") == 0);
    /* round trip: what camera.c writes, /photos reads back */
    struct tm tm = {.tm_year = 126, .tm_mon = 10, .tm_mday = 4, .tm_hour = 14, .tm_min = 30, .tm_sec = 22};
    char leaf[96], t[16];
    sd_layout_mac_tag("00:00:5e:00:53:18", m, sizeof(m));
    sd_layout_leaf_name(&tm, m, "pir_2", 42, leaf, sizeof(leaf));
    CHECK(strcmp(leaf, "143022_0000000042_005318_pir_2.jpg") == 0);
    sd_layout_trigger_of(leaf, t, sizeof(t));
    CHECK(strcmp(t, "pir_2") == 0);
    return 0;
}

static int test_legacy_target(void) {
    char d[SD_LAYOUT_DAY_LEN];
    /* Dated legacy → YYYY-MM-DD */
    CHECK(sd_layout_legacy_target("20240615-143022_aa_bb_pir.jpg", d, sizeof(d)) == true);
    CHECK(strcmp(d, "2024-06-15") == 0);
    CHECK(sd_layout_legacy_target("20261231-000000_x_reed.jpg", d, sizeof(d)) == true);
    CHECK(strcmp(d, "2026-12-31") == 0);
    /* Pre-sync legacy → boot */
    CHECK(sd_layout_legacy_target("boot-0000000007_aa_mqtt.jpg", d, sizeof(d)) == true);
    CHECK(strcmp(d, "boot") == 0);
    /* New date-tree leaf (would never be in root) — NOT a legacy flat name. */
    CHECK(sd_layout_legacy_target("143022_0000000042_aa_pir.jpg", d, sizeof(d)) == false);
    /* Junk / non-migratable */
    CHECK(sd_layout_legacy_target("notes.txt", d, sizeof(d)) == false);
    CHECK(sd_layout_legacy_target("2024-06-15_bad.jpg", d, sizeof(d)) == false);
    CHECK(sd_layout_legacy_target("", d, sizeof(d)) == false);
    return 0;
}

/* ── #184: migration against an emulated full FAT root ──────────────────────
 * The root is a FAT directory capped at 65 536 32-byte entries (FatFs MAX_DIR
 * = 2 MB). A name that isn't 8.3 costs ceil(len/13) LFN entries + 1 SFN. Day
 * folders live in the root too. Files inside day folders aren't modelled
 * (a day folder has its own 65 536 entries). */
#define EMU_CAP     65536
#define EMU_MAXF    20000
#define EMU_MAXD    64

typedef struct {
    char files[EMU_MAXF][40];
    bool live[EMU_MAXF];
    int nfiles;               /* slots used (live or deleted) */
    char days[EMU_MAXD][SD_LAYOUT_DAY_LEN];
    int ndays;
    int used;                 /* root entries in use */
    int moved_into[EMU_MAXD]; /* files per day folder */
    bool read_only;
} emu_fs_t;

static int emu_cost(const char *name) { return (int)(strlen(name) + 12) / 13 + 1; }

static int emu_day(emu_fs_t *fs, const char *day) {
    for (int i = 0; i < fs->ndays; i++)
        if (strcmp(fs->days[i], day) == 0) return i;
    return -1;
}

static int emu_find(emu_fs_t *fs, const char *name) {
    for (int i = 0; i < fs->nfiles; i++)
        if (fs->live[i] && strcmp(fs->files[i], name) == 0) return i;
    return -1;
}

static int emu_mkdir(void *ctx, const char *day) {
    emu_fs_t *fs = ctx;
    if (emu_day(fs, day) >= 0) return EEXIST;
    if (fs->read_only) return EACCES;
    if (fs->used + emu_cost(day) > EMU_CAP) return EACCES;  /* FR_DENIED */
    snprintf(fs->days[fs->ndays], SD_LAYOUT_DAY_LEN, "%s", day);
    fs->moved_into[fs->ndays++] = 0;
    fs->used += emu_cost(day);
    return 0;
}

static int emu_move(void *ctx, const char *name, const char *day) {
    emu_fs_t *fs = ctx;
    int d = emu_day(fs, day), f = emu_find(fs, name);
    if (d < 0 || f < 0) return ENOENT;
    if (fs->read_only) return EACCES;
    fs->live[f] = false;
    fs->used -= emu_cost(name);
    fs->moved_into[d]++;
    return 0;
}

static int emu_drop(void *ctx, const char *name) {
    emu_fs_t *fs = ctx;
    int f = emu_find(fs, name);
    if (f < 0) return ENOENT;
    if (fs->read_only) return EACCES;
    fs->live[f] = false;
    fs->used -= emu_cost(name);
    return 0;
}

/* The next `max` live root names in directory order, like the readdir batch. */
static int emu_batch(emu_fs_t *fs, const char **out, int max) {
    int n = 0;
    for (int i = 0; i < fs->nfiles && n < max; i++)
        if (fs->live[i]) out[n++] = fs->files[i];
    return n;
}

/* Fill the root the way the pre-tree firmware did: one flat file per capture
 * (May 22–27, two captures a minute) until the next one doesn't fit. */
static void emu_fill(emu_fs_t *fs) {
    memset(fs, 0, sizeof(*fs));
    for (int i = 0;; i++) {
        char nm[40];
        int day = 22 + i / 2880, mi = (i % 2880) / 2;  /* 2 a minute */
        snprintf(nm, sizeof(nm), "202605%02d-%02d%02d%02d_00_53_18_http.jpg",
                 day, mi / 60, mi % 60, (i % 2) * 30);
        if (fs->used + emu_cost(nm) > EMU_CAP) break;
        snprintf(fs->files[fs->nfiles], sizeof(fs->files[0]), "%s", nm);
        fs->live[fs->nfiles++] = true;
        fs->used += emu_cost(nm);
    }
}

static emu_fs_t g_emu;

static int test_migrate_full_root(void) {
    emu_fs_t *fs = &g_emu;
    sd_migrate_ops_t ops = {emu_mkdir, emu_move, emu_drop, fs};

    emu_fill(fs);
    /* The field state: a 32-char legacy name = 4 entries → 16 384 files fill
     * it exactly, and no day folder can be created (the deadlock). */
    CHECK(fs->nfiles == 16384);
    CHECK(fs->used == EMU_CAP);
    CHECK(emu_mkdir(fs, "2026-11-08") == EACCES);

    /* Drain it the way sd_maint does: 32 names per 30 s pass. */
    const char *b[32];
    int n, passes = 0, moved = 0, dropped = 0;
    int budget = 1;                        /* sd_storage: one per mount */
    while ((n = emu_batch(fs, b, 32)) > 0) {
        sd_migrate_result_t r = sd_layout_migrate_batch(b, n, &ops, budget);
        budget -= r.dropped;
        CHECK(r.failed == 0 && r.skipped == 0);
        CHECK(r.moved + r.dropped == n);   /* every pass makes progress */
        if (passes == 0) {
            CHECK(r.dropped == 1);         /* one file buys the first mkdir */
            CHECK(r.moved == 31);
            /* …and today's capture folder fits right after the first pass. */
            CHECK(emu_mkdir(fs, "2026-11-08") == 0);
        }
        moved += r.moved;
        dropped += r.dropped;
        CHECK(++passes < 1000);
    }
    CHECK(dropped == 1);                   /* only one photo lost, ever */
    CHECK(moved == 16383);
    CHECK(emu_day(fs, "2026-05-22") >= 0 && emu_day(fs, "2026-05-27") >= 0 &&
          emu_day(fs, "2026-05-28") < 0);

    /* A root with room never drops anything. */
    memset(fs, 0, sizeof(*fs));
    snprintf(fs->files[0], sizeof(fs->files[0]), "20260522-151218_00_53_18_http.jpg");
    snprintf(fs->files[1], sizeof(fs->files[1]), "boot-7_00_53_18_mqtt.jpg");
    snprintf(fs->files[2], sizeof(fs->files[2]), "notes.jpg");
    fs->live[0] = fs->live[1] = fs->live[2] = true;
    fs->nfiles = 3;
    fs->used = 4 + 3 + 2;
    n = emu_batch(fs, b, 32);
    sd_migrate_result_t r = sd_layout_migrate_batch(b, n, &ops, 1);
    CHECK(r.moved == 2 && r.dropped == 0 && r.skipped == 1 && r.failed == 0);
    CHECK(emu_day(fs, "boot") >= 0);

    /* Read-only card: EACCES everywhere, the drop fails too → nothing lost. */
    emu_fill(fs);
    fs->read_only = true;
    n = emu_batch(fs, b, 32);
    r = sd_layout_migrate_batch(b, n, &ops, 1);
    CHECK(r.dropped == 0 && r.moved == 0 && r.failed == 32 && r.last_errno == EACCES);
    CHECK(emu_batch(fs, b, 32) == 32);

    /* mkdir that keeps failing with EACCES although unlink works (not a full
     * root — say, a corrupt FAT): 100 passes lose at most the one budgeted
     * file, never one per pass. */
    emu_fill(fs);
    fs->used = EMU_CAP + 1000;  /* frees never make room */
    budget = 1;
    dropped = 0;
    for (int pass = 0; pass < 100; pass++) {
        n = emu_batch(fs, b, 32);
        r = sd_layout_migrate_batch(b, n, &ops, budget);
        budget -= r.dropped;
        dropped += r.dropped;
        CHECK(r.moved == 0);
    }
    CHECK(dropped == 1);
    /* No budget (already spent this mount) → never deletes. */
    r = sd_layout_migrate_batch(b, n, &ops, 0);
    CHECK(r.dropped == 0 && r.failed == 32);

    /* Bad args don't crash. */
    r = sd_layout_migrate_batch(NULL, 3, &ops, 1);
    CHECK(r.moved == 0 && r.failed == 0);
    return 0;
}

int main(void) {
    printf("test_sd_layout:\n");
    if (test_paths()) return 1;
    if (test_classify()) return 1;
    if (test_legacy_target()) return 1;
    if (test_ordering()) return 1;
    if (test_age()) return 1;
    if (test_validation()) return 1;
    if (test_pagination()) return 1;
    if (test_trigger()) return 1;
    if (test_mac_tag()) return 1;
    if (test_migrate_full_root()) return 1;
    printf("  ok: %d checks\n", g_checks);
    printf("test_sd_layout: PASS\n");
    return 0;
}

# Changelog

All notable changes to this project are documented here. Format loosely follows
[Keep a Changelog](https://keepachangelog.com/). Releases are
[SemVer](https://semver.org/) git tags (`vMAJOR.MINOR.PATCH`); pre-1.0, so the
`0.x` line still evolves. The firmware version (`state/fw_version`, OTA
`version.json`) comes from `git describe`, so a tagged build reports e.g.
`v0.1.0` and an untagged commit after it reports `v0.1.0-3-gSHA`.

## [Unreleased]

## [0.19.21] — 2026-12-07

rev4 charger ADC and rev4.4 charger gate, INA226 fast capture for power measurements, and a FW-ID line on UART0 for the XIAO Debug Mate.

### Added
- FW-ID: at boot the firmware prints one line on UART0 TX (D6/GPIO43, 115200 8N1),
  `FW-ID: chytra-budka <version> <board>`, before the pin layer takes D6/D7. The
  XIAO Debug Mate reads it to identify the board. Printed once, nothing is read,
  the console stays on USB-Serial-JTAG (#238).
- INA226 fast capture: a continuous-integration mode (`<s>,<win>,int`) that reads
  one averaged result per conversion-ready flag, integrating ~98 % of the time
  instead of ~11 %. Every window carries `mode`, `dt_ms` and `left_s`; the task
  restores its own INA226 config if a re-probe overwrote it (#237).

### Changed
- INA226 fast capture: a start while a capture runs replaces it (new length and
  window), `0` or `stop` ends it. A second start used to be dropped, so a client
  logging past 3600 s lost data (#236). `diag/ina_fast` reports `iavg_ma` to 1 µA
  plus the raw sums and `shunt_mohm` (#235).
- Expanders: TCA9534 pins with nothing mapped on them are now driven LOW as
  outputs instead of floating (the chip has no pull-ups). On rev4 that is the
  EXT header's unused GP pins: less leakage, and no ~INT chatter with JP4
  bridged. Mapping a function on a pin releases it, and PCF8574s are unchanged.
  `state/pins` shows the parked pins per expander (`park`) (#226).
- rev4 charger ADC: the TS channel is off (REG2F TS_ADC_DIS). Firmware never
  read it, and with it on the ADC worked on battery only above 3.2 V and kept
  REGN up; now it reads down to 2.9 V. EN_IBAT is on (REG14), so `ibat_ma`
  shows the real discharge current on battery instead of 0. The driver owns
  both bits and restores them after a reset (#224).
- rev4: the charge current is capped at 1200 mA (was 1500) whatever
  `bq_ichg_ma` says. rev4.4's F1 fuse won't trip on a shorted boost, so hw asks
  for ≤ 1.2 A. The default (1000 mA) is unchanged (#182).
- rev4.4 charger gate: a new pin function `chg_ce` (map it with
  `pin_x16 = chg_ce` on a rev4.4). P6 drives an inverter, so P6 HIGH = charging
  on. The charger driver switches it together with EN_CHG: off clears EN_CHG
  first, on raises P6 first, and an OVP drops both at once. It starts LOW at every
  boot, and the pin layer writes OUTPUT before CONFIG, so the TCA's power-on 0xFF
  can't switch charging on (#182).
- New board type `rev4.4`. Auto-detect recognises it by its TCA9534 at 0x21
  (A0 strapped high; rev4.3 and garden keep 0x20). Its preset is `rev4` plus
  x16 = `chg_ce` and `xp1_addr` 0x21. The `board` knob still overrides
  detection. rev4.3 is unchanged (#182).

### Fixed
- rev4 charger ADC: a good reading now expires 35 s after it was taken (three
  polls plus 5 s). A conversion that never finished, or a failed ADC_CTRL read,
  used to keep an old bank "valid" for the charge policy, telemetry and the
  OLED indefinitely. A one-shot conversion that is still running is no longer
  re-armed every poll. One still unfinished after three polls is stuck: it is
  restarted the same way a stalled continuous ADC is (#225).
- Hibernate: `state/ds` `reason` names the pin that woke the board — `pir`,
  `button`, `reed`, or `pin` when none of the armed pins explains it. It used
  to say `pir` for every pin wake, so a bad button wire on the bench looked
  like a PIR wake with the PIR off. The HIL timer-wake test now runs with the
  PIR off (#220).

## [0.19.20] — 2026-11-12

Charger ADC work for rev4.3 (#211) and its investigation tools. The rev4.3 ADC
failure itself is a board-layout fault (pin-27 GND), fixed in rev4.4 (#217).

### Changed
- BQ25798 ADC: no one-shot fallback any more. A stalled continuous
  conversion is restarted with no cap, and `diag/charger` reports
  `last_good_s` (#211).
- BQ25798 ADC: a bank where only some channels were converted keeps those
  channels and drops only the unwritten ones, instead of throwing the whole
  bank away (#211).

### Added
- #211 investigation tools for the rev4.3 charger ADC, all RAM-only and off
  by default: `cmd/bq_debug` (no_writes, poll_ms, read_single, restart_mode,
  i2c_khz capped at 400, raw ctl, a bounded LED load through the charger
  with `led`/`led_ms`, `clear`), the `diag/bq_trace` ring, the fast sampler
  `cmd/bq_sample` → `diag/bq_sample`, and the D5 edge counter. `clear` puts
  everything back to the shipped behaviour, trace included.
- `ota_upload.sh --only A,B`: deploy to a subset of boards in canary order;
  refused while any other board would self-pull the manifest.

## [0.19.19] — 2026-11-11

### Fixed
- `cmd/power` cycle ends in the state the rail had **before** the cycle (an
  `on` override comes back on), not in "no override", and the end shows on
  `state/power` at once instead of on the 10 s tick (#209).
- BQ25798 ADC: a stalled continuous conversion is restarted after 3 bad
  banks, and after 3 restarts per boot the driver falls back to one-shot
  sampling. `diag/charger` counts `restarts` (#211).
- Pin-map guard: a config/factory reset also forgets the rejected
  candidate's "tried" hash, so a reset board rejects a bad map again (#210).
- TCA9534 expander init writes the output register before switching pins to
  outputs — no HIGH glitch on the rails at boot (#213).

### Added
- `cmd/power` cycle takes `off_s` (2–30 s, clamped and logged; default 2 s),
  for relay-switched supplies on expander rails (#213, #180).
- `cmd/coredump {"send":true}`: the board pushes its stored core dump to the
  manager's collector over the device-cert HTTPS (one attempt, 60 s cap,
  never erases); `diag/boot` reports `coredump_crc` (#214).
- `buzzer_vol` knob: buzzer loudness 0–100 % (default 100 = as before),
  applied to every buzzer sound (#216).
- Releases ship their debug ELF to the manager with the image, so the
  collector can decode a dump of any build (#214).

### Changed
- A second `cmd/power` cycle during a running one is refused instead of
  restarting the timer (#213).

## [0.19.18] — 2026-11-11

Replaces v0.19.17, which was never deployed. Its OTA HIL gate found a bug in
the #203 fix. Everything listed under 0.19.17 below ships with this release.

### Fixed
- Pin-map guard: a map that couldn't be stored in NVS (no room for the
  ~2 KB string) was silently skipped. The old "previous" map then stayed in
  NVS, so a fallback could restore an older config than intended. Maps are now
  stored compactly, a few hundred bytes, holding only the keys that differ
  from fixed references. Maps stored by v0.19.16 still read back unchanged.
  When a store fails, the stale key is erased and the failure is reported in
  `diag/pinmap` (`nvs_err`) (#203).

### Added
- `diag/selftest` reports NVS usage (`nvs_used`, `nvs_free`).

## [0.19.17] — 2026-11-11

A fixed pin-map fallback, more internal RAM for BLE, and the rev4 work that has
been HIL-tested on both rev4 boards.

### Fixed
- Pin-map guard: when it rejects a new pin map, it now goes back to the
  previous boot's map. Before, it went back to an old "last good" snapshot and
  silently undid other settings saved in the same edit (SD, OLED power,
  wiring). The fallback report is no longer lost when the restored boot
  reboots again before MQTT is up (#203).
- `state/profile` is published again on every MQTT connect. After a
  hibernate wake it kept showing `hibernate` (#202).

### Changed
- BLE: the controller is sized for two meters without SMP and is claimed
  before WiFi. A BLE start that crashes skips BLE on the next boot instead of
  looping. GlitchTip's queue and task stack moved to PSRAM, which frees
  ~22.5 KB of internal RAM (#200).
- rev4 low-battery cut-off: it now holds across hibernate, releases at
  3.8 V (`bat_wake_mv`) and works with a dead ADC. A cut-off wake goes back
  to sleep before the camera and WiFi start, but only when a fresh reading
  is still low (#183).

### Added
- Retained `meta/pins`: the pin-map rules, generated from the firmware's own
  validator. The manager's pin editor uses them, and boards without them fall
  back to the manager's built-in table (#127).
- mDNS: a board answers as `cb-<id>.local` when `mdns_enabled` is on. It is
  off by default (#152).
- `/debug/pins` (debug builds) reads expander pins back from the chip.
  `/debug/audio` (debug builds) counts mic DMA overflows (#196).

## [0.19.16] — 2026-11-10

Photos publish again while someone watches Live.

### Fixed
- Photos (Take photo, PIR, timelapse) stayed in the publish queue for as long
  as a live stream or a manager push ran — on v0.19.15 a Live view left open
  held them for a whole evening. A stream now holds a queued photo for 10 s at
  most, then it publishes alongside the stream (#201). Manager side (already
  deployed): a forgotten Live tab no longer keeps the board pushing.
- `diag/selftest`: the classic SHT41 is optional, so the garage camera stops
  reading "degraded" (#192).

## [0.19.15] — 2026-11-09

The mic stops losing audio, rev4 boards stop reporting "degraded" for parts
they don't have, and a board whose RAM got too fragmented for an update
reboots itself once instead of missing every release.

### Fixed
- Mic: the I²S read timeout was passed as ticks where IDF 6 wants
  milliseconds (20 ms against a 16 ms frame), so ~4 % of the audio was lost
  as empty reads; the PCM tail write had the same bug (#195).
- Mic on BLE-on boards: the I²S DMA buffer is now claimed before BLE starts,
  kept across the daily audio window, and a failed allocation is retried
  every 30 s — before, a mic that lost the race to BLE stayed dead until a
  reboot (#193). Costs ~8 KB of internal RAM on BLE-on boards; no fielded
  board runs BLE on.
- `diag/selftest` counts only the parts this board is supposed to have; a
  part that is absent by design reads `null`, not `false`, so rev4 boards no
  longer report "degraded" for the rev3 sensors (#192).

### Added
- OTA self-repair: when the update's TLS handshake fails and the largest
  free internal block is under ~8 KB, the board reboots once and the
  post-boot check does the update. At most once per 6 h of uptime, never for
  DNS or connect errors (#185).
- Board `/config`: an **only changed** filter (`?changed=1`), the reset is an
  icon (↺) like the manager's, a readable layout on a phone; the filter
  survives save/reset and says when nothing differs (#187).

## [0.19.14] — 2026-11-09

Everything in 0.19.13 (which was tagged but never shipped to the fleet),
plus a failed OTA now says why.

### Added
- Retained `diag/ota` next to `state/ota`: the step that failed
  (`begin`/`download`/`timeout`/`finish`), `esp_err`, the TLS error code, the
  HTTP status, the version offered, the URL checked, `int_free` /
  `int_largest` and uptime. A good outcome clears the step. Found while
  chasing a board that missed every OTA for a day with only
  `state/ota=error` to go on: after many hours with BLE on, internal RAM was
  too fragmented for the update's TLS handshake (`-0x6E00`); a reboot fixed
  it (#185).

## [0.19.13] — 2026-11-09

Photos reach the SD card again on the field unit, and every setting now
explains itself and can go back to its default.

### Fixed
- A root directory full of legacy flat photo files (FatFs caps a directory at
  65 536 entries) made every new day folder fail with EACCES, and the
  migration out of the root stalled for good: photos still went out over
  MQTT, but the SD copy was lost. When mkdir hits EACCES the store now
  deletes the one legacy root file it can't place (**at most one per mount**,
  legacy `YYYYMMDD-HHMMSS_*.jpg` / `boot-*.jpg` in the root only, never a
  day folder), which makes room, and the migration carries on from there.
  `diag/selftest` gains `sd_root_files` and `sd_mkdir_errno`; the camera logs
  the real errno instead of "card full?" (#184).
- HTTP `/selftest` returned truncated JSON on rev4 boards (704 B buffer for a
  ~715 B payload) (#184).

### Added
- `meta/cfg/<key>` carries the knob's default (`def`) and a short cs/en
  description (`dcs`/`den`); wiring knobs get no `def` (their default comes
  from the board preset). The board's `/config` page shows the description
  and a per-row **Default** button; Enter in a field still saves (#187).
- `ir_level` knob: IR fill intensity in %, default 100 = the previous full
  power, so nothing changes on upgrade; EXIF records `ir_pct` when IR fires
  (#186).

Manager (live already, no OTA needed): per-knob description + reset to
default (#187), device card with a big photo and live view in its place
(#188), the board log pane can be hidden again (#189).

## [0.19.12] — 2026-11-08

Charging safety before the first real cell on rev4, plus three diagnostics
from the gap audit.

### Changed — read before plugging a cell in
- **`bq_chg_allow` (new knob) defaults to OFF on rev4 boards: they do not
  charge until `cmd/cfg/bq_chg_allow ON`**, and again after any factory
  reset. OFF clears EN_CHG at once and holds it on every poll and after a
  REG_RST. The firmware can only enforce it once the BQ is configured (it
  charges at its 1 A power-on default until then), so plug a cell in only
  with the input already on and OFF confirmed (#57 plan) (#171).
- Charge current capped at 1500 mA whatever `bq_ichg_ma` says (J2 JST-PH is
  rated 2 A, no cell current limit on rev4.3); the default stays 1000 mA (#171).

### Added
- `diag/boots` marks the boot that ran a factory reset with its source
  (`"wiped":"key"|"boot"|"cmd"|"web"`) (#178).
- `diag/selftest` re-runs every 60 s and is re-published on change (at least
  every 5 min); `cmd/selftest` (#179).
- Power-on reset loop (4 short power-on boots that never reached UP) starts
  in the low-power safe profile, flags `diag/boot "power_loop":true`, and
  reboots back to full function after 15 min of stable uptime (#180).

## [0.19.11] — 2026-11-08

See what a board is doing without a USB cable: a remote log, the I²C chips
on each bus, and the charger's bus errors.

### Added
- Remote log ring (#177): warn+ lines kept in an 8 KB PSRAM ring;
  `cmd/log_dump` → `diag/log`. The previous boot's last ~1 KB survives a
  crash in RTC memory and is published once as retained `diag/log_prev`
  (only after panic / watchdog / soft reset, prefixed `reset=… boot=…`).
  `log_ring_level` knob; on production builds info level also needs
  `cmd/log "*=info"`.
- Retained `diag/i2c` (#176): per bus, the pins, the acking addresses and
  each known chip with ok/absent. `cmd/i2c_rescan`. Shown in the manager
  with the board log and the previous boot's end.
- `diag/charger` bus diagnostics for bad ADC cycles: failed ops (op+reg=err)
  and writes since the last good cycle (#168).

### Changed
- Absent I²C slots are re-probed every 10 s only for 2 min after boot,
  rescan or a cfg change, then every 5 min (was every 10 s forever) (#176).

### Fixed
- The rev4 D6/D7 identity probe (0.19.10) now runs only when neither pad has
  a function. It no longer pulses the buzzer and capture LED on classic boards
  ("line stuck LOW" on every bench boot).

### Notes
- The first boot after this OTA re-initialises the pin-expander cache and the
  hibernate counters once (RTC_NOINIT addresses shifted). Harmless.

## [0.19.10] — 2026-11-07

A field board can no longer crash-loop on a bad I²C bus. A classic-configured
XIAO on a rev4 carrier switches over by itself. Tests now cover today's fixes.

### Fixed
- I²C: no ISR panic after a failed bus0 read. IDF v6.1's i2c_master left
  `contains_read` set after a NACK'd or timed-out read, so the next
  transaction's ISR wrote through a stale pointer (StoreProhibited). The field
  unit crash-looped 3500+ times on a rev4 carrier because of it. The stale
  state is cleared after every bus0 transaction and counted on `/i2c`; the bus
  is reset only on a real timeout. Builds refuse anything but IDF 6.1.0 until
  the workaround is re-checked (#174).
- `/sensors` no longer sends stack bytes after its text when the rev4 sensor
  list outgrows the buffer (#173).
- HIL: `board_wired` reads the wiring reboot's own `state/pins`, not the
  broker's stale retained copy (#172).

### Changed
- Board auto-detect also reads chip identities on D6/D7 (bit-bang, reads only,
  pins released afterwards) before settling on classic, so a classic map on a
  rev4/garden carrier switches to the right preset (#174).
- Crash-loop safe mode also skips the gauge, I²C sensors and OLED, so the
  board reaches WiFi and stays OTA-recoverable (#174).
- `diag/charger` keeps the raw block of the last good ADC cycle (`raw_good`);
  `cmd/charger_adc {"vindpm_mv":…}` for the VINDPM A/B test (until reboot),
  flags OR'ed between dumps and an INT count (#168).

### Tests
- A test for each of today's fixes (CLAUDE.md rule): `/sensors` append,
  EXIF UserComment, button arming, pin-map guard, `charger_adc` parsing, boot
  journal epoch, the HIL `wire_board` race, `test_i2c_isr.py` (asserts the
  stale-state counter), `test_safe_mode.py` (manual).

## [0.19.9] — 2026-11-07

rev4 cells can charge even with a dead charger ADC, the charger can be
debugged remotely, and a key held at power-up no longer wipes the board.

### Added
- `cmd/charger_regs` → `diag/charger_regs`: a BQ25798 REG00..48 dump.
  `cmd/charger_adc` (`dis0` / `sample` / `reset` / `clear`, until reboot)
  bisects the ADC remotely. It only touches REG2F, ADC_SAMPLE and REG_RST;
  after a reset EN_CHG goes off first and the driver's settings are
  re-applied under the same lock (#168).
- `diag/inputs` shows each native input's IO config (ie/oe/pull/IO-MUX/
  matrix signal), so a dead button can be diagnosed without a reboot (#170).

### Changed
- rev4 cell detection uses the BQ25798's VBAT_PRESENT status (3 polls) when
  the ADC has no valid reading. Any VBAT/VSYS over-voltage, with or without a
  cell, holds detection off for 10 min, and charging is switched off at once
  from the IRQ path. Cells below 3.0 V get the BQ's own precharge (#168).
- `/sensors` says "no data" instead of "ABSENT" when a chip answers without a
  valid reading (#168).

### Fixed
- A key (BOOT or the mapped button) already held at power-up no longer counts
  towards the 10 s factory reset; each key arms only after 0.5 s released.
  The bench wiped itself three times on 2026-11-07 this way.
- EXIF UserComment JSON can no longer overrun its buffer and stay unclosed.

## [0.19.8] — 2026-11-07

rev4 charger readings: the BQ25798 ADC actually converts, and a new
`diag/charger` shows what the charger sees.

### Added
- Retained `diag/charger` on every telemetry tick: input source, power-good,
  charge state, cell present, faults, `vbus_mv`/`ibus_ma`/`vsys_mv`/
  `vbat_mv`/`ibat_ma`/`tdie_c`, `adc_ok`, plus the raw ADC control
  registers, the raw result block and good/bad/wait counters (#168).
- Manager: charger power view for rev4 boards from `diag/charger`; `--` for
  missing values or `adc_ok:false` (#168, deployed).

### Fixed
- BQ25798 ADC never produced a conversion on rev4.3 (all V/I read 0, TDIE
  garbage): it now runs continuous while an input is present and one-shot
  on battery only. Impossible cycles (power-good with VSYS/VBUS < 2.5 V, TDIE
  out of range) are dropped, so the OLED, `/sensors` and MQTT show `--`
  instead of a fake 0. Cell detection reads VBAT from this ADC, so a cell
  could not have been detected (and charged) before this fix (#168).

## [0.19.7] — 2026-11-07

rev4.3 bring-up fixes: the BQ25798 charger no longer charges without a cell
(board #2 on J1 sang and dropped out), a boot journal, safer pin-map changes,
and an OLED that can be turned upside down.

### Added
- `diag/boots`: the last 16 boots in NVS, with reset reason, stages reached
  (wifi/ip/mqtt/ap/up), uptime and wall clock, published retained with every
  `diag/boot`. Uptime is exact across soft resets and a lower bound across
  power loss; the wall clock is stamped only after this boot's SNTP sync (#165).
- `oled_rot` knob (0 / 180°), applied live (#166).
- `cmd/inputs` → `diag/inputs` (live input levels), `cmd/log "<tag>=<level>"`
  (raise a module's log level until reboot), button press logs name the key
  (#163).
- `state/cfg_err`: a refused `cmd/cfg` is echoed with its reason (#164).
- Debug builds: `cmd/ina_fast` for fast INA226 capture on the bench (#57).

### Changed
- BQ25798 (rev4): charges only with a cell present (EN_CHG=0 without one, so
  no SYS triangle on J1), MPPT only with a cell, VINDPM 3.9 V on a 5 V input,
  explicit IINDPM, VBUS_STAT logged. The SOC ladder doesn't step down while
  the charger has a good input (#57). Takes effect only with `board=rev4`.
- A changed pin map is a candidate: if bus0 is lost after the change, the
  board falls back to the last good map (#164).
- A changed `board` knob reboots by itself 10 s after the last cfg change
  (#163).
- OLED status bar shows the real power source (gauge %, `J1`, cell voltage)
  and `--` when unknown, instead of always "USB" (#167).
- SD photo filenames carry the 6-hex mactail; `/photos` reads both forms;
  Gallery in the board's top menu (#144, #140).
- Dropped the unused `espressif/mdns` component.

### Fixed
- TCA9534 identified by its POLARITY register, not by a NACK (xp1 type
  mismatch on rev4) (#57).
- No stale part byte in the BQ25798 not-found log (#163).
- Board web: one 1 KB header buffer instead of a second array on the 8 KB
  :80 stack; debug builds report the portal task's stack headroom (#140).

### Tooling
- Bench lock announced as retained `cb-<id>/state/lock` with a 5-min
  heartbeat (#164).

## [0.19.6] — 2026-11-04

Numbered PIR/reed names in Home Assistant, stale sensor entities cleared
reliably, and a faster `/photos` page on the board.

### Changed
- With two or more PIRs or reeds mapped, every instance is numbered in HA
  ("Motion 1", "Motion 2", "Door / Lid 1" …); object ids and unique_ids are
  unchanged, so history survives. The HA strategy falls back to the `_1`
  tail (#139). Matches the manager's numbering (cf7c10e, deployed).
- Board `/photos`: rows go out in 1 KB chunks from a PSRAM page buffer
  instead of one TLS record per row; the Back link is gone (#140).

### Fixed
- Stale `pir.N` discovery/state is cleared at boot even when no PIR is
  confidently present (no PIR mapped, or lines held HIGH at boot) (#139).

### Tooling
- `ota_upload.sh --from-ci` compares the CI image with the tag, not with
  HEAD's describe, so it no longer refuses once main has moved on (#137).
- `tests/hil/run.sh --flash` erase-flashes this tree's build and runs HIL
  under one bench-lock hold (#142); the PIR reality check watches
  `/debug/pir` (#131).

## [0.19.5] — 2026-11-04

Pin map on the board's own web page, developer tools as forms, wiring keys
read-only in Home Assistant, multi-PIR/reed by channel, and coredump
retrieval without USB.

### Added
- Board web: read-only `/pins` page (slots, expanders, warnings, link to the
  manager's Pins tab); the home page links to it (#125).
- Board web: developer tools are forms with inline results; destructive ones
  (hang, SD format, WiFi disconnect) need a two-step in-page confirm (#126).
- `meta/cfg/<key>` carries each knob's schema (`t`, min/max/step, options,
  pattern, `w`); the manager builds its config list from it (#134).
- `/debug/pir` lists every channel, says whether a sensor is present, and
  takes `?inject=<ch>` for HIL (#130, #131).
- Coredumps: `diag/boot` names the build that wrote the stored dump,
  `cmd/coredump {"erase":true}`, `GET /coredump` (web login required) (#124).

### Changed
- Wiring keys (pin/expander/rail/board, = the manager's `DANGER_CFG_RE`) are
  read-only diagnostic sensors in HA; the old editable entities are cleared.
  Writes go through `cmd/cfg` as before (#134). Needs manager ≥ 672c302
  (deployed).
- PIR and reed topics, HA entities and photo triggers follow the channel:
  `pir.1`/`reed.1` keep the unsuffixed names, `pir.N` gets `_N` (#130).
- Hibernate wakes on every `reed.N`, not just the first (#130).
- A fresh or factory-reset board skips the v1 → v2 pin-map migration and
  takes the v2 defaults; the bench defaults d2 to `pir.2` (#129).
- Buzzer held off when board auto-detect is a partial match (rev4 bring-up
  safety, #57).

### Fixed
- `coredump_sha` is 9 hex characters (#124).

## [0.19.4] — 2026-11-03

The live mic recovers by itself, works with BLE on, and the OTA canary
always sees the running version.

### Changed
- **Live mic player on the board page** (#119): recovers by itself after a
  network drop, a busy mic or a phone screen off/on (retry with backoff
  0.5–8 s, a silent stream is dropped after 8 s), and stops as soon as you
  leave the page, so the next page loads at once.
- **`/mic.wav` streams on its own task with BLE on too** (#120), which reverts
  the v0.19.3 workaround. A stream that can't send for 5 s ends.
- **OTA refuses an older image** (#122) unless `cmd/ota
  {"allow_downgrade":true}` came in the last 30 min (`ota_rollback.sh`
  sends it). Refusals are published as `downgrade-blocked` /
  `blocked-unknown-version`.

### Fixed
- **BLE on: TLS no longer runs out of internal DMA RAM** on concurrent
  writes (#120). Hardware AES now bounces through one static 1.6 KB buffer
  instead of a heap allocation per TLS record.
- **`state/fw_version` and `diag/boot` are republished on every MQTT
  connect** (#121). A lost first publish no longer leaves an old retained
  version that aborts the OTA canary.

### Tooling and docs
- HIL: pump and supply are off after a reboot or hibernate mid-dose (#88).
- rev4 bring-up: one 16-step order in `firmware/REV4_PORT.md` §8 and
  `firmware/tools/rev4_bringup.sh` readback (#57).

### After the OTA
- Every board reports v0.19.4 on `state/fw_version` without a reboot nudge
  (#121).
- The owner's phone: listen for more than 10 min with a screen off/on and a
  Wi-Fi blip, and no second press (#119).
- Rolling back now needs `ota_rollback.sh` (it sends the opt-in); a plain
  `cmd/ota` toward an older image is refused (#122).

## [0.19.3] — 2026-11-02

Live mic without the lag, soil/level/pump by channel, and a much smaller
MQTT reconnect.

### Changed
- **Live mic on the board page** (#119, #108): starts at once and plays
  ~0.3 s behind (was ~10 s to start and ~1.2 s behind), doesn't stop after a
  minute (10-minute streams with a seamless reconnect), and says so when it
  can't start without a login. While the board's BLE is off, the stream runs
  on its own task and the other pages stay usable.
- **Soil, level and pump by channel number** (#86), with per-channel knobs
  (`soilN_dry`/`_wet`/`_5v`, `pumpN_on`/`_off`). `soil_dry_mv`/`soil_wet_mv`
  migrate once to `soil1_*` and the old keys are removed. The auto-watering
  decision is pure logic with a native test. rev4/garden: the internal bus0
  pull-ups are off (the board has a 4k7 pair).
- **HA discovery and knob metadata go out once per boot** (#116). They're
  resent only when the broker lost them (a retained marker), when HA
  restarts (its birth message) or after an interrupted sync. Per-connect
  state is QoS 0. A reconnect sends ~1.3 KB instead of ~89 KB, which also
  ends the BLE-on reconnect loop on the on-connect burst.

### Fixed
- **Pump state is republished on every MQTT connect**, so a reboot mid-run
  no longer leaves a stale "ON" (#87).

### Added
- Bench HIL for a pump and a demand-mode rail on native pins; pad levels
  read back via `/debug/pins` (bench builds) (#87).

### Known limits
- With BLE on, the board's pages are blocked while someone listens to the
  live mic (the audio itself is complete) (#119, #120).
- The board accepts 4 HTTPS connections; a 5th concurrent one can be
  dropped.

### After the OTA
- #119: Listen live from the owner's phone (latency), a second tab loads
  while listening, reconnect after ~10 min.
- #116: a reconnect logs `sync: broker still holds discovery/meta — not
  resent`; HA keeps every entity after the OTA reboot.
- #113, #117: as in their issues.

## [0.19.2] — 2026-11-02

Fixes the board panic on "Live via manager".

### Fixed
- **"Live via manager" panicked the board** (#117). The stream push task
  (its stack is in PSRAM) read the push URL from NVS; a flash read with the
  cache disabled from a PSRAM stack aborts. The URL is now resolved on the
  MQTT task before the push starts. Latent since 0.18.0; it fired once the
  board had a stored stream endpoint.

### Added
- **Guard:** `nvs_open` called from a task whose stack is in PSRAM aborts
  bench builds with the task's name, and logs it on the others, so the next
  case shows up in HIL instead of the field (#117). An audit of every
  PSRAM-stack task found no other flash access.

### Server (already deployed)
- Manager installs as an app (Android: Chrome → Install app) (#118).
- The device page's 🔊 listen link opens the board's player, not the raw
  WAV stream (#108).

### After the OTA
- #117, field: "Live via manager" streams (`state/stream` pushing, HTTP
  204), no new panic, the GlitchTip "boot after panic" count stays.

## [0.19.1] — 2026-11-02

Power rails and the board-page fixes ship before the rev4 bring-up, so the
bring-up starts from firmware the fleet already runs; BLE-on with soil
enabled no longer starves internal RAM.

### Added
- **Power rails** (#85). A pin slot mapped to `power.N` becomes a switched
  rail. Each rail has a mode (`pwrN_mode`), and `cmd/power` switches it
  (`{"ch":1,"op":"off"}`). `state/power` lists the rails, and consumers
  (radio, OLED, soil and level sensors) take their rail when they need it. A board without
  `power.N` slots (every rev3.2 board) has no rails and nothing changes.
- **Board home page:** the live microphone has its own player: one click to
  listen, a volume slider, and it stops when you leave the page (#108).

### Changed
- **Board home page:** developer endpoints and debug links are folded under
  one "For developers" section (#108).
- **Board BLE page** updates in place every 6 s instead of reloading, so a
  half-typed device name is no longer wiped and the page doesn't jump to the
  top (#107).
- Board pages: the last-photo link has an accessible name, and every page
  string is checked for both Czech and English at build time (#107).

### Fixed
- **BLE on + soil enabled:** the soil poll task's stack moved to PSRAM. HTTPS
  no longer fails with `esp-aes: Failed to allocate memory` (#113).
- **AP boot:** the plain-HTTP server ran out of URI handler slots, so
  `/debug/wifi_softap` wasn't registered (#112).
- `sd_maint` no longer logs a bogus task-watchdog error every 30 s (#112).
- A BLE device name cut in the middle of a UTF-8 character drops the broken
  tail.

### Server (already deployed)
- Manager: power-rails view and its safety gate (#85).
- Broker ACL: boards may read `homeassistant/status`, HA's birth message
  (#116).

### After the OTA
- #85, field: `state/power` = `{"rails":[]}`; `state/pins` unchanged (six
  slots, `pwr:0`, `ok:true`); selftest as before.
- #107, #108: board BLE page and home page as described in the issues.
- #113: post-OTA check in the issue (BLE-on boards only).
- #92: first release shipped with HEAD past the tag, if main moves meanwhile.

## [0.19.0] — 2026-11-01

Pin map v2 (any pin, native or expander, for any function), firmware support
for the rev4 and garden boards ahead of their bring-up, and BLE-on stability:
internal RAM and task stacks sized from measurement.

### Added
- **Pin map v2** (#84). A pin is a slot (`d0`…, or an expander pin) given a
  kind with `pin_<slot> = "kind[.N]"`. Providers: native GPIO, TCA9534,
  PCF8574. Outputs start safe, inputs (reed, PIR, button) read expander
  slots, and `state/pins` publishes the map. A v1 config migrates on the
  first boot and keeps its old keys; the field board's real map is a test
  fixture.
- **rev4 and garden board support** (#57, #77, #88), not yet tested on the
  boards (they arrive with v0.20): BQ25798 charger, SPL07 pressure,
  SC16IS740 UART, TCA9534 expander, garden pumps; `radio_power` and
  `radio_sleep` knobs. The web status shows every soil port, the rev4
  charger and the pumps.
- **Garden pump safety** (#88): pumps off before hibernate and restart, kept
  off until the expander answers; safe-off also cuts the Grove supplies and
  runs before SD/camera init; auto-watering never on ~0 V or an
  uncalibrated port, with hysteresis.

### Changed
- **Board pages meet WCAG AA in the shared look** (#106): readable danger
  text, visible field edges, underlined text links, 44 px touch targets on
  phones, reduced motion respected.
- **Board pages** (#107): BLE tables readable on a phone, the page declares
  its language, fields are labelled, uptime reads "2 h 5 min" as in the
  manager.
- Type-scale and radius tokens shared by both UIs; no visual change (#109).
- Nested key/value tables wrap instead of overlapping; `state/pins` shows
  one row per slot (#103).
- `state/fw_version` is published right after the first MQTT connect, not at
  the first telemetry tick (#96).

### Fixed
- **BLE on: MQTT stable again** (#95). Pin map v2 had taken ~19 KB of
  internal RAM; its tables and the IDF network/BT `.bss` now live in PSRAM.
- **`/debug/sd_remount` returned `ESP_ERR_NO_MEM`** under RAM pressure; the
  mount task's stack is now in PSRAM (#99).
- **Task stacks sized from measurement:** `mqtt_task` 6 → 8 KB (#96), main
  5120 → 6656 B (#101), IPC 1280 → 1792 B (#110).
- **BLE forget drops the link** at once, and a factory reset wipes the BLE
  allowlist (#98).
- **`sd_enabled` OFF** really leaves the card unmounted and D8–D10 free for
  the pin map (#84).
- Local builds reconfigure when `git describe` changes, so they report the
  real version (#102).

### Server / CI (already deployed)
- Manager: `pin_<slot>` text editor (#84); danger gate on the pin map and
  rail knobs (#84, #85); keyboard and screen-reader access (#105); status in
  words, one-row phone header, tabs that fit, in-page confirmations (#108);
  one link pattern (#109).
- Release tooling: `RELEASING.md`, one image path list
  (`firmware/tools/image_paths.txt`), `ota_upload.sh --from-ci` accepts a
  HEAD past the tag when the image paths are unchanged (#92). HIL fails a
  run where every test was skipped (#94).
- Examples and tests use documentation ranges instead of real fleet values.

### After the OTA
- Field: the v1 → v2 pin migration ran (`state/pins` matches the old
  wiring, reed/PIR still trigger).
- #92: this release is the first one shipped with `--from-ci` past the tag.

## [0.18.2] — 2026-10-31

The board and the manager now share one layout and one logo.

### Changed
- **One layout for both web UIs** (#90). Every board page shares one page
  width, header, tables, banners and controls with the manager, all from
  the shared `tokens.css`. The photo, view, WiFi, scan, BLE and OLED-logo
  pages, which built their own head, now use the shared header too.
- **The boot-screen logo** (house, camera, bird) is in the board's header and
  favicon, and it is the same file as in the manager (#90).
- **Settings without a web login** shows a page that explains how to set one
  (in the manager, or in the recovery AP portal), not a bare 404 (#90).
- The **"no login" banner** no longer mentions a `cb/cb` default; that default
  has been gone since 0.16.0 (#90).
- **No "↗ Manager" link in the SoftAP portal.** The board reads the manager
  address once at start (#90, #73).

### Fixed
- **A stale sleeping marker:** the board retracts its retained `state/ds`
  sleeping marker on every MQTT connect, so the manager stops showing an
  awake board as asleep (#90).
- **The firmware version comes from `v*` tags only.** A hardware tag
  (`hw/rev4.3`) had leaked into `git describe`. Local builds then reported
  `hw/rev4.3-…`, which also defeats the encrypted-NVS OTA guard. CI release
  builds were not affected.

### Server / CI (already deployed)
- Manager (#90, #81):
  - one layout;
  - live presence wins over a stale sleep marker;
  - no stale entity values or duplicate rows;
  - config groups come only from the board's metadata;
  - device tabs stay on one row on a phone.
- `tools/css_audit.py` checks that the shared look lives only in
  `tokens.css`. It runs on PRs and on pushes to `main`.

### After the OTA
- #90: board pages show the shared header; `/config` without a login shows
  the explanation; `state/ds` reads `sleeping:false` after a boot.

## [0.18.1] — 2026-10-31

**The release to deploy.** 0.18.0 was tagged before the #64 review finished
and its CI bundle failed (see below); it was never deployed. 0.18.1 contains
everything listed under 0.18.0, plus:

### Fixed
- **Photos taken during a stream** (#64): the SD backlog is read under the FS
  lock (open/read in 4 KB steps, no 32 KB EIO), and the drain sends the oldest
  shot first across the ring and the backlog, so retained `event/photo` ends
  on the newest. A file removed by `/debug/sd_format` meanwhile is dropped,
  not retried forever.
- **`event/photo` url** carries the day bucket (`d=<day>`), so the link opens
  the photo instead of the root bucket (#89).
- **CI firmware bundle:** the build container now gets `tokens.css` (#76
  embeds it from the manager tree); 0.18.0's bundle failed on it.

### After the OTA
- #64, #89: as described in the issues (photos queued during a stream are sent
  afterwards, in order; the event link opens).
- #81: once every board runs 0.18.1, delete the manager's prefix-grouping
  fallback.

## [0.18.0] — 2026-10-31

One web UI: the board and the manager look the same and link to each other.
The manager can show a board's live video over the internet.

### Added
- **"↗ Manager" link** in every board page header, straight to the board's
  page in the manager. The address comes from the enroll URL (#73).
- **`?lang=cs|en`** from the manager's links is remembered in a cookie and
  wins over `ui_lang` in that browser (#73).
- **Shared look:** `/style.css` starts with the manager's `tokens.css`, so
  both UIs use one palette and one header (#76).
- **Knob metadata:** one table on the board defines the group and Czech
  label of every knob. It drives `/config` and the HA names, and is published
  retained as `meta/cfg_groups` and `meta/cfg/<key>` for the manager (#77).
- **Live video over the internet:** `cmd/stream {"on":…,"ttl":…}` makes the
  board push MJPEG to the manager's `/ingest` (CB-Sig over TLS). The push is
  time-limited and the manager renews it while someone watches (#67).

### Changed
- **While an MJPEG stream runs** (local or pushed), photos are kept on the SD
  card and sent over MQTT once the stream ends, and the audio relay pauses
  (#64).
- **On a board without a battery**, `power_profile` auto now always resolves
  to Active, even after a forced tier (#69).
- **GlitchTip:** numbers in a log line no longer split one error into many
  issues; the original line rides along as a `log` tag. `-0x004E` (peer gone
  mid-write) is treated as noise (#60).

### Fixed
- **A large day directory on the SD card** no longer blocks the HTTPS server.
  `/photos.json?day=…` took 40 s for 1 175 files and now takes 1.2 s; sizes
  come from the directory scan, not from `stat()` per file (#63).
- **`/debug/sd_format`** no longer panics when a capture writes during the
  format (#65).
- **The video push** no longer sends `Host: …:443`, which the edge HAProxy
  answered with 403 (#67).

### Server / tools (already deployed or local)
- Manager:
  - sets a random web login on every board that has none (#61);
  - live video page (#67);
  - config groups and labels from the board's metadata (#78);
  - links into the board's own pages (#79);
  - deep links survive the login (#74);
  - shared design tokens (#75).
- Bench lock: HIL, `flash_safe.sh` and the OTA gate take turns on the bench.
- `build.sh` fetches the CA bundle in a fresh worktree.

### After the OTA
- #64: confirm on the field board that photos queued during a stream are
  sent afterwards.
- #81: once every board runs 0.18.0, delete the manager's prefix-grouping
  fallback.

## [0.17.1] — 2026-10-27

### Fixed
- A board with encrypted NVS refuses OTA images older than v0.17.0
  (`state/ota` → `blocked-nvs-encrypted`). Those images read the ciphertext as
  corrupt entries and wipe the whole NVS; cb-ex04 auto-downgraded to v0.16.1
  that way and lost its WiFi and TLS key twice.
- `nvs_boot` logs one line per boot: plaintext or encrypted, entries used/free.

## [0.17.0] — 2026-10-27

NVS can be encrypted per board, without Flash Encryption and over OTA.

### Added
- **Opt-in NVS encryption** (#31 step 5). Every image carries NVS encryption
  with the HMAC eFuse scheme but burns nothing by itself.
  `cmd/nvs_encrypt {"confirm":"burn-efuse-key5"}` flags the board; the next
  boot snapshots NVS, burns an HMAC key into `BLOCK_KEY5`, erases the
  partition and writes everything back encrypted. A boot interrupted after
  the burn resumes from the plaintext copy still on flash. `state/security`
  gains `"nvs"` and `"efuse_keys"` (the purpose of each eFuse key block).

## [0.16.1] — 2026-10-27

The firmware is now built in CI; signing stays on the workstation.

### Added
- **Firmware built in CI** (#31 step 4). A `v*` tag runs the
  `firmware-release` workflow, which builds the field and bench images in the
  official ESP-IDF image and attaches the bundle to the tag's Gitea release.
  `ota_upload.sh --from-ci <tag> --sign` downloads it, checks the checksums
  and the commit, runs the HIL gate on the CI bench image, signs the CI field
  image with the YubiKey and rolls it out. Signing stays local.
  `flash_safe.sh --image <dir>` flashes such a prebuilt image.

## [0.16.0] — 2026-10-27

The firmware image carries no secrets: WiFi, the web login and the GlitchTip
DSN are all runtime config now.

### Changed
- The firmware image carries no secrets any more (#31 step 3); `secrets.h` is
  gone and a clean checkout builds as is.
  - WiFi: no compiled-in floor. An unprovisioned board boots the AP portal
    (`/wifi`); the fleet already ran from NVS.
  - Web login: no compiled-in default. Without one set (`/config`,
    `cmd/auth`) the gate is off and the board warns, as with the old
    placeholder.
  - GlitchTip DSN: runtime config, `cmd/endpoint` `{"glitchtip_dsn":"…"}`
    (NVS, never echoed). A board with none keeps the reporter off;
    `state/net` gains `"glitchtip":true|false`.
- `cmd/wifi {"reset":true}` over MQTT only drops a pending candidate (refused
  without one). It used to wipe the WiFi creds, which without a compiled-in
  floor would strand a remote board in the AP portal. A full wipe is the BOOT
  button or the web factory reset.

## [0.15.0] — 2026-10-26

No shared secrets left for MQTT, the relay or OTA: every board proves who it
is with its own enrollment key. The server stack now deploys itself from CI.

### Added
- **CB-Sig device auth on the server side** (#31, step 2). A board can
  authenticate with its enrollment key instead of a shared secret: it signs
  the request (ECDSA P-256 over method, path and time) and sends its leaf +
  budka sub-CA. The relay checks the chain up to the rfa root and that a
  board writes only its own stream; the OTA download (`/ota/`) asks the
  manager via nginx `auth_request`. The legacy bearer / Basic auth keep
  working for firmware that does not sign yet;
  `chytra_relay_authorized_total{method}` shows who still uses them.
- **The server stack deploys from CI** like the other swarm stacks
  (`alice-pub/ci-actions/portainer-deploy@v5`): every push to `main` that
  passes the build and Trivy gate updates the Portainer stack from
  `server/docker-compose.prod.yml`, pinned to that commit. Config files from
  the repo (`server/deploy-configs.txt`) ship as content-addressed swarm
  configs, so a nginx/mosquitto/relay/mediamtx change deploys too.

### Security
- **No relay token or OTA password in the firmware image** (#31, step 2).
  The board signs the relay POST and the OTA download with its enrollment
  key (CB-Sig, `main/dev_auth.c`); `RELAY_AUTH` and `OTA_PASSWORD` are gone
  from `secrets.h`. A board without a clientAuth enrollment cert neither
  streams nor checks for OTA (`state/ota` = `disabled-no-cert`). The server
  side is deployed (relay on server-host, manager + nginx in the stack).

## [0.14.1] — 2026-10-26

The 0.14.0 tag never shipped: its HIL gate found the SD mount bug below.

### Fixed
- **A failed SD mount left the calling task at a raised priority for good.**
  ESP-IDF 6.1 deletes the SDMMC controller mutex while still holding it when
  a mount fails, so FreeRTOS never lets that task drop an inherited
  priority: with no card the main loop ran at priority 20 instead of 1
  (above tcpip), and httpd did after a failed `/debug/sd_remount`. The mount
  now runs on a short-lived task. `/debug/cores` also reports
  `base_priority` and `state`.

## [0.14.0] — 2026-10-26

Lighter audio: micro-flac instead of libFLAC, mono instead of a duplicated
stereo pair, and FLAC on by default.

### Changed
- **FLAC encoder is now `esphome/micro-flac`** from the ESP Component Registry
  instead of the vendored libFLAC 1.5.0 (#26). Same `audio/flac` stream and
  `flac_enabled` switch; on the bench the audio task needs ~30 % less CPU
  while streaming, the image is 37 KB smaller and real recordings come out
  ~2 % smaller. Numbers in `firmware/components/cb_core/README-flac.md`.
- **Audio is sent mono** (#27). The PDM still samples both slots (L == R), but
  the firmware drops the right one right after the read: PCM is
  `audio/L16; channels=1` (256 instead of 512 kbit/s), FLAC encodes one
  channel (bench: audio task 6.4 → 4.0 % CPU while streaming). VAD timing
  and thresholds are unchanged. The relay now respawns ffmpeg instead of
  reattaching when a reconnecting writer changes rate or channel count.
- **FLAC is the default codec on every build** (`flac_enabled` ON; was ON
  only on bench/debug builds). Boards that never set the key switch to FLAC
  after the update; an explicitly stored value is kept.

### Security
- **No MQTT password in the firmware image** (#31, step 1 of the
  secret-free image). The fleet broker accepts only the enrollment
  certificate, so the compile-time `MQTT_USER`/`MQTT_PASSWORD` were unusable
  there and only leaked the shared account of the old HA broker. `userpass`
  auth now needs `mqtt_user`/`mqtt_pass` from a `cmd/net` record. Host tools
  (`tools/mqtt.sh`, `coredump_recv.py`, HIL) use the client certificate or
  `CB_MQTT_USER`/`CB_MQTT_PASS`; the HA bridge in `deploy-prod-portainer.py`
  reads `server/secrets/ha_bridge_{user,pass}`.

## [0.13.0] — 2026-10-21

Sensors find themselves, a dead one stops reporting, and the bench got its
I²C bus diagnosed with the board's own ADC.

### Added
- **BMP280 / BME280** in the BMP slot, picked by chip ID next to BMP388/390;
  same channels, so HA sees no difference.
- **Sensor auto-discovery.** Each chip type lists every address it can strap
  to (SHT4x 0x44–0x46, BMP 0x77/0x76, INA226 0x40–0x4F); a slot binds to the
  first candidate that passes identification and keeps its historic HA ids,
  further chips are added as extras (`bmp76`, `pressure_76`) and announced via
  discovery.
- **`ina_shunt_mohm`** config key (default 10 mΩ, the LaskaKit module); the
  0.1 Ω constant read that module 10× low. Current published to 0.1 mA.
- Debug endpoints: **`/debug/i2c_quiet`** (probe an address with the bus
  locked), **`/debug/i2c_scope`** (ADC-sampled SDA trace, SDA wired to D0),
  **`/debug/led`** (blink the IR / capture LED for power measurements).

### Changed
- Sensors are re-read and re-detected **every 10 s**, not only on the
  telemetry tick; the web page and OLED follow a re-plug within seconds.
- Bench (debug) builds default to the bench's wiring: bus0 on D4/D5, button
  D3, buzzer D6, capture LED D7 (+ the bench's usual toggles). Release
  defaults unchanged.

### Fixed
- **Stale sensor values.** SHT4x / BMP / INA226 kept their last reading after
  reads started failing, so a dead sensor looked live in HA; a failed read now
  drops the value and repeated failures mark the chip absent until it is back.
- **`/i2c` showed cached state**, not a real read (INA226 "OK" while
  unplugged, MAX17048 "MISSING" forever after a failed boot probe); labels
  now show the real bus pins.
- **bus0 transfers** run under one lock, and a timed-out transfer resets the
  controller (IDF leaves it running); the unlocked recover could abort
  another task's transfer. OLED init/flush failures 6 → 0 per 70 s on the bench.
- The INA226 / MAX17048 probes no longer reset the shared bus for a part
  that isn't fitted.
- Throttled log lines were swallowed for the first window after boot.
- **Manager:** config values that arrived before their discovery config were
  dropped after a manager restart (blank Configuration tab).

## [0.12.2] — 2026-10-14

### Fixed
- **No domain from a MikroTik DHCP server.** The board never asked for
  option 15 (Domain Name); dnsmasq sends it anyway, RouterOS only when asked,
  so a board on router.grg kept the `doma` fallback and a certificate for
  the wrong name. Option 15 is now in the DHCP parameter request list.

## [0.12.1] — 2026-10-14

A board accepts a certificate from any budka sub-CA under the rfa root, so a
new local network (grg) gets its own sub-CA without another OTA.

### Changed
- **Enrollment trusts the rfa root, not one sub-CA.** The issued leaf must
  chain through exactly one intermediate, signed directly by the embedded
  rfa root, whose CN starts with "Chytra Budka Sub-CA"; the intermediate the
  manager returns is stored next to the leaf. The broker stays pinned to the
  primary sub-CA. Needed before a router hands out a domain outside the
  primary sub-CA's name constraints (`.grg`).
- **Manager** picks the issuing sub-CA by the name constraints in each
  loaded certificate (`CB_CA_EXTRA_CERTS`); see
  `server/DEPLOY-prod.md` §6b.

### Fixed
- **`state/net` reported `"https":false`** when MQTT came up before the
  HTTPS server, so the manager linked to `http://`. It is republished once
  HTTPS is up.
- Native tests `test_csr` and `test_san_fp` were silently skipped on every
  host (broken mbedtls version probe); they run again.

## [0.12.0] — 2026-10-13

The manager (cb.example.com) can see and fix a board's web login, and its links
open the board's pages without a password prompt.

### Added
- **Token login from the manager.** A link carrying
  `?t=<exp>.<HMAC-SHA256(web password, "cbweb1|<id>|<exp>")>` is answered
  with a redirect to the same URL without it and an HttpOnly cookie for the
  token's lifetime (max 7 days); the gate accepts the cookie like Basic
  auth. The manager sets a random web password per board (`cmd/auth`) and
  mints the tokens, so the password never reaches the browser. Bad, foreign
  or expired tokens fall through to the normal prompt.
- **`state/security`** (retained): `{"auth":"off|default|custom",
  "ap_default":bool}` — flags only, never a secret. Republished on connect,
  when HTTPS comes up and after every login change.
- **`state/net`** gains `ip`, `host` (the `<id>.<domain>` name the
  certificate carries) and `https`, for links to the board's own pages.
- **OLED screensaver** (`oled_sleep_s`): blanks the panel after N s without
  a button press, the next press only wakes it. `-1` (default) = 300 s when
  an external button pin is mapped, otherwise never; `0` = never.
- **BLE allowlist over MQTT:** `cmd/ble/save` / `cmd/ble/forget` (the twin of
  the `/ble` page's save/forget) and a retained `state/ble/saved` list, so a
  meter can be saved on a box whose web UI is out of reach.
- **MeshCore link** (`mc_tx` pin function, `firmware/main/mc_link.c`): a
  one-way UART line that feeds a MeshCore sensor node every 30 s — SHT41,
  BMP388, PIR count and every streaming UC96 meter (numbered by id, one LPP
  channel each on the sensor side). Checksummed, invalid values omitted.
  Unmapped boards are untouched. Bench-verified end to end over LoRa; see
  [firmware/MESHCORE.md](firmware/MESHCORE.md).

### Fixed
- **A browser no longer freezes on the last MJPEG frame** when a frame write
  fails (e.g. `esp-aes` out of internal DMA RAM during a capture with BLE
  on): the stream socket is closed so the client sees the end. The stalls
  themselves are RAM pressure, not AES — measured and written up in
  [firmware/HTTPS.md](firmware/HTTPS.md); hardware AES stays (software AES
  cost ~25 % throughput and +15 pp CPU).

## [0.11.2] — 2026-10-13

Same firmware as 0.11.1, which never shipped.

### Fixed
- `ota_upload.sh` refused every build after the 0.11.0 `build.sh` change:
  its deployable-profile guard compared the whole sentinel, which now also
  records the IDF tree and overlay hash, against the bare profile name. It
  reads the first word now.

## [0.11.1] — 2026-10-13

BLE works again next to the camera, the mic and TLS.

### Fixed
- **Turning BLE on no longer kills the mic or TLS.** The BT controller and
  the NimBLE host pools came up a moment before the PDM mic and TLS and took
  the internal DMA-capable RAM they needed: `i2s_alloc_dma_desc` failed (mic
  dead) and `mbedtls_ssl_setup` returned -0x008D; on a busier board the host
  task was never created and every scan failed with `BLE_HS_EDISABLED`
  (rc=30). The NimBLE host now allocates from PSRAM, and the WiFi hot-path
  code runs from flash (`ESP_WIFI_IRAM_OPT`/`RX_IRAM_OPT` off, ~18 KB). Bench
  with BLE on: `int_free` ~34 KB and `dma_largest` ~18 KB idle; minimum
  `dma_largest` 7.9 KB under MJPEG stream + captures + TLS (v0.10.2 without
  BLE bottomed out at 5.9 KB). A UC96 connects and publishes V/I/P/Wh.
  MJPEG throughput drops ~5 % (150 → 142 KB/s).

### Changed
- `ota_upload.sh` rolls out to the garage rack camera `ex03` last.

## [0.11.0] — 2026-10-13

Toolchain release: ESP-IDF v6.1 and the latest managed components, plus a
large internal-RAM win that makes BLE worth re-testing.

### Changed
- **ESP-IDF v6.0.1 → v6.1** (mbedTLS 4.0.0 → 4.1, GCC 15.2). Brings the
  v6.0.2/v6.0.3 security fixes the fleet was missing: ESP-TLS CA verification
  bypass on session resumption, lwIP DHCP MTU-0 / TCP OOS underflow / DNS
  overflow, SoftAP DHCP server OOB read (CVE-2026-45160), httpd request
  smuggling and header injection, FatFs hardening. No firmware API changes
  were needed; the image grows ~170 KB (41 % of the app slot still free).
- **Components:** esp32-camera 2.1.6 → 2.1.8 (SCCB fixes; OV3660 untouched,
  so the gain-ceiling workaround stays), mdns 1.11.1 → 1.14.0, mqtt
  1.0.0 → 1.1.0.
- **BT controller runs from flash** (`CONFIG_BT_CTRL_RUN_IN_FLASH_ONLY`). Its
  IRAM code occupied internal RAM even with `ble_enabled=OFF`, and v6.1 grew
  it by ~3 KB — most of that release's RAM cost. Bench, same board, idle:
  `int_free` ~29 → ~46 KB, `dma_largest` ~15 → ~31 KB versus v0.10.2. The
  cost is BLE hiccups during flash erase on a BLE-on board.
- esp-mqtt client buffers live in PSRAM (its 4 KB input buffer sat exactly on
  the always-internal threshold), and the unused HTTP(S) server events are
  compiled out.

### Fixed
- **`tools/build.sh` never applied edited `sdkconfig.defaults*`** to an
  existing build dir: the reconfigure sentinel recorded only the profile name,
  so overlay edits and IDF upgrades were silently ignored by incremental
  builds, including the field image `ota_upload.sh` ships. The sentinel now
  keys on the IDF tree and the overlay contents.

## [0.10.2] — 2026-10-12

First-time-builder pass: everything reported against the public repo after
the 0.10.1 release, plus the checks that keep this class of defect from
reaching the public issue tracker again.

### Fixed
- **server(manager): concurrent config writes to the same device/key now wait
  for their own MQTT echo.** Manager tests run in CI; the web image builds
  from its committed npm lockfile. Updated the boot/reboot runbook and stale
  broker and OTA references in the operations docs.
- **fw(pir): a bare board no longer reports `"pir": true`.** The boot probe
  tested for one floating pattern and called everything else "driven", so a
  pin held HIGH with nothing wired to it read as a sensor — the one bring-up
  step `/selftest` could not fail. Now three-state: only a line actively sunk
  LOW (an idle AM312) confirms a sensor; "held HIGH" stays unconfirmed and is
  resolved by the existing 3-edge promotion. Also stops seeding the debounced
  state to `false` on an already-HIGH line, which manufactured a phantom
  motion event (and a photo) every boot and started the stuck-high timer that
  surfaced as `pir_wedged`; `pir_wedged()` is now gated on likely_present.
- **server bootstrap fails cleanly.** `init-secrets.sh` cleared its
  cleartext `mosquitto_passwd.plain` only on the happy path, so any docker
  failure left five service passwords on disk silently and indefinitely — now
  removed from an EXIT/HUP/INT/TERM trap. `dev-pki.sh` ran
  `docker run … "$(docker build -q ./toolbox)"`, where `set -e` cannot see the
  build's exit status, so a failed build died as "invalid reference format"
  pointing at the script instead of at the real error.
- **Operator-local files are gitignored and templated.** `flash_safe.sh`'s
  MAC allowlist (`firmware/tools/devices.txt`) was undocumented, had no
  example and was not ignored — one `git add -A` from publishing a fleet's
  MACs. Adds the rule plus `devices.txt.example`. `server/.venv/`, which the
  README quickstart tells you to create, is ignored too.
- **Docs stop contradicting each other.** `idf.py build` is documented
  accurately (profile-less, not broken — IDF auto-applies `sdkconfig.defaults`
  and its `.esp32s3` sibling; skipping `set-target` is the real failure);
  HIL is documented as `./run.sh`, matching the HIL README; and the AP portal's
  password is stated (`chytrabudka` by default, random-per-boot QR only when an
  OLED is fitted) instead of promising a serial-console line that the firmware
  deliberately never prints.
- **HIL refuses to strand a board.** `reset_board` factory-resets the bench
  before any test, but the missing-credentials check ran afterwards — bare
  `pytest` wiped the board and then failed everything with "no route to host".
  The guard now runs before the wipe.
- **SECURITY.md documents the shipped enrollment trust model** (TOFU approval
  + pinned public key, and the `CB_ENROLL_TRUSTED_DEVICES` bypass that must
  not list a field unit) rather than the private MQTT signer's topic/ACL
  anchor.

### Added
- Public export gains a **dangling-reference check**, fatal like the
  leak-check: excluding a path never rewrote the files citing it, so every
  exclusion left dead pointers in shipping sources — invisible privately,
  visible only to someone reading the published repo. Flags excluded paths
  that are still cited (with a `# cite-ok` opt-out for files the docs tell you
  to create) and markdown links with no target. Cleared 14 such references.

## [0.10.1] — 2026-08-26

Docs & public-release patch — no firmware behaviour change (the only firmware
tree touches are two comments). First release published to GitHub.

### Added
- README: field-unit + bench-rig photos, management-UI screenshot (device ids
  pixel-censored, camera thumbnails swapped for CC0 kittens), CI badge,
  build-tier guide, **Try it without hardware** (compose + fake-device), issue
  pointer, linked repository-layout table.
- Public-export pipeline: firmware/tools + server/ + relay/ + metrics-bridge/
  ship; placeholder enrollment CA swap (cmp-asserted); wider scrub map +
  leak-check; real author identity on the squash commit.

### Fixed
- Root README power-mode table now matches the code (enter ≥ 65 %, leave
  < 50 %, safe < 30 %/≥ 35 %; Triggered is the default).
- firmware/README: two `cd firmware` + `firmware/tools/…` double-path blocks;
  `fetch_le_roots.sh` now says WHY it is required (the mbedTLS cert-bundle
  input, per sdkconfig) and the root-README quickstart gained the step; one
  canonical ESP-IDF sourcing line + install link in both READMEs.
- server/README: the mTLS verify block was truncated — replaced with two
  copy-paste commands verified against a fresh stack; local-dev URL +
  /etc/hosts + self-signed note added.
- Solar claims reframed to match reality repo-wide (Solar-Ready; fielded units
  run on USB/powerbank; the MPPT+battery chain is designed, not yet fielded).
- SHOPPING.md rewritten as a plain parts list (procurement diary removed).
- Doc/code drift: cb-<id> AP SSID + MQTT topic naming, stale server status,
  dangling private references (SIGNING_CUSTODY, private commit hashes).

## [0.10.0] — 2026-07-28

Fleet-cutover release: boards, tooling and tests moved off the shared house
broker onto the standalone stack.

### Changed
- Compile-time endpoint defaults + the release tooling point at the stack;
  operator tooling follows; scripted per-device broker migration (with the two
  traps it walks around documented).
- HIL suite runs against the stack broker and got a determinism pass: wait on
  retained state (not a passed edge), one 240 s auto-revert run, per-test
  provisioned-board declaration, one resolver for provisioning creds, EXIF
  asserts inspect a single captured frame, camera sweep opt-in + bench-only.

### Fixed
- fw(mqtt): reboot when enrollment lands after the client identity was
  already decided.
- server: archived-photo dedup by content only (not seq); trusted devices
  exempt from the issuance rate limit; HA state bridge one-way.

## [0.9.0] — 2026-07-27

The standalone server stack and the firmware network/TLS track that talks
to it.

### Added
- **server/**: standalone docker-compose stack — nginx TLS edge, mosquitto
  mTLS broker, manager (enrollment CA + OTA store + web UI), media + metrics
  containers; Swarm/Portainer site deploy; OIDC login incl. a public PKCE
  client, allow-list matching any identity claim (+ regression tests).
- **fw networking**: runtime endpoints (`net_store` candidate ladder,
  `cmd/endpoint`, `state/net`); MQTTS with the mTLS client identity from the
  enrollment cert; HTTPS enrollment transport with TOFU retry + `cmd/cert`
  renew; the embedded sub-CA pinned as the broker trust anchor.
- **fw sensors**: Grove ultrasonic ranger + soil moisture (pin functions
  `sonar`/`soil`), sonar proximity photo trigger, soil/distance on the OLED
  ENV page.

## [0.8.7] — 2026-07-10

- Three camera-only boards onboarded into the fleet.
- MQTT photo cap 200→400 KB (4×400 ring) — fixes stale HA photos.
- Exporter per-host config moved from inventory to group_vars.

## [0.8.6] — 2026-06-27

- OLED blinks only on a real capture (in sync with the jingle); VAD blink
  gated on `vad_enabled`.

## [0.8.5] — 2026-06-23

- OLED layout cleanup — trigger ticks into clean rows.

## [0.8.4] — 2026-06-23

### Fixed
- **Camera AGC was pinned at 1× — the driver wrote the enum ordinal instead
  of the real OV3660 gain ceiling.** Auto-IR night shots were effectively
  dead before this. Real ceiling written, `cam_gainceil` default 32×.
- OLED light bar reads exposure×gain, with VAD/IR threshold ticks.

## [0.8.3] — 2026-06-23

- VAD photo/event trigger fires in Max mode too (was Active-only); default
  D5 → buzzer.

## [0.8.2] — 2026-06-23

- Compile-time default for bus0 flipped to D6/D7 — frees the RTC-capable
  pads (D0–D5) for wake sources.

## [0.8.1] — 2026-06-23

- MAX17048 per-round bus0-recover storm dropped (plain bounded read) — fixes
  shared-bus dropouts / dark OLED.
- Pin map hardening: RTC-capability guard, I²C singleton, boot audit.
- Hibernate: clear EXT1 before arming so a disabled PIR can't wake deep sleep.

## [0.8.0] — 2026-06-22

### Changed
- **BREAKING: device id renamed** `chytra-budka-<m>_<m>` → `cb-<6hex>` —
  MQTT topics, hostname, AP SSID all follow.

### Added
- Capture-time watermark in EXIF + the MQTT caption string.
- Unified web header + merged Status table.

### Fixed
- SD maintenance + photo publish moved off the WDT-watched capture worker;
  retention isolated on its own task with a per-pass budget.
- Robustness audit: oversized stack buffers moved to heap.
- UC96 meter exporter: unified `meter_*` schema, per-host allowlist, BLE
  scan pause while connected.

## [0.7.2] — 2026-06-20

- OLED splash comes up early in boot, boot jingle fires with it.

## [0.7.1] — 2026-06-20

- Audio HIL: matrix-driven tests + `/selftest` GPIO observability.
- `audiofx` fan-out — every sound reaches both outputs; synth tones at full
  scale.

## [0.7.0] — 2026-06-20

Audio output release.

### Added
- LEDC square-wave buzzer as a mappable pin function; staccato melodies,
  legato SFX (`cmd/sfx`), optional capture beep, boot chime.
- Experimental PCM playback over I2S PDM TX (a DIY 1-bit DAC) with loudness
  limiter and test tone; buzzer/PCM selection via `spkr_tone`.
- Arbitrary melodies + looping alarm over MQTT; `AUDIO.md`.

## [0.6.3] — 2026-06-20

- `power_profile` ladder + hibernate deep-sleep; OLED/wake overhaul.
- HA lovelace: FW-agnostic entity resolver + power_profile select.

## [0.6.2] — 2026-06-19

- VAD DC-offset fix; PIR light-sleep wake; powersave knobs; OLED dashboard.
- Faceplate v012 print export.

## [0.6.1] — 2026-06-19

- Faceplate v012: wire comb + baked print config.

## [0.6.0] — 2026-06-18

- Universal I²C transport — any peripheral on any bus.
- Camera-faceplate CAD iterations (XIAO Sense cradle, camera recess).

## [0.5.3] — 2026-06-14

- HIL: TWDT-hang window widened 35 s→55 s (multi-task watchdog timing).

## [0.5.2] — 2026-06-14

- OTA tooling: auto clean-rebuild of a stale binary under `--sign`.

## [0.5.1] — 2026-06-14

### Added
- OLED paged status display: button cycling, env dashboard with big numbers,
  camera light bar, web-URL QR, reboot/OTA overlays; on-demand animated boot
  logo; external OLED-control button as a pin function.
- Project logo artwork.

### Fixed
- SoftAP onboarding crash + WiFi scan picker + mobile-friendly list;
  onboarding creds commit on association when no known-good set exists.
- Bench/debug builds default `ota_enabled` OFF.

## [0.5.0] — 2026-06-12

First fleet release since 0.4.7 (the 0.4.8 tag was the universal/PM build whose
field OTA RAM-starved TLS and was rolled back — see the BLE note below).

### Added
- **WiFi onboarding on the bench OLED.** An unprovisioned boot with a display
  present shows a WiFi-join QR on the SSD1306; scanning it joins the box's AP
  and the captive portal opens the `/wifi` setup form. On the `unprov` first
  boot the AP uses a **random per-boot password** (`wifi_mgr_use_random_ap_pass`,
  replacing the public `AP_PASS_DEFAULT`; never logged by value) so a fresh
  board isn't reachable on a guessable credential — the operator reads it from
  the on-screen QR. Sticky AP-only keeps stable creds; operator-custom AP creds
  always win. HW-verified end-to-end on a genuinely unprovisioned bench.
- **Captive-portal auto-pop** (`dns_hijack.[ch]`): a UDP:53 responder answering
  every A query with the AP IP, DHCP option-6 advertising the box as DNS, and a
  captive 404 handler serving the `/wifi` form — so the portal opens
  automatically on join (previously a comment claimed a DNS responder that
  never existed, so it never did).
- **WiFi scan picker in the captive form**: a "Scan networks" link
  (`/wifiscan?to=wifi`) lists nearby APs and pre-fills the SSID, staying in the
  lightweight captive flow.
- **Onboarding AP creds echoed to the local console** (~every 30 s, AP mode
  only — MQTT + GlitchTip are down then, so it never leaves the box): an
  operator fallback when the QR won't scan, and how the serial-free HIL learns
  the per-boot random AP password to drive the provisioning gate.
- **OLED swaps QR ↔ status on AP join/leave**: while onboarding, the join QR
  shows until a client associates to the SoftAP, then the panel flips to the
  status page (AP id + client count + portal address + sensors); it flips back
  to the QR when they disconnect. Driven by `wifi_mgr_ap_sta_count()`, polled
  by the OLED refresh loop.
- **Generic I²C sensor registry** (`sensors.[ch]`): one `CB_SENSORS[]` table
  drives MQTT telemetry, HA discovery, the `/` HTML UI, the OLED, and `/i2c` +
  `/sensors` — adding a sensor is now one driver + one row. Historic HA
  `object_id`s (`temp`/`humidity`/`temp_ext`/`humidity_ext`) preserved.
- **BMP388** pressure/temp driver (`bmp388.[ch]`, bench bus0 @0x77 → `temp_bmp`
  + `pressure`); bench **SSD1306 OLED** status display + QR + custom boot logo.
- `/sensors` endpoint; MAX17048 on both buses surfaced in `/i2c` + `/sensors`.

### Fixed
- **Intermittent bus1 (bit-bang) SHT41**: the software I²C bus had no mutex, so
  a telemetry refresh racing the HTTP scan corrupted GPIO transfers. Added a
  FreeRTOS mutex on every bit-bang transaction (10/10 vs ~0/6 reads under load).
- Honest `/i2c` + `/sensors` verdicts (real reads, not address probes that
  false-ACK on the bit-bang bus); internal SHT41 boot-init recovery.

### Field deploy note
- This image compiles in `cb_pm`. The field board must have **`ble_enabled=OFF`
  before OTA** or TLS RAM-starves (the 0.4.8 silent-brick); recover a failed
  field OTA by **power-cycling** (bootloader rolls back the unvalidated app) —
  never USB-flash the field.

## [0.4.7] — 2026-06-10

Host-side / infra release — **firmware is byte-identical to v0.4.6** (the change
below is in `metrics-bridge/`, not `firmware/`). Tagged so `main` HEAD is a clean
release the OTA tooling can ship from directly.

### Added
- **`metrics-bridge`: ingest native BLE meter telemetry into Mimir** — the
  on-device BLE (UC96) meter readings now flow through `cbprom.py` into Mimir
  with alerts + the Grafana view, alongside the existing UC96-over-BT path.

## [0.4.6] — 2026-06-10

### Fixed
- **Crash (panic loop) when web-admin auth is enabled under load.** A PSRAM-
  stacked HTTP worker (the async `/capture` task — given a PSRAM stack to survive
  BLE-on internal-DRAM fragmentation) resolved the basic-auth creds on every
  request via `auth_store_get_effective()`, which read NVS — a flash op that
  disables the PSRAM cache. With the task's own stack in PSRAM that trips
  `esp_task_stack_is_sane_cache_disabled()` → `panic_abort`. Coredump-confirmed
  on the bench under concurrent authenticated `/capture` load on a weak link with
  BLE on (the latent risk commit 72ee6e5 flagged). The field never hit it only
  because auth was disabled (placeholder creds) — enabling `/config` auth would
  have exposed it.
  Fix: `auth_store` now caches the effective creds in **internal RAM**, read from
  NVS once at boot (`auth_store_init()`, app_main/internal stack) and refreshed on
  `auth_store_set()` (the mqtt task). The per-request gate serves from RAM with no
  flash access, so it is safe on any task stack.

### Added
- **`test_stress_soak.py`** (opt-in `-m stress`, `CB_STRESS=1`) — concurrency +
  soak load test: hammers fresh TLS handshakes + authenticated bulk endpoints
  (`/mic.wav`, `/capture`) under BLE-on, asserts no reboot, reports TLS-error /
  MQTT-drop degradation. This is what reproduced the crash above and is the
  before/after gauge for memory/TLS tuning.

### Notes
- **HW-AES kept ON** (power). Under BLE-on + concurrent bulk TLS the `esp_aes`
  DMA-buffer alloc can still fail ("esp-aes: Failed to allocate memory",
  CHYTRA-BUDKA-QK) — a **non-crash degradation** (TLS retries). Software AES
  (no DMA buffer) was bench-tested: frees ~2 KB contiguous internal DMA and
  eliminates the OOM, but costs CPU/power; deferred for the field's low-rate-TLS
  duty cycle. The crash-loop that previously amplified this OOM is gone with the
  auth fix. See `firmware/sdkconfig.defaults` (MBEDTLS_HARDWARE_AES note).

## [0.4.5] — 2026-06-09

### Fixed
- **`task_wdt` reboots root-caused to a busy-spin in `/mic.wav`.** Coredump from
  bench v0.4.4 (panic: *"main (CPU 0), IDLE0 (CPU 0) did not reset the watchdog"*)
  pinned it to `mic_wav_get`'s empty-ring wait: `vTaskDelay(pdMS_TO_TICKS(8))`
  rounds to **0 ticks** at `CONFIG_FREERTOS_HZ=100`, and `vTaskDelay(0)` does not
  yield to lower-priority tasks. When the audio ring stayed empty (notably with
  BLE on, which starves the i2s DMA) the loop spun at httpd-task priority,
  starved the main loop + IDLE0 on CPU0, and the task watchdog rebooted ~30 s
  later. This is what made the fleet "unstable since BLE" — the bug is the
  tick-rounding spin; BLE is the amplifier that keeps the ring empty.

### Changed
- **New `cb_delay_ms()` helper (`main/cb_time.h`)** floors every short wait at one
  tick so it always yields. Replaces the silent `pdMS_TO_TICKS(<10 ms) → 0`
  footgun at all 8 sites (`mic_wav_get`, `sht41`, `i2c_bb`, `pir`, `battery`) —
  the sensor ones were also waiting 0 ms, a latent timing bug (e.g. SHT41 needs
  ~8 ms to convert; likely behind some `selftest degraded: sht41` noise).
- **`/mic.wav` hardened**: ends the stream after a 2 s no-audio stall instead of
  holding the socket (and the single `s_mic_busy` slot) open for the full cap;
  default cap lowered 300 → 60 s to match the handler doc.
- **Anti-regression**: `make test` now grep-gates against bare
  `vTaskDelay(pdMS_TO_TICKS(<10 ms))`, and a new HIL test (`test_mic_stream.py`)
  asserts `/mic.wav` always returns within a bound without rebooting the board.

### Tooling
- **`ota_upload.sh` is now release-only**: refuses to deploy an untagged
  `git describe` dev build (`vX.Y.Z-N-gSHA`) — the OTA feed must carry tagged
  SemVer releases (`--force` overrides for a deliberate dev/canary push).
- **`ota_upload.sh` auto-sources the HIL provision creds** from the active (or
  uniquely-configured) NetworkManager WiFi when `CB_PROVISION_SSID/PSK` aren't
  set; reading a stored PSK can still need an authorized session, so an explicit
  export (or `sudo`) remains the fallback.

## [0.4.4] — 2026-06-08

### Fixed
- **"no photo yet" placeholder painted over the photo.** The `.frame` placeholder
  is `position:absolute` while the `<img>` was static, so it stacked ABOVE the
  image (and over a running stream). Fixed the z-order — placeholder (0) < image
  (1) < caption (2) — and JS now hides the placeholder once `#view` loads (covers
  the stream-letterbox case too) and shows it again on error.

### Changed
- **Mic gain folded into the player.** Dropped the separate gain slider; playback
  routes through a fixed 10× Web-Audio boost and the `<audio>` element's own volume
  control sets the effective gain (0–10×, default ~3×). One control, in the player.

## [0.4.3] — 2026-06-06

### Fixed
- **`/capture` + MJPEG stream now WORK with BLE on** (v0.4.2 only stopped them
  hanging; they still 503'd). The per-request HTTP camera task stacks (12 KB
  `/capture`, 8 KB `/stream`) are now allocated from **PSRAM**
  (`xTaskCreatePinnedToCoreWithCaps` + `MALLOC_CAP_SPIRAM`), so they no longer need
  a contiguous internal-DRAM block — which BLE-on fragments down to ~2-3 KB. Bench
  BLE-on: `/capture` 200 + `/stream` 200, no internal-DRAM leak over repeated calls
  (self-delete via `vTaskDeleteWithCaps`). Capture is ~25 s BLE-on (camera/BLE coex)
  but completes reliably. **Caveat:** a PSRAM task stack must not be accessed during
  a flash-cache-disable window — these tasks do camera + TLS only (no flash), but a
  *concurrent* NVS commit / OTA / coredump is a latent crash risk (low; recoverable
  by reboot + the OTA rollback net).

### Changed
- **BLE host-pool buffers trimmed** to reclaim a little internal-DRAM headroom:
  ACL_BUF 12→6, MSYS 8→4, transport ACL/EVT 10/12→6/8, scan-dup cache 20→10.
  `MAX_CONNECTIONS` stays 3 (meter count unchanged) — only per-connection queue
  depth shrinks, fine for the UC96's low-rate 36-byte notify frames.
- `FREERTOS_TASK_CREATE_ALLOW_EXT_MEM=y` pinned (default on S3) for the PSRAM stacks.

## [0.4.2] — 2026-06-06

### Fixed
- **`/capture` + MJPEG stream no longer HANG when BLE is on (now degrade gracefully).**
  Root cause: each request spawns a worker task (12 KB / 8 KB stack) and BLE-on
  fragments internal DRAM down to a ~2–3 KB largest free block, so `xTaskCreate`
  fails — and the old failure path completed the async request with **no response**,
  so the client hung indefinitely. The failure paths now return **503** ("low memory;
  try with BLE off") instead of hanging. BLE **off**, both work as before; BLE **on**,
  live HTTP capture/stream are limited by internal-DRAM scarcity (the auto-capture
  archive + `/last.jpg`/`/photos`/`/view` still work). Fully restoring them BLE-on
  needs the internal-DRAM headroom from a BLE-buffer trim — tracked separately.
- **Home-page preview no longer jumps; Capture keeps the overlay.** The `/` photo
  frame reserves the camera's **capture aspect-ratio (read from `cam_framesize`, not
  hardcoded)** and shows a placeholder when there's no frame, so the layout doesn't
  reflow when `/last.jpg` loads or 404s. Clicking **Capture** now re-shows the
  caption with the *fresh* frame's EXIF (via `/last.json`) instead of hiding it;
  **Stop-stream** reloads the latest stored frame (+ its caption) instead of clearing.

### Changed
- **BLE on/off moved to the `/ble` page** — Enable / Disable / Reboot buttons, off
  the generic Settings form (one control for the `ble_enabled` knob). BLE still
  starts cleanly only at boot, so a Reboot button sits alongside.

## [0.4.1] — 2026-06-06

### Fixed
- **`esp-aes: Failed to allocate memory` under TLS load with BLE on.** With BLE
  enabled the BT controller takes ~52 KB internal DRAM, leaving the DMA-capable
  heap at ~2-3 KB largest free block (bench-measured: int_free 62→11 KB, dma
  28→3 KB). Concurrent fresh TLS handshakes then starved the HW-AES DMA alloc →
  OOM that destabilised the board. **HTTPS `max_open_sockets` 8→4** bounds peak
  concurrent AES demand: bench BLE-on, the OOM is gone (GlitchTip esp-aes stops
  incrementing under load) and real traffic (keep-alive / sequential) is 12/12;
  a synthetic fresh-handshake storm is now cleanly *refused* (ConnectError, board
  stays up) instead of OOMing.

### Changed
- **Internal-DRAM diet (helps BLE-on headroom).** Per-request HTTP scratch
  buffers (EXIF header peeks, the `/photo` read buffer) now allocate from PSRAM
  (`heap_caps_malloc(MALLOC_CAP_SPIRAM)` with internal fallback) instead of
  internal DRAM, and `CONFIG_SPIRAM_MALLOC_RESERVE_INTERNAL=16384` reserves
  internal headroom for DMA/AES/BT so PSRAM-eligible allocations don't eat it.
- **Multicore: lwIP TCPIP task pinned to CPU0** (`CONFIG_LWIP_TCPIP_TASK_AFFINITY_CPU0`).
  It defaulted to NO_AFFINITY at prio 18 and could be scheduled on CPU1 — where
  it would preempt the prio-10 audio pump and jitter the 32 ms PDM cadence.

### Known issue
- **`/capture` (on-demand HTTP capture) hangs when BLE is on** — reproduced on
  the committed v0.4.0 too, so it predates this change. The PIR/VAD worker
  capture path (the one that actually fills the SD archive) is unaffected.
  Tracked for a separate fix.

## [0.4.0] — 2026-06-06

### Added
- **On-image timestamp + telemetry overlay, in HTML/CSS (no pixel burn-in).**
  The device reads the EXIF it already writes (`jpeg_stamp.c`) back out and shows
  capture time + telemetry as a caption over the photo — on the home page `/`
  (the last stored frame) and in a new single-photo **viewer `/view?d=&f=`** that
  also lists the full EXIF below the image (trigger, device, firmware, sensor,
  AGC/IR/RSSI/MCU&nbsp;temp/battery/SOC/heap/uptime/…). The `/photos` gallery now
  links rows to `/view`. Reading EXIF is a bounded APP1-header scan, **not** a
  JPEG decode, so it's cheap on the S3 — unlike the burned-in overlay that was
  tried and removed (NOTES.md). Pixel burn-in stays dead; only the presentation
  moved to the browser.
- **`exif_read` module.** New `main/exif_read.c` — a defensive, pure-libc reader
  for the APP1/TIFF/IFD layout `jpeg_stamp.c` emits (both byte orders; every
  offset bounds-checked, since the JPEG is untrusted SD content). Plus
  `exif_json_num()` to pull numbers out of the UserComment telemetry JSON.
  Host-tested in `tests/native/test_exif.c` (round-trip + malformed inputs).
- **`GET /photo/exif?d=&f=`** and **`GET /last.json`** — the same metadata as
  JSON (telemetry embedded verbatim), for live debugging / scripting.
- **`camera_last_jpeg_peek_header()`** — copies just the front of the cached
  JPEG so the `/` overlay reads EXIF without duplicating the whole UXGA frame.

### Fixed
- **BLE meter values stretched the table.** The `/ble` + home-page meter rows
  used non-breaking spaces *between* fields too, making each row one
  unbreakable line; now only value↔unit is `&nbsp;`, fields are separated by a
  normal (breakable) space so the row wraps instead of widening the layout.

## [0.3.0] — 2026-06-06

### Added
- **BLE device management on the device web UI (`/ble`).** Local page to scan
  in-range BLE devices, name + save them, and watch their live state and last
  measured values — no Home Assistant needed. Saved devices form an **allowlist**:
  the firmware GATT-connects a UC96 (and ingests a BTHome sensor) ONLY if its MAC
  is saved, so a neighbour's meter is surfaced in the scan but never acted on.
  Bench-verified end-to-end: scan → save+name → auto-connect → `streaming` with
  live V/I/P/Wh/temp. Same top chrome as `/config`. Also `GET /ble.json` (live
  snapshot for polling) and `POST /ble/{name,forget,scan}`.
- **BTHome v2 passive sensors.** `ble_parse_bthome()` is now wired into the scan:
  a saved BTHome thermo-hygrometer (service-data `0xFCD2`) is decoded and
  published per device under `<base>/sensor/<mac>/{temperature,humidity,battery,voltage}`
  with HA discovery (throttled, passive — no connection). Unencrypted v2 only.
- **`ble_store` (NVS allowlist).** New `main/ble_store.c` — a small MAC→friendly-name
  map in its own NVS namespace (mirrors `wifi_store`), backing the allowlist + names.

### Changed
- BLE scan now runs continuously while enabled (not only until the meter slots
  fill) so the web UI keeps discovering candidates and observing BTHome; the
  per-meter connect is gated by the allowlist. The home page (`/`) gains a **BLE**
  link and, when a meter is streaming, a **BLE meters** summary table (last
  values) below the on-board sensors; `/ble` carries the same top nav as `/config`.
  Values render with a non-breaking space between number and unit so they don't
  wrap apart.
- Note: runtime `ble_enabled=ON` reliably starts BLE only at boot (the BT
  controller needs a large contiguous internal-DRAM block that a running system's
  heap is too fragmented to provide). The `/ble` page says so and points at a
  reboot when BLE is enabled-but-not-running.

## [0.2.0] — 2026-06-06

BLE meter reading, now in the single canonical fleet image, plus a build-profile
cleanup. Deployed as a vault-signed OTA after a green HIL gate.

### Added
- **BLE meter reading — Atorch UC96 power meters.** New optional NimBLE
  subsystem (`main/ble.c`, gated by `CONFIG_CHYTRA_BUDKA_BLE`; runtime knob
  `ble_enabled`, **default OFF**). Active low-duty scan finds UC96 meters by the
  `0xffe0` service UUID (ADV) or the `UC96_BLE` name (scan-response), connects,
  negotiates MTU (the report frame is 36 B > the 23 B default), subscribes to
  `0xffe1` notifications, decodes them with the host-tested `ble_parse_uc96()`,
  and publishes V/I/P/Wh/temp per meter to `<base>/meter/<mac>/…` with per-meter
  HA discovery. Up to 3 meters at once (field rig daisy-chains two), keyed by
  MAC; HA friendly-names downstream. WiFi keeps RF priority via SW coexistence
  (`ESP_COEX_PREFER_WIFI`). Bench-verified reading a live meter; 2-meter
  concurrency coded but untested. See [`firmware/BLE.md`](firmware/BLE.md).
  Compiled into BOTH images (field + bench); with `ble_enabled` OFF the BT
  controller is never initialised, so a board is byte-for-byte unaffected until
  it's flipped on.
- **Internal-DRAM telemetry in `diag/selftest`** — `int_free` / `dma_free` /
  `dma_largest` (`MALLOC_CAP_INTERNAL` / `MALLOC_CAP_DMA` + largest contiguous
  DMA block). `esp_get_free_heap_size()` is PSRAM-inclusive and hides the scarce
  internal pool that the BT controller, WiFi, and i2s/camera DMA actually share.

### Changed
- **Build profiles consolidated to two: `field` (the one signed OTA image) and
  `bench` (the one debug image).** They build the SAME code — BLE + the memory
  diet now live in the shared `sdkconfig.defaults.esp32s3`, not a per-profile
  overlay — and differ only by the `/debug/*` endpoints (plus, inherently, the
  OTA signature and poll cadence). `tools/build.sh` no longer wires the
  `signed`/`production`/`production-yubikey`/`secureboot-test` profiles; those
  overlays stay on disk for the documented Secure-Boot path (`SIGNING_CUSTODY.md`),
  built manually via `idf.py` if ever needed.
- **BLE memory diet** (now in `sdkconfig.defaults.esp32s3`, fleet-wide):
  `SPIRAM_MALLOC_ALWAYSINTERNAL=4096`, smaller WiFi static RX/TX buffers
  (`STATIC_RX=6`/`STATIC_TX=8`/`RX_BA_WIN=6`), trimmed BT/NimBLE pools
  (`MAX_CONNECTIONS=3`). The BT controller lives only in internal DRAM; without
  the diet, enabling BLE starved i2s/lwip and `task_wdt` crash-looped the box
  into safe mode. The WiFi-buffer trim applies even with BLE off; bench-validated
  (provision/MQTT/OTA stable on a comparable link).

## [0.1.0] — 2026-06-06

First tagged release. Deployed to the fleet (bench `ex01` + field `ex02`)
as a vault-signed OTA after a green HIL gate. Captures the work below.

### Added
- **Real on-device FLAC encoder** — libFLAC 1.5.0 vendored at
  `components/flac/` (with IDF wrapper + hand-written `config.h`), so
  `flac_enabled` produces real FLAC instead of the PCM stub fallback
  (~half the audio stream size, lossless). ~150 KB flash. On-device runtime
  validation (encoder memory, relay-side decode) still pending.
- **12 new live NVS knobs for field tuning** (cmd/cfg + web `/config` + auto HA
  entities, no reflash): camera image levels `cam_brightness`, `cam_contrast`,
  `cam_saturation`, `cam_sharpness`, `cam_ae_level`, `cam_wb_mode`,
  `cam_special_fx`, `cam_gainceil` (applied live via `camera_apply_tuning()`);
  and battery mode-FSM thresholds `soc_cont_enter/leave`, `soc_safe_enter/leave`
  (read live in `mode_tick()`, replacing the compile-time `SOC_*`). Defaults
  reproduce the prior hard-coded behaviour exactly.
- **SD card date-tree layout + autoprune + fast gallery.** Captures now land in
  `/sdcard/YYYY-MM-DD/HHMMSS_<seq>_<mac>_<trig>.jpg` (pre-SNTP shots in
  `/sdcard/boot/`; legacy flat files served as the `root` bucket) so a 10k-file
  card no longer pays a full-directory scan per request or per write. Space-based
  autoprune (`sd_autoprune` ON by default, `sd_min_free`, `sd_keep_days`) drops
  the oldest day-dir when the card fills. On-device migration folds loose
  flat-root JPEGs into day buckets. New `sd_layout.c` is pure, host-tested
  (`tests/native/test_sd_layout.c`).
- **WebUI photo serving hardened/fast:** day-bucketed `/photos` index,
  `/photos.json` API, immutable `Cache-Control` + `ETag`/304 + `Range`/206 on
  `/photo`, and a PSRAM listing cache keyed on a capture generation counter.
- **OTA pending-verify gate** (`ota.c`): the board won't pull a new image while
  the running one is still pending-verify (not yet mark-valid'd) — never discards
  the rollback safety net by chaining an unconfirmed image.
- **Staged canary OTA rollout** (`ota_upload.sh`, default; `--no-canary` to skip)
  + **`ota_rollback.sh`** for a fast re-serve of an archived signed build.
- **Reproducible build** (`CONFIG_APP_REPRODUCIBLE_BUILD`) + per-version ELF
  archive (local-only, `ota_upload.sh`) so a field/bench coredump is decodable.
- **Mandatory HIL gate before every field deploy**: `ota_upload.sh` runs the
  reset→AP→provision→STA pytest lifecycle and refuses to upload unless green
  (`--no-hil` for emergencies only).
- **SRE / Twelve-Factor hardening pass** (8 phases): auth on all `/debug/*` +
  enroll fragment bounds; Python daemons (`cbprom.py`, `enroll.py`) reliability +
  require an explicit MQTT broker host; alerting + SLOs as code
  (`metrics-bridge/alerts/`); config→NVS where it belonged; `RUNBOOK.md` +
  capacity/power doc.

### Changed
- **STA WiFi connects to the STRONGEST AP**, not the first one found:
  `WIFI_ALL_CHANNEL_SCAN` + `WIFI_CONNECT_AP_BY_SIGNAL` (no RSSI floor — a floor
  could reject the only usable AP). Fixes latching onto a far/weak AP at sites
  with several APs on one SSID.
- **Partition table offset unified to `0x10000` fleet-wide** in the base
  `sdkconfig.defaults` (removed the per-profile 0x8000-vs-0x10000 split that
  could OTA-brick a board whose table offset didn't match the image).

### Fixed
- **Audio relay `connect()` can no longer task_wdt the board on a flaky link**:
  `IdfTransport::connect()` is now a non-blocking connect + bounded `select()`
  (5 s) — `SO_SNDTIMEO` does not bound a blocking TCP handshake, so a lost SYN
  used to block ~75 s (past the watchdog) on the TWDT-subscribed audio task.
- **HIL deploy gate made deterministic on real hardware**: the lifecycle pins
  `ota_enabled=OFF` (and `test_ota`/`cfg_reset`/`factory_reset` restore it) so the
  bench can't self-downgrade to a stale server image mid-run; `test_ota`
  default-skips unless `CB_OTA_STAGED=1`; reboot-recovery budgets matched to the
  firmware timeouts; `pytest-rerunfailures` (`--reruns 2`) absorbs transient
  WiFi-latency spikes without masking real faults.

### Security / signing

- **Soft signed-OTA (verify-on-update)**:
  `sdkconfig.defaults.signed_soft` (`SECURE_SIGNED_APPS_NO_SECURE_BOOT` +
  `SECURE_SIGNED_ON_UPDATE`, RSA-3072) makes the running app verify the RSA-PSS
  signature of every OTA image — no eFuse burn, reversible.
- **YubiKey-gated `age` vault for the signing key** (`tools/setup_signing_vault.sh`):
  the RSA-3072 private key lives age-encrypted, a YubiKey touch unlocks it into
  tmpfs for one signing run, `espsecure` does the PSS sign in software. Custody,
  recovery, and the YubiKey-5.7 on-card-HSM successor are in `SIGNING_CUSTODY.md`.
- `tools/sign_with_yubikey.sh` rewritten to the vault flow (age-unlock → sign →
  verify → shred); replaces the dead `openssl -engine pkcs11` on-card path
  (on-card RSA-3072 PSS is infeasible on the YubiKey 5.1.2 — see SIGNING_CUSTODY).
- **OTA-reject proof on real infrastructure** (bench `ex01`, 2026-05-29): a
  wrong-key OTA image was rejected on-device (`esp_image: signature bad` →
  `New image failed verification`, board kept running); the same image signed
  with the vault key was accepted, installed to `ota_1`, and booted.
- **Hardware Secure Boot v2 burned on the field board** (`ex02`, 2026-05-30):
  RSA-3072 public-key digest in eFuse; every boot the ROM verifies the
  bootloader and the bootloader verifies the app (RSA-PSS). Recoverable config
  (`sdkconfig.defaults.secureboot_test`) — no Flash Encryption, secure-download
  mode left enabled — so a *signed* image can still be USB-flashed to recover
  (with a STABLE esptool; the IDF-bundled `esptool v5.3.dev3` can't drive
  secure-DL). Validated: signed boots, wrong-key rejected, secure-DL reflash works.
- **Fleet partition layout standardized on `PARTITION_TABLE_OFFSET=0x10000`**
  (`sdkconfig.defaults.field`): the signed Secure-Boot bootloader overflows the
  stock 32 KB head, and a single OTA image must match each board's table offset,
  so all fleet boards use 0x10000 (app slots `ota_0`/`ota_1`/`storage` unchanged).
- **Signed OTA deployed to the fleet**: both boards run the same vault-signed
  image from `ota.example.com`; field (HW Secure Boot) + bench (soft signed-OTA) each
  verify the RSA-PSS signature before booting.
- **Network watchdog** (`CHYTRA_BUDKA_NET_WATCHDOG_S`, default 600 s): self-reboot
  if MQTT stays down past the threshold, to recover a wedged network stack;
  routed through `diag_pre_boot_fail_set()` so repeated reboots ramp into
  safe-mode instead of tight-looping.
- Replaced the `tools/glitchtip.sh` wrapper with `glitchtip-cli`; fixed its
  resolve-405 (issue mutations use the org-level endpoint, not project-level).
- **UXGA stills (1600×1200, 4:3) + matched 4:3 stream (XGA 1024×768)**: raised
  the camera framesize cap to 15 and defaulted stills to q=12 so a full UXGA
  frame fits the 160 KB MQTT image buffer (which was resized to match the
  200 KB photo-queue slot cap).
- **Crash-loop safe mode**: after 5 consecutive crash-boots without a clean run,
  boot control-plane-only (skip camera/audio, keep WiFi/MQTT/OTA/HTTP) so a
  corrective OTA can still land on the unreflashable field unit.
- **Post-boot mic-death detection** + **I2C bus0 recovery** (`i2c_bus0_recover()`):
  the periodic selftest flags `mic_stalled` when the capture-frame counter stalls
  in Continuous mode; SHT41 (a required sensor) now recovers a wedged shared bus
  instead of failing until reboot.

### Changed
- **OTA mark-valid decoupled from camera/audio → gated on MQTT connectivity**:
  a dead sensor or a boot-time `xTaskCreate` OOM no longer rolls back an
  otherwise-good, recoverable image; degraded sensors surface via
  selftest→GlitchTip instead. Keeps OTA-recoverability the sole rollback gate.
- **`CONFIG_LWIP_MAX_SOCKETS` 10 → 16** — the netconn ceiling was the lone
  bottleneck behind a network-stack wedge: HTTPS(4) + redirect(3) + MQTT(1) +
  audio-relay(1) ≈ 9 baseline left no headroom for upload / OTA / GlitchTip
  bursts, so `socket()` started failing. `MAX_ACTIVE_TCP` was already 16; raised
  sockets to match.
- Migrated firmware to **ESP-IDF v6.0.1 / mbedTLS 4.0.0** (from v5.5 /
  mbedTLS 3.6.6). v6.0.1 is now the only supported toolchain.
- Reworked EC keypair generation in the TLS enrollment path onto the **PSA
  Crypto API** (`psa_generate_key` + `mbedtls_pk_copy_from_psa`) — portable
  across mbedTLS 4.0.0 and 4.1.0, no private headers, HW-backed RNG.
- `httpd.max_open_sockets` 6 → 4 (TLS 1.3 per-session memory headroom).

### Fixed
- **TLS 1.3 HTTPS handshake crash-loop on mbedTLS 4.0.0**: keeping
  `CONFIG_MBEDTLS_DYNAMIC_BUFFER` enabled left the TLS 1.3 server's input
  buffer NULL at ClientHello parse → `LoadProhibited` on every handshake.
  Disabled it; rapid-reconnect handshakes now succeed with no OOM regression.
- lwIP build break on ESP-IDF v6.0.1 (`struct dhcp` used before its forward
  declaration in `lwip_default_hooks.h`). Worked around with a project-level
  `-include lwip/dhcp.h`; upstream fix submitted as
  [espressif/esp-idf#18668](https://github.com/espressif/esp-idf/pull/18668).
- **GlitchTip event flood**: the log hook now strips the IDF `(boot-ms)` prefix
  (so identical errors GROUP instead of forking a fresh issue each) and denylists
  benign client-side TLS resets (`-0x0050`, idle `select() timeout`). A degraded
  selftest verdict now ships a direct GlitchTip event (the hook installs only
  after the 180 s mark-valid, so boot-time verdicts were previously lost).
- **"stream profile apply failed" (HTTP 500)** when opening the live stream
  during a capture — root-caused and fixed: the capture held the *sensor*
  mutex through the SD write + MQTT publish + IR-hold (multi-second on a slow
  SD), starving the stream's profile-apply. Shortened the critical section to
  sensor ops only (IR + capture + EXIF stamp → standalone heap buffer); SD /
  MQTT / cache now run OUTSIDE the mutex (each sink already thread-safe), plus
  a retry in the stream handler as a safety net.
- **Burned-in image watermark: removed** (was added then reverted). On-chip
  JPEG (OV3660, no OSD) + no HW JPEG codec on the S3 means burning pixels needs
  a full software decode→re-encode — ~3.6 s/UXGA still, measured. The capture
  metadata stays in EXIF + the MQTT event; timelapse/HA overlay downstream.
  See NOTES.md. (Drops ~64 KB of flash — the JPEG converters are unlinked.)
- On-device auth parity: the I²C diagnostic endpoints now honor basic-auth, and
  a loud boot warning + GlitchTip event fire when basic-auth is disabled by
  placeholder `HTTP_BASIC_*` creds.
- `ota_upload.sh`: the always-rebuild bug that clobbered a pre-signed binary
  (find-precedence), plus a fail-closed pre-upload signature check.
- Daemon crash-loop guards: `relay.py` wraps config load; `cbprom.py`/`enroll.py`
  use `connect_async` so a broker-down-at-startup doesn't exit before reconnect.
- **public-export leak-check hardened**: case-insensitive (an upper-case MAC was
  slipping past lower-case-only rules), `firmware/tools` excluded (held the
  YubiKey serial), plus shape-based catch-alls (private-range IPs, PEM keys,
  JWTs) so an unknown secret type also fails the build closed.

### Docs
- Added GPL-3.0 (`LICENSE`) + CC-BY-SA-4.0 (`LICENSE-docs`), `CONTRIBUTING.md`,
  `SECURITY.md`, this changelog.
- Accuracy pass on the toolchain/signing references; `SIGNING_CUSTODY.md`
  (private) is the live runbook for the now-deployed vault signing + field
  Secure Boot, incl. the recovery path and the post-OTA mark-valid gotcha.

### Known not-yet-done
- **Flash Encryption** + the full eFuse lockdown (`sdkconfig.defaults.production`:
  FE release mode, ROM-DL disable, NVS encryption) — NOT deployed. Signed OTA and
  Secure Boot v2 (key-digest only, recoverable) ARE now deployed (see Added); the
  remaining production overlay adds the unrecoverable eFuse burns and stays a
  template until there's a reason to give up field recoverability.
- Server-side companions (relay, Home Assistant, metrics) consolidation into a
  container/Helm bundle.
- Winter (sub-zero) power/thermal hardware revision.

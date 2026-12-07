# Pin map v2 — any pin, any function, power rails

**Status: design v2.2 (2026-10-31) — approved for implementation.**

History:
- v2 came out of four reviews (R1 firmware feasibility, R2 model, R3 rev4
  port, R4 garden hardware).
- v2.1 added two owner decisions: a breaking config format with a one-shot
  migration, and expander inputs plus several expanders.
- v2.2 applies review R5. The migration is simplified: old keys are never
  deleted, so no downgrade guard is needed. It also adds the garden designer's
  auto-watering rules.

All reviews are on epic #83. §13 lists every change and its source.

## 1. Why

The firmware maps functions to pins in two ways, and the newer one hardcodes
the hardware:

- **XIAO pads D0–D7** are configurable: one NVS knob per pad, `pin_dN_fn`
  (T_INT enum in `app_config.c`). The setter validates singletons and pairs,
  and refuses wake sources on non-RTC pads and analog kinds on non-ADC pads.
  Board presets write these knobs.
- **Everything behind the TCA9534** (branch `feat/rev4-port`) is fixed in
  code. On the garden board P0–P3 switch the Grove A–D supplies, P4–P6 drive
  pumps 1–3, and P7 excites the water-level sense (`soil.c`, `pump.c`). On
  rev4, P7 switches the radio socket's 5 V (`board.c`).
- **Channels are implicit or baked into knob names.** The soil port is the
  order of the `soil` slots. Knobs such as `soil_b_dry`…`soil_d_wet` and
  `pump1_thr`…`pump3_thr` assume fixed counts, and pump n is tied to port n.
- **One idea goes by several names:** radio 5 V (`radio_power`,
  `radio_sleep`, `cmd/radio`), level excitation, the Grove port supplies, and
  the `oled_pwr` pin are all "a switched supply for something".
- **Board checks stand in for configuration:** MeshCore goes through the
  SC16IS740 bridge because `board == rev4`.

The result: nothing behind the expander can be tested on the bench, and every
new board repeats the hardcoding.

## 2. Goals, non-goals, scope

Goals
- Any function on any pin the board has, whether a native pad or an
  expander pin. Whether a pin can physically do it is the operator's call,
  within the guards in §5.
- No fixed counts in the model.
- One concept for switched supplies.
- The bench can exercise every function: map `pump.1 → d0` and put an LED on
  it.
- **A clean configuration format now, not compatibility layers forever.**
  The owner decided (2026-10-31) to break the pin and knob format once, while
  the fleet is 5 boards that are all reachable. The upgrade is automatic: a
  one-shot migration converts the old keys on the first boot and goes away a
  release later (§8). A field board needs no manual reconfiguration, but its
  NVS is rewritten.

Non-goals
- A rule engine. The only couplings are "same channel number" (§4.3) and
  "this pin's supply" (§6.3).
- Live remapping. A pin change applies at the next reboot, as today.
- Waking hibernate from an expander input. It is possible later via ext0 on
  the expander's ~INT pad, but EXT1 can't mix polarities with the PIR (R1).

Scope on expander slots (v2.1, owner 2026-10-31):
- **Outputs:** `pump`, `power`, `capture_led`.
- **Digital inputs:** `reed`, `button`, `pir`, and `level` read as a
  digital float switch.
- **Refused**, because an expander physically can't do them: buses, PWM
  (`ir_led`, `buzzer`, `pcm`), ADC (`soil`, analog `level`), `sonar`, `irq`.

Several expanders, of different types, are part of the model (§3.1).
Porting reed, pir and button onto the pin API is in scope, because they may
now sit on an expander. ir_led, buzzer and pcm keep their native-only code.

## 3. Pins

### 3.1 Namespace

| Slot | Where | Notes |
| ---- | ----- | ----- |
| `d0`…`d7` | XIAO pads, GPIO 1–6, 43, 44 | `pin_d0_fn`…`pin_d7_fn` exist today |
| `d8`…`d10` | XIAO pads, GPIO 7, 8, 9 | new; **refused while `sd_enabled` is on** (Sense microSD), free on a non-Sense XIAO |
| `x10`…`x17`, `x20`…`x27`, … up to `x47` | pins 0–7 of expander 1–4 | new; exist only for configured expanders |

**Expanders are configured, never guessed.** Per expander K (1–4):
- `xpK_type`: `none` (default), `tca9534`, `pcf8574` or `pcf8574a`;
- `xpK_addr`: the I²C address on bus0. TCA9534 and PCF8574 use 0x20–0x27;
  PCF8574A uses 0x38–0x3F, where the setter refuses 0x3C, the OLED;
- `xpK_irq` (bool, default off): the expander's open-drain ~INT is wired to
  the board's shared `irq` pad, the one slot mapped as `irq`. There is only
  one such pad, so this is a yes/no, not a slot name (R5).

**`sd_enabled`** (new bool knob, default on) is what "SD enabled" means. When
it is off, `sd_storage` doesn't mount, and d8–d10 become free slots. Today
nothing gates the SD mount; `pin_is_hardware_reserved()` just lists the SD
pins (R5). Note the comments at `config.h:110–111` swap D9 and D10: CMD is
GPIO9 = D10.

A board without expanders (`xp1_type = none`, every classic board) never
touches the expander addresses. Presets set these knobs. In this document
the slot `x17` means expander 1, pin 7 (TCA P7).

### 3.2 Providers

```c
esp_err_t pin_out(pin_t p, bool on);   // applies the slot's polarity (§3.4)
int       pin_in(pin_t p);              // native: the pad; expander: the cached byte, no bus traffic
esp_err_t pin_on_change(pin_t p, pin_cb_t cb, void *arg); // see below
int       pin_adc_mv(pin_t p);          // native ADC pads only
esp_err_t pin_pwm(pin_t p, uint32_t hz, uint8_t duty_pct); // native only
```

Providers: `gpio`, `tca9534` and `pcf8574`. The `pcf8574` provider also
covers the A variant, and has these rules:
- It is quasi-bidirectional: there is no direction register, and an input is
  a pin written high. Every port write keeps the input bits at 1.
- Outputs power up high on a weak pull-up.
- **A port write also clears ~INT**, so the provider reads the inputs right
  after every write, or it would lose an edge.
- The readback in §3.5 rule 3 is masked to the output bits.

**`pin_in` on an expander never touches the bus.** It returns the input byte
that the last interrupt read or poll cached. PIR samples every 20 ms and reed
runs its own loop. With a direct read per call, several reads every 20 ms
would land on bus0, which has a history of read storms, an OLED flush that
holds it ~90 ms, and 50 ms driver timeouts (R5).

**A wrong `xpK_type` must not drive anything.** The TCA9534 protocol writes
register-pointer bytes, and a PCF8574 latches those as output data (0x02 = 7
pins low, which turns relays on). So:
- the provider first probes read-only;
- it writes only when the readback matches the configured type;
- otherwise it marks the expander `type-mismatch` in `state/pins`.

**TCA9534 inputs have no internal pull-ups.** A reed or button on a TCA pin
needs an external pull-up; the setter warns about it. The PIR float self-test
(`pir.c`) cannot run on an expander pin and is skipped there.

**Input changes on an expander:**
- With `xpK_irq` on, an edge on the `irq` pad triggers one read of the input
  port of every expander that has `xpK_irq` on. That read refreshes the cache
  and clears ~INT. The BQ25798 and the SC16IS740 share the same pad on rev4.
- Without `xpK_irq`, the input port is polled every `xp_poll_ms` (default
  50 ms). In sleepy profiles the period stretches to 500 ms, as PIR already
  does. Polling runs only while at least one input is mapped on that
  expander. Each poll reads 1 byte, under 1 % of bus0 at 100 kHz.
- Debounce stays in the consuming module (reed, pir and button already
  sample-confirm), whether it gets its samples from an interrupt or a poll.

Native edge handling of the shared `irq` line (edge-triggered, then poll
until high, because the BQ25798 INT is a 256 µs pulse) stays with the native
provider, as `board.c` does today.

### 3.3 Traits

Traits are computed from the GPIO number, never configured:

| Trait | Native pads | Expander |
| ----- | ----------- | -------- |
| `pwm` | yes | no |
| `adc` | ADC1 = GPIO 1–10 (d0–d5, d8–d10) | no |
| `wake` | RTC = GPIO 0–21 (d0–d5, d8–d10) | no |
| `in` | yes | yes (interrupt or poll, §3.2) |

### 3.4 Polarity

Each slot has one knob: `pin_<slot>_inv` (bool, default off = active-high).
Every output on rev4 and on the garden board is active-high. On rev4, P7
drives an AO3400A gate with a 100 k pull-up, so driving it high and releasing
it are electrically the same (R1, R4). `inv` exists for relay modules that
switch on a low input. Open-drain modes are not part of v2.

### 3.5 Output safety — the rules the pin layer owns

An expander runs from the XIAO's 3V3, not from the ESP, so **its latches
survive the ESP's deep sleep and resets.** That is useful (a rail can stay up
while the ESP sleeps) and dangerous (a pump keeps running). The following
rules apply to every `pump` and `power` output, native or expander:

1. **Boot.** Every `pump.N` is driven off as soon as NVS, `app_config` and
   bus0 are up, before camera, SD or any other module starts. On a cold boot every
   `power.N` is set per its mode. On a `ESP_RST_DEEPSLEEP` wake, rails are
   left as latched, and `awake` rails follow only once the board is in a
   non-hibernate profile. Otherwise each hibernate wake would power-cycle the
   radio.
2. **Expander absent or not answering** (each configured expander on its
   own).
   - Keep retrying the safe-state write with backoff until it ACKs. Never
     give up, because a pump latched on by the previous run would stay on.
   - The retry runs in a **background task**, not in `app_main`. A missing
     expander must not block MQTT, and with it mark-valid (R5).
   - Meanwhile only the functions report unavailable.
   - "Absent" means **3 failures in a row**. A single timed-out poll on a
     busy bus is not absence and must not trip any safety action.
3. **Expander-only reset.** A SYS dip can reset an expander alone. On the
   10 s sensor tick, read back the TCA9534's OUT and CONFIG registers, or the
   PCF8574's pin levels, and re-apply on mismatch with a log line. The BQ25798 driver already self-heals the same way.
4. **Deep-sleep entry and restart** (`cb_ds.c` and an
   `esp_register_shutdown_handler`): all pumps off, all `demand` rails off.
   `on` and `lowbat` rails stay on. Native pads need `gpio_hold` for that;
   if a hold is impossible, the setter warns.
5. **Released state.** This is the state of an output before the firmware
   first writes it, or after an expander-only reset.
   - On a TCA9534 or a native pad it is a board fact: the board's pull-ups
     and pull-downs decide it. A board preset declares it per slot in a code
     table, not as a knob. On garden every TCA output is released = off; on
     rev4 P7 is released = on, which is fine for a radio rail.
   - On a PCF8574 it is a fact of the chip: every pin powers up high.
   - The validator **refuses** a `pump.N` on a slot whose released state is
     "on" for its polarity. So on a PCF8574 a pump is accepted only with
     `inv` (active-low), which is how PCF relay boards are wired anyway. For
     a `power.N` in that situation it only warns.
6. **GPIO43/44 (d6/d7)** glitch at boot because they are UART0. The setter
   warns when `pump` or `power` is mapped there.
7. **Unmapped TCA9534 pins are parked LOW** (#226). The TCA9534 has no
   pull-ups, so an input with nothing on it floats: leakage, and ~INT
   chatter. On every TCA9534 the map uses, a pin with no function is an
   **output driven LOW** (`state/pins` xp `park`, readable on `/debug/pins`).
   A PCF8574 is left alone: its quasi-high is a weak pull-up already, and an
   expander with nothing mapped is never written. **Consequence for wiring:**
   a device that *drives* an expander pin (a sensor output, another board's
   TX) must be mapped as an input kind (`reed.N`, `level.N`, …) **before** it
   is connected. Otherwise the TCA's LOW output fights it.

(#88 fixed points 1, 2 and 4 for today's garden code on `feat/rev4-port`.)

## 4. Functions

### 4.1 Kinds

| Kind | Dir | Wants | Repeats | Notes |
| ---- | --- | ----- | ------- | ----- |
| `reed`, `pir` | in | wake | **yes** | multi-instance today (`app_config_pins_for`, R5) |
| `button` | in | wake | no | |
| `irq` | in | native | no | shared open-drain, edge + poll |
| `ir_led`, `buzzer`, `pcm` | out | pwm (native) | no | |
| `capture_led` | out | — | no | |
| `i2c0_*`, `i2c1_*`, `uart_*`, `mc_tx` | bus | native | pairs | as today |
| `sonar` | in/out | native | no | |
| `soil` | in | adc | **yes** | |
| `level` | in | adc preferred | **yes** | digital (float switch) without adc, with a warning |
| `pump` | out | — | **yes** | max-run cap, auto-watering, `pump_max_on` |
| `power` | out | — | **yes** | switched supply (§6) |
| `chg_ce` | out | expander | no | rev4.4 charger gate: TCA P6 → Q6 → BQ /CE, HIGH = charging allowed (#182, `ce_policy.h`). Starts LOW every boot, driven by `bq25798.c` with EN_CHG, kept through hibernate/safe-off. Refused on a native pad and where released = ON |

Wake on a native pad without RTC is refused, as today; wake on an expander
pin only warns (§5).

`oled_pwr` becomes a `power` rail plus the `oled_pwr` binding (§8).

### 4.2 The pin knob and channels

Each slot has **one text knob, `pin_<slot>`**, whose value is the function:
`none`, `ir_led`, `soil.1`, `pump.2`, `power.5`. A repeatable kind carries
its channel after a dot. A bare `soil` means `soil.1`, and channels run from
1 to 8. A non-repeatable kind takes no channel; `ir_led.2` is refused.

Two knobs per slot stay, because they are independent of the function:
`pin_<slot>_inv` (§3.4) and `pin_<slot>_pwr` (§6.3).

Because the value is text, NVS no longer holds enum ordinals, so the kinds
table can be reordered and dead kinds deleted. The function and channel live
in one value, so one write changes both and no write-order problem exists
inside a slot. The `(kind, ch)` pair must be unique across the map; that is
checked at map level (§5), because swapping two slots takes two writes.

This needs a text knob type in `app_config`, which today has only int, float
and bool. `T_STR`:
- is stored as an NVS string and set over MQTT `cmd/cfg/<key>` with a text
  payload;
- goes into the #77 metadata as type `text`;
- has its values in a **separate string pool**, only for T_STR entries.
  Growing the 4-byte `cfg_val_t` union to 16 B would cost ~4 KB of internal
  RAM across ~270 entries (R5);
- is **stored canonical**: a bare `soil` is stored as `soil.1`, so the
  "unchanged" and duplicate checks compare like with like.

### 4.3 Coupling by channel number

There is exactly one implicit rule: **the same channel number belongs
together.**
- `soil.N` drives `pump.N`'s auto-watering.
- `level.N` guards `pump.N`. A pump without its own `level.N` falls back to
  `level.1`. With no level mapped the pump is unguarded and the board warns.
  The garden board, with one bucket and `level.1`, guards all three pumps.

`state/pins` shows the resolved links. Renumbering a probe moves its
calibration and HA entities with it.

### 4.4 Per-channel settings

Settings shared by a kind stay single knobs: `pump_max_s`, `pump_dose_s`,
`pump_gap_min`, `soil_poll_s`, and `pump_max_on` (default 1; the garden's
input diode is sized for one pump; above the default it warns rather than
refuses).

Per-channel knobs carry the channel in the key:
- `pumpN_on` / `pumpN_off`: watering starts below `on` % and stops at `off`
  %, which is hysteresis. 0 = no automation for that pump;
- `soilN_dry` and `soilN_wet` for **every** channel, channel 1 included.
  Today's `soil_dry_mv` / `soil_wet_mv` become `soil1_dry` / `soil1_wet` in
  the migration (§8).
- `soilN_5v` (bool): the garden port's 5 V divider jumper (×13/23), which
  the firmware cannot see (R4),
- `pwrN_mode`.

**Auto-watering safety** (garden designer, #86; already in today's code on
`feat/rev4-port`, 1031a69):
- **0 V never means "dry".** An unplugged Grove port reads 0 V through its
  1 M pull-down, and a bone-dry fork reads ~0 V too. Below `soil_min_mv`
  (default 50) a port is "no reading", and it never waters.
- **No automation for a port until its dry *and* wet calibration have been
  written by the operator.** The key must exist in NVS; defaults don't count.
- The lockout stays: three doses without the moisture rising lock that pump
  until `cmd/pump {"unlock":N}`.

**Channel caps** are per kind, as a table constant: `soil`, `level`, `pump`,
`reed` and `pir` get 4; `power` gets 8. That covers every board so far, and
raising a cap is one constant. Keys are pre-declared up to the cap. That
costs flash ~4–6 KB and nothing in NVS, because defaults aren't stored. The
RAM cost is set by the T_STR pool and the existing union, not by these
ints.

**Only knobs for mapped channels are published.** This is new work: the
discovery, meta (#77) and state loops are gated on "mapped". Unmapping a
channel publishes empty retained payloads, and the bench's stale rev4 keys go
on the REMOVED list. Without the gating, ~175 knobs would mean ~525 QoS0
publishes on every connect, including every hibernate wake on the field's
weak link.

### 4.5 Interface list — as implemented (#86)

- **Knobs:** `soil1..4_dry`, `soil1..4_wet` (0–6000 mV, the probe's own mV),
  `soil1..4_5v` (bool), `soil_min_mv` (50), `pump1..4_on`, `pump1..4_off`
  (%, `on` = 0 → no automation; `off` ≤ `on` acts as `on` + 1),
  `pump_max_on` (1–4, default 1; the pump task stays one-at-a-time, the
  knob feeds the map warning). Shared: `soil_poll_s`, `pump_max_s`,
  `pump_dose_s`, `pump_gap_min`, `level_enabled`, `level_thr_mv` (one
  threshold for every level channel).
- **Live only while mapped:** `soilN_*` while some slot is `soil.N`,
  `pumpN_on/off` while some slot is `pump.N` (same gate as `pwrN_mode`).
- **Migration:** `soil_dry_mv` / `soil_wet_mv` → `soil1_dry` / `soil1_wet`,
  once, only while the new key is absent; the old keys stay in NVS.
- **Removed** (discovery + state + meta cleared): `soil_dry_mv`,
  `soil_wet_mv`, `soil_b..d_dry/wet`, `pump1..3_thr`.
- **Channels:** soil index = N−1, fixed (an unmapped `soil.1` no longer
  shifts `soil.2`). Topics: `soil.1` on `state/soil_mv` / `soil_moist`,
  `soil.2–4` with `_b` / `_c` / `_d`; `level.1` on `state/water`, `level.N`
  on `state/waterN`; `state/pumpN`, `state/pumpN_lock` for mapped pumps.
  HA entities of unmapped soil/pump channels are cleared.
- **Pure logic:** `water_model.c` (moisture %, ×23/13 for a 5 V port,
  the auto-watering decision), host test `test_water_model`.

## 5. Validation

**At set time (per pin), the setter keeps today's semantics:**
- **refuse**:
  - wake kinds (`reed`, `pir`, `button`) on **native** non-RTC pads, as
    today: the same board has RTC pads to use instead;
  - `soil` and other ADC kinds without ADC;
  - buses, PWM, ADC, `sonar` and `irq` on expander slots (§2);
  - d8–d10 while SD is enabled;
  - a pump on a slot whose released state is "on" (§3.5 rule 5);
  - a slot on an expander that isn't configured, an `xpK_addr` outside its
    type's range or on a known device (0x3C OLED), and two expanders on the
    same address;
- **warn**:
  - `reed`, `pir` or `button` on an expander: it works while awake but won't
    wake hibernate;
  - an expander input without `xpK_irq`: polled, so it reacts with up to
    `xp_poll_ms` delay;
  - `reed` or `button` on a TCA9534 pin: it needs an external pull-up;
  - `level` without ADC (read as digital),
  - pump/power on d6/d7,
  - native `on` rails without hold.

**At boot (the whole map):**
- duplicate `(kind, ch)`: the first slot wins and the rest are marked
  unavailable;
- broken pairs: warn, as today;
- dangling `pin_<slot>_pwr` to an unmapped rail: warn;
- `pump_max_on` exceeded: warn.

Everything lands in `state/pins`. Duplicates are only warned about at set
time and resolved at boot, so swapping `soil.1` and `soil.2` between two pads
(two writes) never gets refused halfway. Within one slot nothing depends on
order, because function and channel are a single value. No `cmd/pins` is
needed.

The setter also refuses a value it can't parse: an unknown kind, a channel
outside 1–8, or a channel on a non-repeatable kind.

## 6. Power rails

### 6.1 What a rail is

`power.N` is a switched supply on any output pin. It does not know what it
feeds. It replaces:
- `radio_power`, `radio_sleep` and `cmd/radio`,
- the level excitation timing in `pump.c`,
- the garden's Grove port supplies,
- the `oled_pwr` pin function.

### 6.2 Mode per rail: `pwrN_mode`

| Mode | Behaviour |
| ---- | --------- |
| `on` | always on, also through hibernate |
| `awake` | on in non-hibernate profiles, off in hibernate |
| `lowbat` | like `on`, but off in the low-battery cut-off (needs a battery monitor, see §12) |
| `demand` | off unless a consumer holds it; the consumer's code knows its settle time |
| `off` | never on |

`cmd/power {"ch":N,"op":"on|off|cycle"}` overrides the mode until the next
mode change or reboot. `cycle` turns the rail off, waits, and then returns it
to its mode.

### 6.3 Binding — on the pin

A garden Grove port is a fixed pair: a supply rail plus a signal pad (R4).
So the binding lives **on the consumer's pin slot**:

- `pin_<slot>_pwr = N` (0 = not switched): whatever is mapped on this slot
  is powered by rail N. It is one knob per slot, whatever the kind, so it
  doesn't grow per kind × channel (R2), needs no new list-type knob (R1), and
  matches the hardware.
- Consumers without a pin slot get a single knob each: `mc_pwr` (MeshCore,
  when it goes through the bridge) and `oled_pwr` (OLED on I²C).

The HA and manager label of a rail is derived from what it feeds, for
example "power 1 — soil 1". No naming knob.

### 6.4 Consumer API and hooks

`power_acquire(ch)` / `power_release(ch)`: refcounted. They drive `demand`
rails and are a no-op for the other modes.

Hooks are code, not config. They have explicit phases:
- `pre_off`: the radio asserts the UART break so TX doesn't back-power the
  nRF.
- `post_on`: the radio waits 50 ms and then clears the break.
- `init(state)`: **run once at the consumer's init with the rail's current
  state.** A reset is not a switch, so after a wake with the radio rail off
  the bridge must re-assert the break before anything else (R3; fixed for
  today's code in 59e103b).

### 6.5 Interface list — as implemented (#85)

The single source for the pre-1.0 config-freeze review. The owner OK'd these
names on 2026-10-31; a rename stays cheap until the freeze.

**Knobs**

| Key | Type / values | Default | Notes |
| --- | --- | --- | --- |
| `pwr1_mode` … `pwr8_mode` | select: `on`, `awake`, `lowbat`, `demand`, `off` | `demand` | live; published only while some slot carries `power.N`; a write clears a `cmd/power` override |
| `pin_<slot>_pwr` | int 0–8 | 0 | the rail feeding whatever is mapped on the slot (soil probe, level probe, …); 0 = not switched |
| `oled_pwr` | int 0–8 | 0 | rail gating the OLED's VCC; held while the panel is lit |
| `mc_pwr` | int 0–8 | 0 | rail feeding the MeshCore radio; its hooks hold the bridge TX in break while off. Also enables the SC16IS740 probe (§7) |

**Topics**

- `cmd/power` ← `{"ch":N,"op":"on"|"off"|"cycle"}`. on/off override the mode
  until the next `pwrN_mode` write or a reboot; `cycle` = off, 2 s, back to
  the mode (clears an override). An unmapped channel is refused.
- `state/power` (retained) → `{"rails":[{"ch","s","mode","on","lvl","refs","ovr"}]}`
  for mapped rails only: slot name, mode label, logical state, the pad read
  back on a native rail (−1 on an expander), consumer holds, override
  (`none`/`on`/`off`). Published at once on a mode change or `cmd/power`,
  and on the 10 s tick after holder-driven changes (a demand rail toggles on
  every reading; consumer tasks have small stacks).
- HA: one `switch` per mapped rail (`power<N>`), named "Power N — <what it
  feeds>" (from `pin_<slot>_pwr`, `oled_pwr`, `mc_pwr`); cleared when unmapped.

**Removed** (rev4 port, replaced, not migrated — §8.9): `radio_power`,
`cmd/radio`. The REMOVED list clears their discovery, state and meta.

**Decisions beyond §6.2** (flagged for the freeze review):
- A `demand` rail is never held into a hibernate: consumers don't run while
  the ESP sleeps, and a forgotten hold must not drain the cell overnight.
- `lowbat` without a battery monitor (classic boards) acts as `on`, with one
  warning at boot (§12.3).
- Restart and panic write nothing to a rail; the next boot sets each rail to
  its mode's level directly (no off-then-on). Pumps are the outputs the
  shutdown handler stops. The per-path table is in `power.h`.

## 7. MeshCore transport without a board check

- If a pad is mapped to `mc_tx`, MeshCore uses the native UART.
- If no pad is mapped and the SC16IS740 answers at 0x48, it uses the bridge.
  0x48 is probed **only when `mc_pwr` ≠ 0 or an expander is configured**:
  ADS1115 / LM75 / INA226 can sit at 0x48 on a classic board, and the
  bridge probe writes registers (R3 follow-up).
- Otherwise the link is off.

`board` disappears from `mc_link.c`.

## 8. Interfaces, compatibility, presets

**Interfaces**
- `state/pins` (retained):
  - `"v": 2` (the format version) and `"migrated": true|false`;
  - per slot: the function, `inv`, `pwr`, whether the provider is present,
    the released state, warnings and resolved links.
- `state/power` (retained): per rail, on/off, mode, override and consumers.
- HA gets one switch per mapped `power.N` and buttons per mapped `pump.N`.
  The `pin_<slot>` knobs appear in HA as `text` entities with a pattern;
  the manager and the board's `/config` render each one as a kind dropdown
  plus a channel field (see §12 Q5).
- The manager (#82) shows one row per slot and generic pump and rail
  controls, with no knowledge of board types.

**Breaking change, one-shot migration (simplified in v2.2, R5)**

The pin and knob format breaks once, on purpose. The new image reads only the
new keys. A migration fills them from the old ones, and a later release
deletes the migration.

1. **The old keys are never deleted** by this firmware, only by the later
   release that drops the migration. As a result:
   - **Rollback is safe by construction.** An older image, whether the
     bootloader rolled back or `ota_rollback.sh` was used, finds its own keys,
     valid if stale.
   - **No downgrade guard and no mark-valid hook** are needed (the v2.1 plan
     had both).
2. **Trigger.** It runs on every boot where `pinmap_src` (a hash of the old
   map) is missing or differs from the old keys as they are now. So if a
   rolled-back image edited the old keys, the next v2 boot migrates again
   from them, and the stale new keys don't win.
3. **The source is the *effective* old map:** for each of d0–d7, the stored
   value, or else the frozen old default **for this build** (bench and
   release defaults differ, `#if CONFIG_CHYTRA_BUDKA_DEBUG_ENDPOINTS` in
   `app_config.c`). A board running all-default pins has no `pin_dN_fn` keys
   at all and must still migrate.
4. **Convert.** The migration copies values verbatim, without the set-time
   refusals: legacy NVS can hold a wake source on a non-RTC pad, and the boot
   audit only warns about that. It carries a frozen ordinal table: main 0–17,
   plus `irq` = 18 and `level` = 19 from the rev4 branch.
   - `pin_dN_fn` (int) → `pin_dN` (text). The slot order of the old `soil`,
     `reed` and `pir` slots gives their channels, as the order does today.
   - `soil_dry_mv` / `soil_wet_mv` → `soil1_dry` / `soil1_wet`.
   - An `oled_pwr` pin function becomes `power.K`, where K is the first free
     channel, with `pwrK_mode = demand` and `oled_pwr = K`.
   - It writes the new keys, then `pinmap_src`.
5. **NVS full.** If a write fails, the converted map is kept in RAM for this
   boot and logged. The board never falls back to default pins.
6. **Markers stay internal:** `pinmap_v` and `pinmap_src` are plain NVS keys,
   outside the knob SCHEMA, so they are never published as knobs.
7. **Cleanup outside the firmware.** These consumers all read the old keys,
   and they change in the same delivery:
   - The **manager**'s `DANGER_CFG_RE` (`api/devices.py:402`, today
     `^(pin_d\d+_fn|uart_baud|board)$`) must match `pin_*`, `xp\d+_*` and
     `sd_enabled`, or the field board loses its confirm gate. **This is a
     safety regression if missed.**
   - **HA:** `ha/chytra-budka-strategy.js:534–541` hardcodes
     `pin_dN_function_gpioX`, so update it.
   - HIL `test_audio.py` and `test_persistence.py`, `server/scripts/fake-device.py`,
     manager tests, and the i18n strings that name `pin_d?_fn`.
   - The old knobs go on the REMOVED list (discovery), and their retained
     `state/cfg/<old>` and `meta/cfg/<old>` topics get empty payloads. The
     REMOVED list clears only discovery, and the manager would keep phantom
     rows.
8. **Removing the migration.** Once every board reports `"migrated": true`
   in `state/pins`, a later release deletes the migration, the frozen
   ordinal table and the old keys. Track it in an issue labelled
   `waits-for-release`.
9. **Unchanged:** everything rev4- and garden-specific (`radio_power`,
   `radio_sleep`, `cmd/radio`, `pump1_thr`…, `soil_b_*`…, hardcoded P0–P7)
   exists only on `feat/rev4-port` and is **replaced, not migrated**. The
   bench is factory-reset by every HIL run anyway.

The manager reads the new knobs through the #77 metadata. Its config editor
gains the `text` type and the pin-row rendering (#82).

**Presets** write the pin map, `inv`, the pin supplies, the rail modes and
the released-state table:
- **rev4:**
  - pads: d0 reed, d1 pir, d2 ir_led, d3 buzzer, d4 button, d5 irq, d6/d7
    i2c0;
  - `xp1_type = tca9534`, `xp1_addr = 0x20`, `xp1_irq = off` (JP4 is open
    by default; with JP4 bridged it is on, on the shared `irq` pad d5);
  - `x17 = power.1`, `pwr1_mode = lowbat`, `mc_pwr = 1`;
  - x10–x16 are free (EXT GP0–GP6), now usable as outputs or inputs.
- **garden:**
  - d0/d1/d2/d5 = `soil.1–4` with `pin_d0/d1/d2/d5_pwr = 1–4`;
  - d3 button;
  - d4 = `level.1` with `pin_d4_pwr = 5`;
  - d6/d7 i2c0;
  - `xp1_type = tca9534`, `xp1_addr = 0x20`, `xp1_irq = off` (with the
    optional JP4 bridged: map `d9` as `irq` and set it on);
  - x10–x13 = `power.1–4` (demand);
  - x14–x16 = `pump.1–3`;
  - x17 = `power.5` (demand);
  - d10 = `power.6` (`on`): the LED enable (AO3400A in the common cathode of
    the pump and EXT PWR LEDs, 100 k pull-up, released = LEDs on). Dark at
    night = `cmd/power` off from an HA automation; no new kind, no new mode.
    Refused while SD is on (d10 = SD MOSI on a Sense), like every d8–d10
    slot.

## 9. Delivery

1. Pin layer:
   - the `T_STR` knob type;
   - the `pin_<slot>` text knobs and the one-shot migration (§8), with old
     keys kept;
   - `sd_enabled`;
   - the consumers outside the firmware (§8.7): the manager danger regex,
     the HA strategy, HIL, fake-device and i18n;
   - the ~15 callers of `app_config_pin_for_first()`, including `cb_ds.c`:
     an expander slot returns −1 ("not native"), and the port is scoped per
     caller;
   - slots d8–d10 and `xK0`–`xK7`; the `xpK_*` knobs; providers `gpio`,
     `tca9534` and `pcf8574`; traits; `inv`;
   - expander inputs: interrupt via `xpK_irq` or polling into a cache; reed,
     pir and button ported onto `pin_in`/`pin_on_change`; a read-only type
     probe;
   - the safety rules in §3.5;
   - map-level validation, `state/pins`;
   - mapped-only publishing;
   - native unit tests for the validator.
2. Power rails:
   - `power.N`, modes, `cmd/power`;
   - pin and consumer binding;
   - hooks with phases;
   - port the radio, level excitation and Grove supplies;
   - `state/power`.
3. Channels for `soil`, `level` and `pump`; per-channel knobs; presets
   rewritten; MeshCore transport selection; delete the hardcoded paths.
4. Manager (#82): per-slot rows, generic pump and rail controls.
5. Bench HIL: `pump.1 → d0` with an LED, and `power.1 → d1` in `demand`
   mode feeding a soil probe on `d2` (`pin_d2_pwr = 1`). **Add a TCA9534 or
   PCF8574 module on the bench's bus0** (a few crowns) so HIL covers the
   expander path on every run: outputs, an input by interrupt and by
   polling, the safe state after a forced expander reset, and the PCF
   released-high refusal. rev4/garden silicon is verified in #57.

This work lands with the rev4 line (#57). It is not a release blocker until
it starts; from then on it ships as one release.

## 10. Phase-1 checklist from the reviews

The first PR must show each of these:
- pumps off in boot, sleep entry and the shutdown handler, on native **and**
  expander slots;
- the expander safe-state write retried until ACK;
- OUT/CONFIG readback on the 10 s tick;
- no rail changes on a deep-sleep wake;
- RTC guard still refuses, pair check still warns;
- validation independent of write order (a test swaps two channels);
- migration tests, natively, from NVS images:
  1. the field board's keys, and a board with **no** `pin_dN_fn` keys (all
     defaults), for both the bench and the release build: convert;
  2. edit an old key (as a rolled-back image would), boot v2 again, and
     confirm it migrates again;
  3. a map with a wake source on a non-RTC pad migrates verbatim;
  4. the old keys are still present afterwards;
- the manager's danger gate still matches every pin and expander knob;
- `pin_in` on an expander slot causes no I²C transaction;
- a wrong `xpK_type` writes nothing to the chip;
- a missing expander does not delay MQTT connect;
- only mapped knobs published, with empty retained payloads on unmap;
- classic boards (`xp1_type = none`) never touch an expander address;
- an expander input works both through `xpK_irq` and through polling;
- a pump on a PCF8574 slot without `inv` is refused.

## 11. Rejected alternatives

- **Keeping the old format compatible** (v2: append-only int enum, a
  `_fn` + `_ch` pair of knobs, `soil_dry_mv` as channel 1, an `oled_pwr`
  alias, `cmd/pins` for atomic writes). The owner chose to break it once
  while the fleet is small, instead of carrying the layers forever.
- **Deleting old keys after mark-valid + downgrade guard** (v2.1). It has a
  rollback hole (R5), needs a hook into mark-valid and blocks
  `ota_rollback.sh`. Never deleting the old keys until the migration is
  removed is simpler and safe.
- **Function-centric config** (`fn_pump1 = x17`). It has no natural place for
  polarity or supply, and today's validation and #77 metadata are
  pin-centric.
- **Capability matrix.** Three computed traits and a wanted-traits column
  replace it.
- **Per-device power knobs** (today's `radio_power`): each new peripheral
  would add a knob and a command.
- **Binding on the consumer kind** (`soilN_pwr`, v1). It grows per kind ×
  channel.
- **Binding on the rail** (`pwrN_feeds`, R2): it needs a list-type knob that
  `app_config` doesn't have.
- **Four drive modes** (`high/low/od_high/od_low`, R2/R3). No existing board
  needs more than active-high. `inv` covers relay modules, and the board
  preset's released-state table covers the safety concern R3 raised.
- **One `level` for all pumps** (R1/R4) vs **`level.N` only** (R2/R3):
  `level.N` with a fallback to `level.1` covers both at no cost.
- **Pumps as plain rails.** A pump needs a hard max-run cap, `pump_max_on`
  and the watering lockout.

## 12. Open questions (smaller, for implementation)

1. ~~Garden D10 night-mode LEDs~~ — **decided** (R4 follow-up): an ordinary
   rail, `d10 = power.6`; see the garden preset in §8.
2. ~~Expander inputs~~: **in scope in v2.1** (§2, §3.2). ~INT wiring is
   `xpK_irq` (bool); the presets leave it off (JP4 open on both boards).
3. **`lowbat` on boards without a battery monitor** (classic): treat it as
   `on`, and warn.
4. ~~A second expander~~: **in scope in v2.1**, up to four, of mixed types
   (§3.1).
5. **HA representation of `pin_<slot>`**: a `text` entity with a pattern, or
   a `select` whose options list every valid value for that slot. The
   options count grows with kinds × channels (~50), and so does the
   discovery payload. Recommended: `text`, with the rich editor in the
   manager and `/config`.
6. **Waking hibernate from an expander input** (not in v2.2): ext0 on the
   `irq` pad would do it. Decide when a board needs it.

## 13. What changed from v1

| v1 | v2 | Source |
| -- | -- | ------ |
| garden pumps on x0–x2 | pumps x4–x6, Grove supplies x0–x3, level x7 | R1, R2, R4 (verified in `pump.c`) |
| no pump-off on sleep/restart, expander absent = give up | §3.5 rules 1–4 (bug filed and fixed: #88) | R1, R3 |
| rails set on every boot | on a deep-sleep wake rails stay as latched | R1 |
| drive modes normal/inverted/od | `inv` only, plus a released-state table per board | R1, R4 (R2/R3 wanted 4 modes, see §11) |
| D8–D10 not slots | slots, refused while SD is enabled | R2, R4 |
| `level` needs ADC | digital fallback with a warning | R2, R4 |
| §5 "warn" for wake kinds, "refuse" broken pairs | today's semantics kept (refuse / warn) | R1 |
| per-write duplicate checks | map-level at boot + `cmd/pins` | R1, R2 |
| consumer-kind binding `soilN_pwr` | pin binding `pin_<slot>_pwr` + `mc_pwr`, `oled_pwr` | R2, R4 |
| `pwrN_warm_ms` | the consumer knows its settle time | R2 |
| hooks on change only | phases `pre_off`/`post_on`/`init` | R1, R3 |
| — | expander readback self-heal, `pump_max_on`, `soilN_5v`, MeshCore transport selection | R3, R4 |
| §12 Q1 open | garden D10 LED enable = `power.6`, night via `cmd/power` | R4 follow-up |
| bridge probed on every board | 0x48 probed only with `mc_pwr` ≠ 0 or the expander present | R3 follow-up |
| "only published while mapped" assumed | explicit new work + unpublish | R1 |
| expander inputs allowed | v2 = expander outputs only | R1 |
| **v2 → v2.1** | | |
| int enum `pin_dN_fn` + `pin_<slot>_ch`, append-only | one text knob `pin_<slot>` = `kind[.N]`; new `T_STR` type | owner: break now |
| `soil_dry_mv` kept as channel 1 | `soilN_dry/wet` for every channel | owner |
| `oled_pwr` alias kept | migrated once to `power.K` + `oled_pwr = K` | owner |
| `cmd/pins` for atomic writes | not needed: function + channel are one value | consequence |
| "field boards need no NVS write" | one-shot migration; old keys deleted after mark-valid; downgrade guard | owner |
| one TCA9534 at 0x20, slots `x0`–`x7`, probed when an x-slot is mapped | up to 4 configured expanders (`xpK_type/addr/irq`), slots `xK0`–`xK7`, providers tca9534 + pcf8574 | owner: why not now |
| expander = outputs only | + digital inputs (reed, pir, button, level) by interrupt or polling; no hibernate wake | owner |
| released-on pump = warning | refused (PCF8574 powers up high → pump only with `inv`) | consequence |
| **v2.1 → v2.2** | | |
| reed/pir non-repeatable | `reed.N`, `pir.N` (multi-instance today) | R5 |
| migrate stored keys; delete after mark-valid; downgrade guard | migrate the *effective* map (build defaults); old keys never deleted; re-migrate when the old map changes; no guard | R5 |
| consumers outside the firmware not listed | §8.7: manager danger regex, HA strategy, HIL, fake-device, i18n, retained old topics | R5 |
| `pin_in` reads the expander | cached byte; poll stretched in sleepy profiles; absent = 3 failures in a row | R5 |
| "SD enabled" undefined | `sd_enabled` knob | R5 |
| T_STR inside the 4-byte union | separate string pool; canonical values | R5 |
| `xpK_irq` = a slot | bool: uses the shared `irq` pad | R5 |
| PCF/TCA details missing | read after write, input bits kept high, masked readback, read-only type probe, TCA has no pull-ups | R5 |
| safe-state retry in `app_main` | background task, MQTT not blocked | R5 |
| `pumpN_thr`, caps 1–8 everywhere | `pumpN_on/off` hysteresis, `soil_min_mv`, calibration gate; caps per kind (4 / power 8) | R4 follow-up (#86), R5 |

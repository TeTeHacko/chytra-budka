# MeshCore link — budka telemetry over a LoRa mesh

A budka can feed its readings to a **MeshCore sensor node** (a Seeed XIAO
nRF52840 + Wio-SX1262 running the MeshCore `simple_sensor` firmware). The
sensor answers telemetry requests from anyone on the mesh, so the box's
temperature, humidity, pressure, motion count and UC96 meter readings are
reachable without the box's WiFi.

Status: **working on the bench** (2026-10-13) — budka → wire → sensor →
LoRa (test band) → companion, two UC96 meters included. Not deployed on a
fielded box yet.

## Wiring

One data wire plus ground. Each board keeps its own USB supply.

```
 budka (XIAO ESP32-S3)                    sensor (XIAO nRF52840 + Wio-SX1262)
 ─────────────────────                    ───────────────────────────────────
 Dn  ("mc_tx" pad) ── TX ──[ 1 kΩ ]─────► D0   RX (the only pad LoRa + I²C leave free)
 GND ───────────────────────────────────  GND
 3V3 / 5V   ✗ do not connect              3V3 / 5V   ✗
```

- Both sides are 3.3 V logic; no level shifter.
- The series resistor (330 Ω–2.2 kΩ) only matters when one board is
  unpowered while the other holds TX high (back-powering through the input
  clamp diode). The bench ran without it; a box install should have it.
- GND must be connected even when both boards hang off the same PC.

**rev4 board:** the radio XIAO plugs into the board's socket instead. The link
then goes through the SC16IS740 I²C→UART bridge (full TX + RX, no XIAO pin),
and the socket's 5 V is switchable. The sensor env must use
`BUDKA_LINK_RX_PIN=7`, `TX_PIN=6` and move its Wire off D6/D7. Details and the
break-before-power-off rule are in [REV4_PORT.md](REV4_PORT.md) §4.

## Budka side — the `mc_tx` pin function

Map any free pad to `mc_tx` (`cmd/cfg/pin_dN_fn mc_tx`, then reboot). No
enable flag: the mapping is the switch, and a board without it is untouched.
The module is `firmware/main/mc_link.c`: UART1 TX, 115200 8N1, one line every
30 s, task stack in PSRAM (it only formats cached readings — no flash ops).

Any pad works; D0 (the reed pad on the default map) is the usual choice
when no reed contact is fitted.

## The line (`CB1`)

```
CB1 id=ex01 t=21.4 h=63 p=1013.2 v1=5.04 i1=0.221 w1=1.11 wh1=310.75 v2=4.96 i2=0.090 w2=0.45 wh2=111.70 mot=3 up=1234*5A\r\n
```

| key | meaning | source |
|---|---|---|
| `id` | device id tail (6 hex) | `device_id_suffix()` |
| `t` / `h` | °C / %RH | on-board SHT41 (`sht0`) |
| `p` | hPa | BMP388 (`bmp0`) |
| `v<k> i<k> w<k> wh<k>` | V / A / W / Wh of UC96 meter *k* | BLE meters |
| `mot` | cumulative PIR count since boot | `pir_motion_count()` |
| `up` | uptime, s | — |

- `*XX` = XOR of every byte between the leading `C` and the `*`, two hex
  digits (NMEA style). A receiver drops a line with a bad sum whole.
- A key whose value is not currently valid is **left out**, never sent stale.
- Meter *k* = the meter's position among the budka's **saved** BLE devices,
  sorted by id. The saved set changes only when the operator saves or forgets
  a device, so a meter keeps its number — and its channel on the receiver —
  while another meter drops out or reconnects. A meter with no frame in the
  last 60 s is omitted. Max line 256 B.
- `mot` + `up` let the receiver derive "new motion" and "the budka rebooted"
  without the line carrying events.

## Sensor side (MeshCore)

Lives on the [`budka-link` branch of my MeshCore fork](https://github.com/TeTeHacko/MeshCore/tree/budka-link)
(see its `docs/budka-link.md`):

- `src/helpers/sensors/BudkaLinkSensorManager.{h,cpp}` —
  `EnvironmentSensorManager` + `Serial1` RX. Values older than 2 min are not
  reported. Compiled only with `-D BUDKA_LINK_RX_PIN=<pin>`.
- `Serial1` TX is parked on `LED_GREEN` (the XIAO nRF has no spare pad; the
  idle-high line keeps that LED dark).
- env `Xiao_nrf52_sensor` (upstream has no XIAO nRF sensor env); a board
  env extends it and adds `-D BUDKA_LINK_RX_PIN=0`.

LPP channel map in the telemetry answer:

| channel | content |
|---|---|
| 1 | the sensor node itself (its supply voltage, MCU temperature) |
| next | budka: temperature, humidity, pressure, motion count (generic) |
| next + k | UC96 meter *k*: voltage, current, power (analog input — LPP power is whole watts), energy (kWh) |

Meter channels are reserved even while a meter is missing, so numbers never
move between requests.

## Verifying

On the budka: boot log shows
`mc_link: MeshCore link on GPIO1 (UART1 TX, 115200 baud, every 30 s)`.

End to end: request telemetry from the sensor through a companion. The
MeshCore branch has a small raw-protocol client for this
(`tools/budka_telem.py <port> <name>`)
that decodes the LPP answer. Bench result, 2026-10-13:

```
ch2  temp_C 25.3  humidity_% 59.0  generic 29
ch3  voltage_V 4.94  current_A 0.10  analog_in 0.49  energy_kWh 0.111
ch4  voltage_V 4.94  current_A 0.18  analog_in 0.89  energy_kWh 0.311
```

Values matched the budka's own MQTT publish at the same moment.

## Airtime

On a 62.5 kHz / SF7 / CR5 preset a ~90 B telemetry answer is ~330 ms per hop.
Telemetry is pull-only (a client asks); MeshCore alerts are edge-triggered
direct messages. Alerts were deliberately left out for now — without a photo
they make sense mostly for the reed contact and a WiFi outage.

## Not done yet

- Alerts (reed opened, WiFi down) from the sensor.
- Return direction (mesh → budka, e.g. "take a photo"): needs a second wire
  and the sensor's D6/D7 freed from I²C.
- The sensor firmware has no `dfu` console command (only the repeater has
  it); reflash it with `pio run -t upload`, minding the one-touch-per-power-
  session rule of the XIAO bootloader.

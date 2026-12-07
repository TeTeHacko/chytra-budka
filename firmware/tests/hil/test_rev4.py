"""
test_rev4 — what only a rev4 carrier can show (#181).

Runs against a board whose manifest lists the rev4 chips (needs("tca9534")):
today cb-ex05, rev4.3 board #1 on the desk (the bare XIAO Sense on the
carrier, +5V dead, its BQ25798 never ACKs). On the classic bench every test
here skips.

Covered:
  * the rev4 preset as the board reports it: bus0 on D6/D7, the TCA9534
    expander up, x17 = power.1;
  * bus0 sees exactly the manifest's I²C set, with each chip's driver ok;
  * selftest counts the rev4 parts (sht40_in, spl07) and nulls the classic
    SHT41 (#192) unless the manifest lists one on bus0;
  * the charger (REV4_PORT §8a remote rows): ADC plausibility, no charging
    without a cell, register block vs single reads. These need a live BQ25798
    on a powered board (needs("bq25798") — not on cb-ex05) and have not run
    on hardware yet.
"""

from __future__ import annotations

import json
import time

import hil_board
import pytest

_I2C0_ADDR_KEYS = {  # manifest device name → diag/i2c chip id
    "tca9534": "tca9534",
    "sht40": "shtin",
    "sc16is740": "sc16is740",
    "spl07": "spl",
    "bq25798": "chg",
}


def _retained(mqtt_rec, topic: str, timeout: float = 15.0) -> dict:
    raw = mqtt_rec.wait_for(topic, timeout=timeout)
    assert raw is not None, f"no {topic}"
    return json.loads(raw)


def _manifest_i2c0() -> dict[int, str]:
    raw = hil_board.current().attached.get("i2c0", {})
    return {int(str(a), 0): str(n) for a, n in raw.items()}


@pytest.mark.needs("tca9534")
def test_rev4_preset_pins(board_rewired, mqtt_rec, bench_id):
    """state/pins: bus0 on d6/d7, the expander ok, x17 = power.1."""
    pins = _retained(mqtt_rec, f"{bench_id}/state/pins")
    slots = {s["s"]: s for s in pins["slots"]}
    assert slots.get("d6", {}).get("fn") == "i2c0_sda", pins
    assert slots.get("d7", {}).get("fn") == "i2c0_scl", pins
    assert slots.get("x17", {}).get("fn") == "power.1", pins
    bad = [s for s in pins["slots"] if not s.get("ok")]
    assert not bad, f"slots not ok: {bad}"
    xp = {x["type"]: x for x in pins.get("xp", [])}
    assert xp.get("tca9534", {}).get("st") == "ok", f"expander not ok: {pins.get('xp')}"
    assert xp["tca9534"].get("addr") == 0x20, xp


@pytest.mark.needs("tca9534")
def test_rev4_bus0_inventory(board_rewired, mqtt_rec, bench_id):
    """diag/i2c: bus0 on GPIO43/44 ACKs every manifest address and nothing
    unexpected; each listed chip's driver says ok."""
    d = _retained(mqtt_rec, f"{bench_id}/diag/i2c")
    bus = d["bus0"]
    assert (bus["sda"], bus["scl"]) == (43, 44), f"bus0 not on D6/D7: {bus}"
    acks = {int(a, 16) for a in bus["ack"]}
    want = _manifest_i2c0()
    unpowered = hil_board.current().unpowered()
    want_live = {a for a, n in want.items() if n not in unpowered}
    assert want_live <= acks, f"missing ACKs {sorted(map(hex, want_live - acks))}: {bus}"
    extra = acks - set(want)
    assert not extra, f"unexpected ACKs {sorted(map(hex, extra))} — update the manifest? {bus}"
    chips = {c["id"]: c for c in bus["chips"]}
    for addr, name in want.items():
        cid = _I2C0_ADDR_KEYS.get(name)
        if cid is None or name in unpowered:
            continue
        assert chips.get(cid, {}).get("ok") is True, (
            f"{name} @0x{addr:02x} not ok: {chips.get(cid)}"
        )


@pytest.mark.needs("tca9534", "sht40", "spl07")
def test_rev4_selftest_counts_rev4_parts(board_rewired, board_detected, http):
    """/selftest on rev4: sht40_in and spl07 up, the classic SHT41 null
    (not expected, #192) unless the manifest has one plugged into bus0 (then
    it must be found), and the summary not degraded by what isn't fitted."""
    body = http.get("/selftest", timeout=30.0).json()
    assert body.get("board") == hil_board.current().cfg.get("board", "rev4"), body
    assert body.get("sht40_in") is True, body
    assert body.get("spl07") is True, body
    if hil_board.current().has("sht41"):
        assert body.get("sht41") is True, f"the manifest's SHT41 not found: {body}"
    else:
        assert body.get("sht41") is None, f"classic SHT41 counted on rev4: {body}"
    gaps, _ = board_detected
    if gaps:
        pytest.skip(f"wiring gaps {gaps} — summary can't be ok")
    assert str(body.get("summary", "")).startswith("ok"), body


# ── charger (REV4_PORT §8a) — needs a live BQ25798 ────────────────────────


@pytest.mark.needs("bq25798")
def test_charger_adc_plausible(board_rewired, mqtt_rec, bench_id):
    """diag/charger with power good: adc_ok with a VSYS of 3.5–4.2 V, or
    adc_ok false — never a 0 V value shown as real (#168)."""
    c = _retained(mqtt_rec, f"{bench_id}/diag/charger", timeout=90.0)
    if not c.get("pg"):
        pytest.skip(f"no power good on the charger input: {c}")
    if c.get("adc_ok"):
        assert 3500 <= c["vsys_mv"] <= 4200, c
    else:
        assert c.get("vsys_mv") is None, f"adc_ok false but a value is shown: {c}"


@pytest.mark.needs("bq25798")
def test_charger_idle_without_cell(board_rewired, mqtt_rec, bench_id):
    """No cell on J2 (manifest cell absent) → not charging (#57, 064b178)."""
    if hil_board.current().has("cell"):
        pytest.skip("a cell is attached on this board")
    c = _retained(mqtt_rec, f"{bench_id}/diag/charger", timeout=90.0)
    assert c.get("bat_present") is False, c
    assert c.get("chg") == "idle", c


@pytest.mark.needs("bq25798")
def test_charger_regs_block_matches_single(board_rewired, mqtt_rec, bench_id):
    """cmd/charger_regs: REG31..42 read in one block and as 2-byte singles
    agree (46901e9) — within ADC jitter, the two reads are moments apart."""
    t0 = time.time()
    mqtt_rec._client.publish(f"{bench_id}/cmd/charger_regs", "1", qos=1)
    raw = mqtt_rec.wait_for(f"{bench_id}/diag/charger_regs", timeout=15.0, since=t0)
    regs = json.loads(raw)
    assert "err" not in regs, regs
    block = bytes.fromhex(regs["map"])[0x31 : 0x42 + 1]
    single = bytes.fromhex(regs["adc_single"])
    assert len(single) == len(block) == 18, regs
    for i in range(0, 18, 2):
        a = int.from_bytes(block[i : i + 2], "big")
        b = int.from_bytes(single[i : i + 2], "big")
        assert abs(a - b) <= max(50, a // 20), f"REG{0x31 + i:02X}: block {a} vs single {b}"


def _charger_map(mqtt_rec, bench_id: str) -> bytes:
    t0 = time.time()
    mqtt_rec._client.publish(f"{bench_id}/cmd/charger_regs", "1", qos=1)
    regs = json.loads(mqtt_rec.wait_for(f"{bench_id}/diag/charger_regs", timeout=15.0, since=t0))
    assert "err" not in regs, regs
    return bytes.fromhex(regs["map"])


# What bq25798.c apply() owns: ICHG, IINDPM (16 bit), EN_CHG in CTRL0, the
# watchdog in CTRL1, EN_IBAT in CTRL5 (#224), MPPT, MASK2, ADC_DIS0/1.
_OWNED = {0x03: 2, 0x06: 2, 0x14: 1, 0x15: 1, 0x2A: 1, 0x2F: 1, 0x30: 1}


@pytest.mark.needs("bq25798")
def test_charger_settings_come_back_after_reg_rst(board_rewired, mqtt_rec, bench_id):
    """#208 (REV4_PORT §8a): a REG_RST puts the BQ25798 back on POR defaults
    (EN_CHG=1 among them, which with no cell starts the BAT/SYS triangle).
    The firmware must re-apply its settings at once: EN_CHG as before, the
    watchdog off, ICHG/IINDPM/MPPT/masks/ADC as before. Checked right after
    the reset (cmd/charger_adc answers with the map after it) and again after
    a poll."""
    pre = _charger_map(mqtt_rec, bench_id)
    t0 = time.time()
    mqtt_rec._client.publish(f"{bench_id}/cmd/charger_adc", json.dumps({"reset": True}), qos=1)
    after = json.loads(mqtt_rec.wait_for(f"{bench_id}/diag/charger_regs", timeout=15.0, since=t0))
    assert "err" not in after, after
    time.sleep(10.0)  # one charger poll later: still intact
    for when, m in (
        ("right after REG_RST", bytes.fromhex(after["map"])),
        ("10 s later", _charger_map(mqtt_rec, bench_id)),
    ):
        assert m[0x10] & 0x07 == 0, f"{when}: watchdog on again (REG10={m[0x10]:02X})"
        assert m[0x0F] & 0x20 == pre[0x0F] & 0x20, (
            f"{when}: EN_CHG {m[0x0F] >> 5 & 1}, was {pre[0x0F] >> 5 & 1} before REG_RST"
        )
        for reg, n in _OWNED.items():
            assert m[reg : reg + n] == pre[reg : reg + n], (
                f"{when}: REG{reg:02X} {m[reg : reg + n].hex()} != {pre[reg : reg + n].hex()} before"
            )


@pytest.mark.needs("bq25798")
def test_charger_ichg_capped(board_rewired, mqtt_rec, bench_id, cfg):
    """#182: whatever `bq_ichg_ma` says, ICHG (REG03, 16 bit, 10 mA/bit) never
    goes above 1200 mA — rev4.4's F1 won't trip on a shorted U2, so hw asks for
    ≤ 1.2 A, and the cap covers every rev4 board. The knob is put back."""
    prev = mqtt_rec.wait_for(f"{bench_id}/state/cfg/bq_ichg_ma", timeout=15.0).decode()
    try:
        cfg("bq_ichg_ma", 2000)
        deadline = time.time() + 20.0
        while True:
            m = _charger_map(mqtt_rec, bench_id)
            ichg = int.from_bytes(m[0x03:0x05], "big") * 10
            if ichg == 1200 or time.time() > deadline:
                break
            time.sleep(2.0)
        assert ichg <= 1200, f"bq_ichg_ma 2000 → ICHG {ichg} mA, the cap is 1200"
        assert ichg == 1200, f"bq_ichg_ma 2000 → ICHG {ichg} mA, expected the 1200 mA cap"
    finally:
        cfg("bq_ichg_ma", prev)
    m = _charger_map(mqtt_rec, bench_id)
    want = min(int(prev), 1200)
    assert int.from_bytes(m[0x03:0x05], "big") * 10 == want, f"ICHG not back at {want} mA"


def _ce_slot() -> str | None:
    """The slot mapped to chg_ce: an explicit pin_<slot> = "chg_ce" in the
    manifest, else x16 (TCA P6) on board = "rev4.4" — its preset maps it.
    None on every other board."""
    cfg = hil_board.current().cfg
    for k, v in cfg.items():
        if k.startswith("pin_") and not k.endswith(("_inv", "_pwr")) and v == "chg_ce":
            return k[4:]
    return "x16" if cfg.get("board") == "rev4.4" else None


def _p6_level(http, slot: str) -> int:
    r = http.get("/debug/pins", timeout=10.0)
    assert r.status_code == 200, f"/debug/pins → {r.status_code}"
    for line in r.text.splitlines():
        if line.startswith(f"{slot} lvl="):
            return int(line.split("=", 1)[1])
    raise AssertionError(f"{slot} missing in /debug/pins:\n{r.text}")


@pytest.mark.needs("bq25798")
def test_charger_ce_gate_follows_allow(board_rewired, mqtt_rec, bench_id, cfg, http):
    """#182 rev4.4: the chg_ce slot (TCA P6 → Q6 → /CE) goes with EN_CHG.
    bq_chg_allow OFF → P6 LOW and EN_CHG 0 (REG0F b5); ON with a cell → P6
    HIGH and EN_CHG 1. Without a cell the policy keeps both off, so the ON
    half only checks that the two gates agree. Only on a manifest that maps
    chg_ce (a rev4.4); rev4.3 boards skip. bq_chg_allow is put back."""
    slot = _ce_slot()
    if not slot:
        pytest.skip("no chg_ce in the manifest (rev4.3 / not a rev4.4)")
    prev = mqtt_rec.wait_for(f"{bench_id}/state/cfg/bq_chg_allow", timeout=15.0).decode()

    def gates(timeout: float = 25.0) -> tuple[int, bool]:
        # the poll is 10 s: wait until P6 and EN_CHG agree (or time out)
        end = time.time() + timeout
        while True:
            lvl = _p6_level(http, slot)
            en = bool(_charger_map(mqtt_rec, bench_id)[0x0F] & 0x20)
            if lvl == int(en) or time.time() > end:
                return lvl, en
            time.sleep(2.0)

    try:
        cfg("bq_chg_allow", "OFF")
        end = time.time() + 25.0
        while (g := gates()) != (0, False) and time.time() < end:
            time.sleep(2.0)
        assert g == (0, False), f"allow OFF: {slot} lvl/EN_CHG = {g}, want (0, False)"
        cfg("bq_chg_allow", "ON")
        lvl, en = gates()
        assert lvl == int(en), f"allow ON: {slot} lvl {lvl} but EN_CHG {en} — the gates disagree"
    finally:
        cfg("bq_chg_allow", prev)


@pytest.mark.needs("bq25798")
def test_charger_adc_ts_off_ibat_on(board_rewired, mqtt_rec, bench_id):
    """#224: REG2F TS_ADC_DIS (b2) = 1 — the ADC works on battery down to
    2.9 V — and REG14 EN_IBAT (b5) = 1 — discharge current measured on
    battery / HIZ."""
    m = _charger_map(mqtt_rec, bench_id)
    assert m[0x2F] & 0x04, f"REG2F {m[0x2F]:02X}: TS_ADC_DIS not set"
    assert m[0x14] & 0x20, f"REG14 {m[0x14]:02X}: EN_IBAT not set"

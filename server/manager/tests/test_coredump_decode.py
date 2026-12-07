"""coredump_decode (copied from fw): parse, group and match without a board (#214)."""

from __future__ import annotations

import hashlib
from pathlib import Path

from budka_manager import coredump_decode as cd

SAMPLE = """\
===============================================================
==================== ESP32 CORE DUMP START ====================

Crashed task handle: 0x3fcb2a20, name: 'httpd', GDB name: 'process 1070279200'
Crashed task is not in the interrupt context

================== CURRENT THREAD REGISTERS ===================
exccause       0x1c (LoadProhibitedCause)
excvaddr       0x0                 0
pc             0x42012345          0x42012345 <photos_json_get+57>

==================== CURRENT THREAD STACK =====================
#0  0x42012345 in photos_json_get (req=0x3fcb3000) at /src/main/http_server.c:2301
#1  0x4201abcd in httpd_req_handle (hd=0x3fc9) at /idf/esp_http_server/src/httpd_uri.c:330
#2  0x40377777 in vPortTaskWrapper (pxCode=0x420) at /idf/freertos/port.c:139

======================== THREADS INFO =========================
  Id   Target Id          Frame
* 1    process 1070279200 0x42012345 in photos_json_get (req=0x3fcb3000)
  2    process 1070280000 0x40377000 in esp_cpu_wait_for_intr () at cpu.c:64
"""

ABORT = """\
Crashed task handle: 0x3fcc0000, name: 'main', GDB name: 'process 1'
==================== CURRENT THREAD STACK =====================
#0  0x40376001 in panic_abort (details=0x3fcc) at panic.c:463
#1  0x4037a002 in esp_system_abort (details=0x3fcc) at esp_system.c:92
#2  0x4037b003 in abort () at abort.c:38
#3  0x42050004 in bq25798_poll () at /src/main/bq25798.c:240
#4  0x42060005 in sensors_tick () at /src/main/sensors.c:812
#5  0x42070006 in app_main () at /src/main/main.cpp:1400
======================== THREADS INFO =========================
"""


def test_parse_sample():
    d = cd.parse_info(SAMPLE)
    assert d.ok and d.task == "httpd" and d.reason == "LoadProhibitedCause"
    assert d.functions == ["photos_json_get", "httpd_req_handle", "vPortTaskWrapper"]
    top = d.frames[0]
    assert (top.file, top.line, top.addr) == ("/src/main/http_server.c", 2301, "0x42012345")
    assert cd.fingerprint(d) == ["coredump", "httpd", "photos_json_get", "httpd_req_handle"]
    assert "photos_json_get" in cd.summary(d)


def test_abort_frames_are_skipped_for_grouping():
    d = cd.parse_info(ABORT)
    assert d.functions[0] == "panic_abort"
    assert cd.fingerprint(d) == ["coredump", "main", "bq25798_poll", "sensors_tick", "app_main"]


def test_no_backtrace_is_not_ok():
    d = cd.parse_info("Crashed task handle: 0x1, name: 'x'\nnothing useful\n")
    assert not d.ok and d.frames == []


def test_tool_failure_is_reported_not_raised(tmp_path, monkeypatch):
    monkeypatch.setenv("PATH", str(tmp_path))  # no esp-coredump on PATH
    d = cd.decode(tmp_path / "x.core", tmp_path / "x.elf")
    assert not d.ok and "esp-coredump" in d.reason


def test_tool_nonzero_and_empty_output(tmp_path, monkeypatch):
    tool = tmp_path / "esp-coredump"
    tool.write_text("#!/bin/sh\necho 'bad core' >&2\nexit 3\n")
    tool.chmod(0o755)
    monkeypatch.setenv("PATH", str(tmp_path))
    d = cd.decode(tmp_path / "x.core", tmp_path / "x.elf")
    assert not d.ok and "rc 3" in d.reason
    tool.write_text("#!/bin/sh\necho 'no stack here'\n")
    d = cd.decode(tmp_path / "x.core", tmp_path / "x.elf")
    assert not d.ok and d.reason == "no backtrace in the decode"


def test_tool_success_parses(tmp_path, monkeypatch):
    out = tmp_path / "out.txt"
    out.write_text(SAMPLE)
    tool = tmp_path / "esp-coredump"
    tool.write_text(f"#!/bin/sh\nwhile IFS= read -r l; do echo \"$l\"; done < '{out}'\n")
    tool.chmod(0o755)
    monkeypatch.setenv("PATH", str(tmp_path))
    d = cd.decode(tmp_path / "x.core", tmp_path / "x.elf")
    assert d.ok and d.task == "httpd"


def test_elf_for_sha(tmp_path):
    a, b = tmp_path / "a.elf", tmp_path / "b.elf"
    a.write_bytes(b"elf-a")
    b.write_bytes(b"elf-b")
    sha_b = hashlib.sha256(b"elf-b").hexdigest()
    assert cd.elf_for_sha(sha_b[:9], [a, b]) == b
    assert cd.elf_for_sha(sha_b, [a, b]) == b
    assert cd.elf_for_sha("0" * 9, [a, b]) is None
    assert cd.elf_for_sha("xyz", [a, b]) is None  # not a sha: never matches
    assert cd.elf_for_sha("abc", [a, b]) is None  # too short to trust


def test_real_archive_v0197_matches_ex02_dump():
    """ex02's dump (sha eed67783c) → the archived v0.19.7 ELF (skips off server-host)."""
    import pytest

    elf = Path.home() / ".local/share/chytra-budka/ota-elf/v0.19.7/chytra-budka.elf"
    if not elf.is_file():
        pytest.skip("no ELF archive on this machine")
    assert cd.elf_for_sha("eed67783c", [elf]) == elf


def test_no_register_or_stack_value_leaves_the_decoder():
    """#214: registers and stack memory stay inside; only task, reason and
    frames come out (a dump holds the WiFi PSK, the web password, keys)."""
    secret = "0x5ec2e7aa"
    text = SAMPLE.replace("THREADS INFO", f"THREADS INFO\n  a2 {secret} stack: 'hunter2-psk'")
    d = cd.parse_info(text)
    flat = repr(d.__dict__) + repr([f.__dict__ for f in d.frames]) + cd.summary(d)
    assert secret not in flat and "hunter2" not in flat
    assert not hasattr(d, "text")


def test_real_decode_output_twdt_in_app_main():
    """A real esp-coredump decode (ex01, task watchdog in app_main; values
    scrubbed to 0x5ec000NN by fw): the crashed task and the frames come out,
    and no register or argument value does."""
    text = (Path(__file__).parent / "fixtures" / "coredump_decode_twdt.txt").read_text()
    d = cd.parse_info(text)
    assert d.ok and d.task == "main"
    assert d.functions == [
        "systimer_hal_get_counter_value",
        "esp_timer_impl_get_time",
        "app_main",
        "main_task",
        "vPortTaskWrapper",
    ]
    top = d.frames[0]
    assert (top.line, top.addr) == (49, "0x4037d97e") and top.file.endswith("systimer_hal.c")
    assert d.frames[2].line == 1536
    assert cd.fingerprint(d)[:3] == ["coredump", "main", "systimer_hal_get_counter_value"]
    # EXCVADDR and the PC are kept on purpose (addresses, #214); nothing else is
    flat = (
        repr({**d.__dict__, "excvaddr": ""}) + repr([f.__dict__ for f in d.frames]) + cd.summary(d)
    )
    assert "0x5ec000" not in flat  # the scrubbed register/argument values never leave


def test_smashed_stack_still_reports_where_it_died():
    """A StoreProhibited whose stack gdb cannot unwind (only `?? ()` frames, or
    none) was classed undecodable on ex02; the exception PC is enough."""
    text = (
        "Crashed task handle: 0x3fcb2a20, name: 'httpd', GDB name: 'p'\n"
        "exccause       0x1d (StoreProhibitedCause)\n"
        "pc             0x42012345          0x42012345 <photos_json_get+57>\n"
        "==================== CURRENT THREAD STACK =====================\n"
        "#0  0x0 in ?? ()\n"
        "Backtrace stopped: previous frame identical to this frame (corrupt stack?)\n"
        "======================== THREADS INFO =========================\n"
    )
    d = cd.parse_info(text)
    assert d.ok and d.reason == "StoreProhibitedCause" and d.task == "httpd"
    assert [(f.fn, f.addr) for f in d.frames] == [("photos_json_get", "0x42012345"), ("??", "0x0")]
    d = cd.parse_info(text.replace("#0  0x0 in ?? ()\n", ""))
    assert d.ok and [(f.fn, f.addr) for f in d.frames] == [("photos_json_get", "0x42012345")]


def test_rom_elf_is_handed_to_esp_coredump(monkeypatch, tmp_path):
    """A frame in ROM code is `??` without the chip's ROM ELF (#214)."""
    rom = tmp_path / "rom.elf"
    rom.write_bytes(b"x")
    seen = []

    class R:
        returncode, stdout, stderr = 0, SAMPLE, ""

    monkeypatch.setattr(cd.subprocess, "run", lambda cmd, **kw: seen.append(cmd) or R())
    monkeypatch.setenv("CB_COREDUMP_ROM_ELF", str(rom))
    cd.decode(tmp_path / "d", tmp_path / "e")
    assert ["--rom-elf", str(rom)] == seen[0][seen[0].index("--rom-elf") :][:2]
    monkeypatch.setenv("CB_COREDUMP_ROM_ELF", str(tmp_path / "missing"))
    cd.decode(tmp_path / "d", tmp_path / "e")
    assert "--rom-elf" not in seen[1]


def test_pc_and_excvaddr_kept_when_nothing_unwinds():
    text = (
        "Crashed task handle: 0x1, name: 'IDLE0', GDB name: 'p'\n"
        "exccause       0x1d (StoreProhibitedCause)\n"
        "excvaddr       0x00000004          4\n"
        "pc             0x400559e0          0x400559e0\n"
        "==================== CURRENT THREAD STACK =====================\n"
        "======================== THREADS INFO =========================\n"
    )
    d = cd.parse_info(text)
    assert d.ok and d.excvaddr == "0x00000004"
    assert [(f.fn, f.addr) for f in d.frames] == [("??", "0x400559e0")]
    # a normal unwind is not doubled: frame 0 already is the PC
    d = cd.parse_info(SAMPLE)
    assert d.frames[0].addr == "0x42012345" and d.excvaddr == "0x0"
    assert [f.addr for f in d.frames].count("0x42012345") == 1

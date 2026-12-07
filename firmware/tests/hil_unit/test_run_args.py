"""run.sh options (#209 follow-up): `-b cb-<id>` picks the board, and nothing
run.sh doesn't understand gets as far as the lock or the flash.

On 2026-11-11 `run.sh --flash -b cb-ex05 …` passed -b on to pytest; the
board fell back to cb-ex01, which was erase-flashed with the wrong build,
and only then did pytest refuse the option."""

from __future__ import annotations

import re
import subprocess
from pathlib import Path

HIL = Path(__file__).resolve().parents[1] / "hil"
ARGS = HIL / "run_args.sh"
RUN = HIL / "run.sh"


def _parse(*args: str) -> tuple[int, str, str, list[str], str]:
    p = subprocess.run(
        [
            "bash",
            "-c",
            f'. "{ARGS}"; hil_run_args "$@"; rc=$?; '
            'echo "$rc"; echo "$HIL_ARG_FLASH"; echo "$HIL_ARG_BOARD"; '
            'printf "%s\\n" "${HIL_ARGS[@]}"',
            "x",
            *args,
        ],
        capture_output=True,
        text=True,
        check=True,
    )
    lines = p.stdout.splitlines()
    return int(lines[0]), lines[1], lines[2], [x for x in lines[3:] if x], p.stderr


def test_board_option_anywhere():
    for argv in (
        ["--flash", "-b", "cb-ex05", "test_x.py"],
        ["-b", "cb-ex05", "--flash", "test_x.py"],
        ["test_x.py", "--board", "cb-ex05", "--flash"],
        ["--board=cb-ex05", "--flash", "test_x.py"],
    ):
        rc, flash, board, rest, _ = _parse(*argv)
        assert (rc, flash, board, rest) == (0, "true", "cb-ex05", ["test_x.py"]), argv


def test_pytest_options_pass_through():
    rc, flash, board, rest, _ = _parse("test_a.py", "-v", "-k", "cycle", "-m", "not manual")
    assert (rc, flash, board) == (0, "false", "")
    assert rest == ["test_a.py", "-v", "-k", "cycle", "-m", "not manual"]


def test_bad_board_is_refused():
    for argv in (["-b"], ["-b", "--flash"], ["-b", "ex05"], ["--board=ex01"]):
        rc, *_, err = _parse(*argv)
        assert rc == 2 and "run.sh:" in err, argv


def test_run_sh_checks_everything_before_the_lock_and_the_flash():
    """The order in run.sh: parse the options and preflight the pytest
    arguments, THEN take the lock, THEN flash."""
    src = RUN.read_text()

    def at(pattern: str) -> int:
        m = re.search(pattern, src, re.M)
        assert m, f"run.sh: {pattern!r} not found"
        return m.start()

    parse = at(r"^hil_run_args \"\$@\"")
    board = at(r"^HIL_BOARD=\"\$\{HIL_ARG_BOARD")
    preflight = at(r"--collect-only")
    lock = at(r"^bench_lock ")
    flash = at(r"flash_safe\.sh .*erase-flash")
    assert parse < board < lock < flash
    assert parse < preflight < lock


def test_board_reaches_pytest():
    """The board run.sh locks is the board pytest tests: CB_HIL_BOARD is
    exported from HIL_BOARD before the first pytest call (preflight
    included). On 2026-11-11 `-b cb-ex05` locked cb-ex05 while conftest,
    which reads CB_HIL_BOARD, ran the suite against cb-ex01."""
    src = RUN.read_text()
    exp = re.search(r'^export CB_HIL_BOARD="\$HIL_BOARD"$', src, re.M)
    assert exp, "run.sh never exports CB_HIL_BOARD"
    last_set = max(m.end() for m in re.finditer(r"^\s*HIL_BOARD=", src, re.M))
    first_pytest = re.search(r'"\$VENV" -m pytest', src)
    assert first_pytest
    assert last_set < exp.start() < first_pytest.start(), (
        "the export must follow every HIL_BOARD assignment and precede pytest"
    )

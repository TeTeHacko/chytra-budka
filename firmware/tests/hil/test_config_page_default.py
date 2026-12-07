"""#187: the board's own /config page says what each knob means and has a
per-row "Default" button — the same description + reset the manager shows.

The button is a submit bound to an empty sibling form (`form=kr`, NOT inside the
settings form, so Enter still saves); it carries `name=reset value=<key>`;
POST /config with `reset=<key>` puts that one knob back to its schema default
and ignores every other field. No button for knobs without a default (wiring).
"""

from __future__ import annotations

import re
import secrets
import time

import httpx
import pytest
from conftest import _set_web_login_verified
from test_cfg_meta_def import _metas, _wire


@pytest.fixture
def http(https, bench_id, mqtt_creds):
    """/config answers 403 ("locked") unless the web-admin gate is on or the
    SoftAP is up, so switch on a throwaway login for the test (generated here,
    never printed) and clear it afterwards via cmd/auth reset."""
    user, pw = "hil", secrets.token_urlsafe(12)
    if not _set_web_login_verified(bench_id, mqtt_creds, {"user": user, "pass": pw}):
        pytest.skip("the bench did not confirm the web login (cmd/auth)")
    client = httpx.Client(
        base_url=str(https.base_url),
        verify=False,
        auth=(user, pw),
        timeout=12.0,
        follow_redirects=True,
    )
    try:
        yield client
    finally:
        client.close()
        _set_web_login_verified(bench_id, mqtt_creds, {"reset": True})


def _button(body: str, key: str) -> re.Match | None:
    return re.search(
        rf'<button form=kr name=reset value="{re.escape(key)}" title="[^"]*: ([^"]*)" aria-label="[^"]+"( disabled)?>',
        body,
    )


def test_config_rows_carry_description_and_reset(http):
    body = http.get("/config", timeout=15.0).text
    assert body.count('class="knob-extra"') > 20, "descriptions missing under the rows"
    b = _button(body, "cam_quality")
    assert b is not None, "no Default button under cam_quality"
    # a wiring knob has no default → no button
    assert _button(body, "pin_d4") is None


def test_default_buttons_are_not_in_the_settings_form(http):
    """Enter in a field submits with the form's FIRST submit button; a Default
    button in there would hijack it (or, disabled, kill Enter). They must sit
    bound to the empty <form id=kr> (form=kr), not to the settings form."""
    body = http.get("/config", timeout=15.0).text
    kr = body.find("<form id=kr method=POST action=/config></form>")
    assert kr > 0, "the empty form=kr form is missing"
    # the settings form is the last plain config form before it
    settings = body[:kr].rsplit("<form method=POST action=/config>", 1)[-1]
    assert "cam_quality" in settings, "settings form not found"
    # They sit between the rows in the DOM, so form=kr is what takes them out of
    # the settings form's submit-button order.
    buttons = re.findall(r"<button[^>]*name=reset[^>]*>", settings)
    assert len(buttons) > 20
    assert all(" form=kr " in b for b in buttons), "a Default button is bound to the settings form"


@pytest.mark.state_change
def test_enter_in_the_settings_form_saves_the_typed_value(http, mqtt_rec, bench_id, cfg):
    """A plain settings POST (what Enter sends: no `reset`) keeps the value."""
    m = _metas(mqtt_rec, bench_id).get("cam_quality")
    if m is None:
        pytest.skip("cam_quality not published on this board")
    want = _wire(m)
    typed = "15" if want != "15" else "16"
    try:
        t0 = time.time()
        assert http.post("/config", data={"cam_quality": typed}, timeout=15.0).status_code == 200
        # the board's own echo, not a value this test set itself
        mqtt_rec.wait_for(
            f"{bench_id}/state/cfg/cam_quality",
            lambda p: p.decode() == typed,
            timeout=10.0,
            since=t0,
        )
    finally:
        cfg("cam_quality", want)


@pytest.mark.state_change
def test_reset_button_resets_only_its_knob(http, mqtt_rec, bench_id, cfg):
    m = _metas(mqtt_rec, bench_id)
    key, other_key = "ir_agc_thresh", "cam_quality"
    if key not in m or other_key not in m:
        pytest.skip("knobs not published on this board")
    want = _wire(m[key])
    other_want = _wire(m[other_key])
    key_dirty = "20" if want != "20" else "21"
    other_dirty = "13" if other_want != "13" else "14"
    try:
        assert cfg(key, key_dirty) == key_dirty
        assert cfg(other_key, other_dirty) == other_dirty
        b = _button(http.get("/config", timeout=15.0).text, key)
        assert b and not b.group(2), "Default must be enabled while the value differs"
        # the row's button posts the whole form; only `reset` may act
        t0 = time.time()
        r = http.post("/config", data={"reset": key, other_key: "9"}, timeout=15.0)
        assert r.status_code == 200
        mqtt_rec.wait_for(
            f"{bench_id}/state/cfg/{key}", lambda p: p.decode() == want, timeout=10.0, since=t0
        )
        body = http.get("/config", timeout=15.0).text
        b = _button(body, key)
        assert b and b.group(2), "Default must be disabled once the value is the default"
        assert b.group(1) == want
        # the other knob was neither reset nor taken from the form: no echo of
        # a new value for it after the POST, and the last one is still dirty
        time.sleep(1.0)
        last = mqtt_rec.latest(f"{bench_id}/state/cfg/{other_key}")
        assert last is not None and last.decode() == other_dirty, last
    finally:
        cfg(key, want)
        cfg(other_key, other_want)


@pytest.mark.state_change
def test_only_changed_filter_lists_just_the_dirty_knobs(http, mqtt_rec, bench_id, cfg):
    """/config?changed=1 (#187): only knobs whose value differs from the default;
    the checkbox is ticked; the full page is unchanged without the flag."""
    m = _metas(mqtt_rec, bench_id).get("cam_quality")
    if m is None:
        pytest.skip("cam_quality not published on this board")
    want = _wire(m)
    dirty = "13" if want != "13" else "14"
    try:
        assert cfg("cam_quality", want) == want  # at default → not listed
        clean = http.get("/config?changed=1", timeout=15.0).text
        assert "name=changed" in clean and " checked" in clean.split("name=changed", 1)[1][:40]
        assert 'name="cam_quality"' not in clean
        assert cfg("cam_quality", dirty) == dirty
        filtered = http.get("/config?changed=1", timeout=15.0).text
        assert 'name="cam_quality"' in filtered, "a changed knob must be listed"
        full = http.get("/config", timeout=15.0).text
        assert filtered.count('class="knob-extra"') < full.count('class="knob-extra"')
        assert " checked" not in full.split("name=changed", 1)[1][:40]
    finally:
        cfg("cam_quality", want)


@pytest.mark.state_change
def test_reset_from_the_filtered_page_goes_back_to_the_filtered_page(http, mqtt_rec, bench_id, cfg):
    """(a) #187: ↺ / Save on /config?changed=1 post `changed=1`, so the reply's
    "Back" link returns to the filtered page; without the flag it is /config."""
    m = _metas(mqtt_rec, bench_id).get("cam_quality")
    if m is None:
        pytest.skip("cam_quality not published on this board")
    want = _wire(m)
    try:
        page = http.get("/config?changed=1", timeout=15.0).text
        # the flag rides in the Default form and in the settings form
        assert page.count("name=changed value=1>") == 2, "hidden changed=1 missing"
        r = http.post("/config", data={"reset": "cam_quality", "changed": "1"}, timeout=15.0)
        assert "href=/config?changed=1>" in r.text
        r = http.post("/config", data={"reset": "cam_quality"}, timeout=15.0)
        assert "href=/config>" in r.text and "changed=1" not in r.text
        r = http.post("/config", data={"cam_quality": want, "changed": "1"}, timeout=15.0)
        assert "href=/config?changed=1>" in r.text  # Save returns there too
    finally:
        cfg("cam_quality", want)


def test_filtered_page_has_either_rows_or_the_note(http):
    """(b) #187: on /config?changed=1 a page without any changed knob says so and
    drops the bare Save button; one with changed knobs lists them and keeps Save.
    (Not forced into the empty case here: cfg_reset would wipe the bench's pin
    map and the OTA flag the harness sets; the empty branch is one `shown == 0`.)"""
    page = http.get("/config?changed=1", timeout=15.0).text
    note = ("Nothing differs from the defaults" in page) or ("Nic se neliší" in page)
    rows = page.count('class="knob-extra"')
    save = ("Save settings" in page) or ("Uložit nastavení" in page)
    if note:
        assert rows == 0 and not save, "the note replaces the rows and the Save button"
    else:
        assert rows > 0 and save, "no note, so there must be changed rows and a Save button"

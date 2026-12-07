"""
test_photo_during_stream — photos must publish while a live stream is open (#201).

On v0.19.15 three field boards kept every photo (the owner's Take-photo
included) in photo_queue from the evening until 03:40: a manager live push
stayed open, and the #64 "hold photo publishes while a stream runs" rule had
no end. Reproduced on the bench with a plain /stream.mjpg: no event/photo for
as long as the stream ran. The hold is now capped (photo_hold.h,
PHOTO_STREAM_HOLD_MAX_US = 10 s).

This opens /stream.mjpg for ~60 s, asks for two photos over MQTT and needs
both event/photo publishes to land while the stream is still open — more than
one, because the field pattern was "one drains, the rest stay".
"""

from __future__ import annotations

import json
import threading
import time

import httpx
import pytest

STREAM_S = 60
# 10 s cap + up to 10 s for the drain heartbeat to re-check + publish time.
PUBLISH_WITHIN_S = 35.0


@pytest.mark.needs("camera")
def test_two_photos_publish_while_streaming(board_wired, bench_ip, mqtt_rec, bench_id):
    topic = f"{bench_id}/event/photo"
    open_until = {"t": 0.0}
    got_frames = threading.Event()

    def _stream() -> None:
        try:
            with httpx.stream(
                "GET",
                f"https://{bench_ip}/stream.mjpg?max={STREAM_S}",
                verify=False,
                timeout=15.0,
            ) as r:
                for _ in r.iter_bytes(chunk_size=8192):
                    got_frames.set()
        except (httpx.RequestError, httpx.HTTPError):
            pass
        open_until["t"] = time.time()

    t = threading.Thread(target=_stream, daemon=True)
    t.start()
    assert got_frames.wait(15.0), "/stream.mjpg sent nothing — can't test the hold"
    time.sleep(2.0)

    def _seq(p: bytes) -> int:
        try:
            return int(json.loads(p).get("seq", -1))
        except (ValueError, AttributeError):
            return -1

    sent = time.time()
    mqtt_rec._client.publish(f"{bench_id}/cmd/photo", "1", qos=1)
    time.sleep(4.0)
    mqtt_rec._client.publish(f"{bench_id}/cmd/photo", "1", qos=1)

    seqs: set[int] = set()

    # Every event/photo received after the commands is new (wait_for's
    # since). Not "seq > the retained seq": seq is per boot, a retained one
    # from an earlier boot can be higher than this boot's photos (#206).
    def _new(p: bytes) -> bool:
        s = _seq(p)
        if s >= 0:
            seqs.add(s)
        return len(seqs) >= 2

    done = None
    try:
        mqtt_rec.wait_for(topic, _new, timeout=PUBLISH_WITHIN_S, since=sent)
        done = time.time()
    except TimeoutError:
        pass
    finally:
        t.join(timeout=STREAM_S + 20)

    assert done is not None, (
        f"only {sorted(seqs)} of 2 photos published within {PUBLISH_WITHIN_S:.0f} s "
        "while /stream.mjpg was open — the stream hold isn't capped (#201)"
    )
    assert open_until["t"] > done, (
        f"stream closed at +{open_until['t'] - sent:.0f} s, before the photos "
        f"(+{done - sent:.0f} s) — the test didn't cover the hold"
    )

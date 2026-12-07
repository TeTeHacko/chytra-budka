// The info strip over a device photo (#198): the board's own caption
// (date · trigger · RSSI · hPa · AGC) from latest_photo.cap.

/** The strip's text, or null when there is nothing to show: live view is on
 *  (it has its own status strip) or the photo carries no caption. */
export function photoCaption(liveOn: boolean, latest: { cap?: string | null } | null | undefined): string | null {
  if (liveOn) return null;
  return latest?.cap || null;
}

/** The lightbox's meta line for one archived photo: the board's caption when it
 *  sent one (it already carries date and trigger), else what the manager knows. */
export function photoMetaLine(
  p: { device_id: string; cap: string | null; taken_local: string; trigger: string; seq: number | null; size: number },
): string {
  const kb = `${(p.size / 1024).toFixed(0)} kB`;
  return p.cap
    ? `${p.device_id} · ${p.cap} · ${kb}`
    : `${p.device_id} · ${p.taken_local} · ${p.trigger} · seq ${p.seq} · ${kb}`;
}

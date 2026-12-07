// Board order in the grid (#197): a custom order kept on the server (the same
// on every client) plus quick sorts that are only a view.
import type { DeviceSummary } from "./types";

export type SortMode = "custom" | "name" | "online" | "activity";
export const SORT_MODES: SortMode[] = ["custom", "name", "online", "activity"];

type Item = Pick<DeviceSummary, "device_id" | "name" | "status" | "last_seen" | "sort_order">;

const label = (d: Item) => (d.name || d.device_id).toLowerCase();
const byId = (a: Item, b: Item) => a.device_id.localeCompare(b.device_id);
const RANK: Record<string, number> = { online: 0, sleeping: 1, stale: 2, offline: 3, unknown: 4 };

/** The list in the given mode; never mutates its argument. */
export function sorted<T extends Item>(list: T[], mode: SortMode): T[] {
  const l = [...list];
  switch (mode) {
    case "name":
      return l.sort((a, b) => label(a).localeCompare(label(b)) || byId(a, b));
    case "online":
      return l.sort((a, b) => (RANK[a.status] ?? 9) - (RANK[b.status] ?? 9) || label(a).localeCompare(label(b)) || byId(a, b));
    case "activity": // most recent first; never seen last
      return l.sort((a, b) => (b.last_seen ?? -1) - (a.last_seen ?? -1) || byId(a, b));
    default: // custom: placed boards by position, a new (unplaced) board after them
      return l.sort((a, b) =>
        (a.sort_order ?? Infinity) === (b.sort_order ?? Infinity)
          ? byId(a, b)
          : (a.sort_order ?? Infinity) < (b.sort_order ?? Infinity) ? -1 : 1);
  }
}

/** The whole custom order after moving `id` by `delta` places (-1 = earlier),
 *  as the list of ids to store. A move past either end is a no-op; an id that
 *  is not in the list changes nothing. */
export function moved(ids: string[], id: string, delta: number): string[] {
  const i = ids.indexOf(id);
  const j = i + delta;
  if (i < 0 || j < 0 || j >= ids.length) return ids;
  const out = [...ids];
  [out[i], out[j]] = [out[j], out[i]];
  return out;
}

/** Apply a stored order to a list (what the server does on its side), so the
 *  UI can show a move at once, before the PUT is answered. */
export function withOrder<T extends Item>(list: T[], order: string[]): T[] {
  const pos = new Map(order.map((id, n) => [id, n]));
  return list.map((d) => ({ ...d, sort_order: pos.get(d.device_id) ?? null }));
}

/** Drag and drop: `id` takes the place of `targetId`, the boards in between
 *  shift by one (the same result whether it was dragged forward or back). */
export function reinserted(ids: string[], id: string, targetId: string): string[] {
  const from = ids.indexOf(id);
  const to = ids.indexOf(targetId);
  if (from < 0 || to < 0 || from === to) return ids;
  const out = ids.filter((x) => x !== id);
  out.splice(to, 0, id);
  return out;
}

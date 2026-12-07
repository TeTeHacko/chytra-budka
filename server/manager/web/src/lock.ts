// Bench-lock staleness (#164): fw's retained state/lock beats every 300 s.
export interface BenchLock { held?: boolean; who?: string; since?: string; heartbeat?: string; host?: string }

export const BEAT_STALE_MS = 15 * 60e3; // heartbeat older than this = dead holder
export const SINCE_STALE_MS = 3 * 3600e3; // an older bench_lock.sh without a heartbeat

/** Lock held and the holder alive (blocks Apply), or stale (hint only). */
export function lockState(lock: BenchLock | null | undefined, now: number): { live: boolean; stale: boolean } {
  if (!lock?.held) return { live: false, stale: false };
  const at = lock.heartbeat ?? lock.since;
  const age = at ? now - Date.parse(at) : 0;
  const stale = age > (lock.heartbeat ? BEAT_STALE_MS : SINCE_STALE_MS);
  return { live: !stale, stale };
}

export interface DeviceSummary {
  device_id: string;
  name: string | null;
  sort_order: number | null; // position in the custom board order (#197); null = unplaced
  status: "online" | "offline" | "sleeping" | "stale" | "unknown";
  profile: string | null;
  fw_version: string | null;
  soc: string | null;
  v_bat: string | null;
  rssi: string | null;
  temp: string | null;
  next_wake_s: number | null;
  ds_at: number | null; // epoch s when state/ds arrived; next_wake_s counts from it
  latest_photo: { seq?: number; trigger?: string; cap?: string; url?: string } | null;
  last_seen: number | null;
  local_url: string | null;
  local_ip_url: string | null;
  auth: "off" | "default" | "custom" | null;
}

export interface EntityPub {
  component: string;
  object_id: string;
  name: string;
  unit: string | null;
  device_class: string | null;
  entity_category: string | null;
  state_topic: string | null;
  value: string | null;
  attributes: Record<string, unknown> | null;
  last_seen: number | null;
}

export interface ConfigItem {
  key: string;
  type: "bool" | "number" | "select" | "text";
  name: string;
  value: string | null;
  min: number | null; // number: value range; text: length range
  max: number | null;
  step: number | null;
  options: string[] | null;
  pattern: string | null; // text: the board's regex (pin_<slot> = kind[.N], #84)
  category: string | null;
  danger: boolean; // pin map / UART — gated like the destructive commands
  meta: KnobMeta | null; // from the board (#77); null = older firmware
}

/** <id>/meta/cfg/<key> — group id, order in the group, labels, unit. */
export interface KnobMeta {
  g: string;
  o?: number;
  cs?: string;
  en?: string;
  u?: string;
  def?: string | number | boolean; // default value (#187; absent on older firmware)
  dcs?: string; // what the number means, cs/en
  den?: string;
}

/** <id>/meta/cfg_groups entry, in display order. */
export interface KnobGroup {
  id: string;
  cs?: string;
  en?: string;
}

/** One boot journal record (boot_journal_core.c bj_to_json). */
export interface BootRec {
  seq: number;
  start: string; // reset reason of this boot
  up_s: number;
  exact: boolean;
  t: number;
  stages: string;
  end: string | null; // how it ended = reset reason of the next boot; null = still running
  wiped?: string; // this boot ran a factory reset, and from where
}

export interface DeviceDetail extends DeviceSummary {
  availability: string;
  reset_reason: string | null;
  fw: Record<string, string> | null;
  ds: Record<string, unknown> | null;
  boot: Record<string, unknown> | null; // diag/boot
  boots: { boots: BootRec[] } | null; // diag/boots (#178)
  i2c: I2c | null; // diag/i2c (#176)
  coredump: CoreDumpInfo | null; // what the collector did with the newest crash dump (#214)
  log_prev: string | null; // diag/log_prev: how the previous boot ended + its last lines
  charger: Charger | null; // diag/charger (rev4 BQ25798, #168)
  danger: boolean; // CB_UI_DANGER_DEVICES lists this board
  selftest: Record<string, unknown> | null;
  entities: Record<string, EntityPub>;
  scalars: Record<string, { value: string; ts: number }>;
  config: Record<string, ConfigItem>;
  cfg_groups: KnobGroup[] | null;
  pins_meta: Record<string, unknown> | null; // meta/pins: the firmware's pin-map rules (#127)
  net: Record<string, unknown> | null;
  ble_saved: { id: string; name: string }[] | null;
  ble_result: Record<string, unknown> | null;
  meters: Record<string, Record<string, { value: string; ts: number }>>;
  enroll_pending: EnrollPending | null;
  security: { auth?: string; ap_default?: boolean } | null;
  web_login_managed: boolean;
  web_login_auto: boolean; // the manager gives it a login by itself when it has none
  auth_result: Record<string, unknown> | null;
  lock?: { held: boolean; who?: string; since?: string; heartbeat?: string; host?: string } | null; // retained state/lock: the bench lock
  lock_stale?: boolean;
  pins: PinsState | null; // retained state/pins — the map as the board booted it
}

/** <id>/state/pins (pins.c pins_publish_state, #84): the boot snapshot —
 *  mapped slots only; ok=false = refused or a duplicate at boot. */
export interface PinsState {
  v: number;
  migrated: boolean;
  slots: { s: string; fn: string; inv: number; pwr: number; ok: boolean; w: number }[];
  xp: { k: number; type: string; addr: number; st: string; park?: number }[];
  w: number; // map-level warnings (PM_W_PUMP_MAX_ON)
}

export interface EnrollPending {
  device_id: string;
  cn: string;
  reason: string | null;
  pubkey_fp: string;
  created_at: string;
}

export interface PhotoRow {
  id: number;
  device_id: string;
  seq: number | null;
  day: string;
  trigger: string;
  size: number;
  url: string;
  created_at: string;
  taken_at: string;
  cap: string | null; // the board's own caption (date · trigger · RSSI · hPa · AGC), when it sent one
  deletable: boolean; // its device is in CB_UI_DANGER_DEVICES
}

/** <id>/diag/charger (fw #168): null = no valid ADC reading, never 0. */
export interface Charger {
  input?: string; pg?: boolean; vbus_stat?: number; chg?: string; bat_present?: boolean;
  fault0?: number; fault1?: number; adc_ok?: boolean;
  vbus_mv?: number | null; ibus_ma?: number | null; vbat_mv?: number | null;
  ibat_ma?: number | null; vsys_mv?: number | null; tdie_c?: number | null;
}

/** <id>/diag/i2c (fw #176). busN null = that bus is not wired. */
export interface I2cChip { id: string; a: string; n: string; ok: boolean }
export interface I2cBus { sda?: number; scl?: number; ack?: string[]; chips?: I2cChip[] }
export interface I2c { bus0?: I2cBus | null; bus1?: I2cBus | null }

export interface CoreDumpInfo {
  status: string; // requested | undecodable | not-reported | report-failed | erase-pending | erased
  detail: string;
  sha: string;
  size: number;
  task: string;
  reason: string;
  frames: { fn: string; file: string; line: number; addr: string }[];
  release: string;
  event_id: string;
  updated_at: string;
}

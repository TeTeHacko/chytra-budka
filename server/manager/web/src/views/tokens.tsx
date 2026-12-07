import { useEffect, useState } from "preact/hooks";
import { api, ApiError } from "../api";
import { t } from "../i18n";
import { devices, showToast } from "../store";
import { ConfirmButton } from "./confirm";

interface Tok {
  id: string; name: string; owner: string; scope: "read" | "control";
  devices: string[] | null; created_at: string; expires_at: string;
  last_used_at: string | null; status: "active" | "revoked" | "expired"; mine?: boolean;
}
interface TokList { enabled: boolean; max_days: number; default_days: number; tokens: Tok[] }
interface AuditRow {
  id: number; ts: string; actor_kind: string; actor: string; ip: string | null;
  operation: string; device_id: string | null; result: string; detail: Record<string, unknown> | null;
}

const day = (iso: string | null) => (iso ? iso.slice(0, 10) : "—");
const when = (iso: string) => iso.slice(0, 16).replace("T", " ");

/** API tokens (#141): issued and revoked here, only from a logged-in browser
 *  session. The secret is shown once. */
export function TokensView() {
  const [data, setData] = useState<TokList | null>(null);
  const [audit, setAudit] = useState<AuditRow[]>([]);
  const [fresh, setFresh] = useState<string | null>(null);
  const [name, setName] = useState("");
  const [scope, setScope] = useState<"read" | "control">("read");
  const [days, setDays] = useState("");
  const [picked, setPicked] = useState<string[]>([]); // empty = every device
  const [busy, setBusy] = useState(false);

  const load = () => {
    api.get<TokList>("/api/tokens").then(setData).catch(() => undefined);
    api.get<AuditRow[]>("/api/audit?limit=100").then(setAudit).catch(() => undefined);
  };
  useEffect(load, []);

  const create = async (e: Event) => {
    e.preventDefault();
    setBusy(true);
    try {
      const r = await api.post<Tok & { token: string }>("/api/tokens", {
        name: name.trim(), scope,
        devices: picked.length ? picked : null,
        days: days ? Number(days) : null,
      });
      setFresh(r.token);
      setName(""); setDays(""); setPicked([]);
      load();
    } catch (err) {
      const d = err instanceof ApiError ? (err.body as { detail?: unknown })?.detail : null;
      showToast(`${t("Nepovedlo se", "Failed")}: ${typeof d === "string" ? d : err instanceof ApiError ? err.status : err}`);
    } finally {
      setBusy(false);
    }
  };
  const revokeAll = async () => {
    try {
      const r = await api.post<{ revoked: number }>("/api/tokens/revoke-all", {});
      showToast(t(`Zrušeno tokenů: ${r.revoked}`, `Tokens revoked: ${r.revoked}`));
      load();
    } catch {
      showToast(t("Zrušení selhalo", "Revoke failed"));
    }
  };
  const revoke = async (id: string) => {
    try {
      await api.del(`/api/tokens/${id}`);
      load();
    } catch {
      showToast(t("Zrušení selhalo", "Revoke failed"));
    }
  };

  if (!data) return <p class="muted center">{t("Načítám…", "Loading…")}</p>;
  const ids = devices.value.map((d) => d.device_id);
  const label = (id: string) => devices.value.find((d) => d.device_id === id)?.name || id;
  return (
    <div>
      <h1>{t("API tokeny", "API tokens")}</h1>
      <p class="muted">
        {t("Pro skripty a MCP. Token jde jen číst, nebo i ovládat vybrané budky; nikdy nesmaže, nerestartuje ani nemění piny a login. Platí nejvýš ",
           "For scripts and MCP. A token can only read, or also control the boards you pick; it can never delete, reboot or change pins or logins. Valid at most ")}
        {data.max_days} {t("dní, ", "days, ")}
        {t("zrušíš ho tady. Z veřejného internetu se nepřijímá.", "revoke it here. Not accepted from the public internet.")}
      </p>

      {fresh && (
        <div class="banner" role="status">
          <p><b>{t("Zkopíruj si token teď, podruhé ho neuvidíš:", "Copy the token now, it is not shown again:")}</b></p>
          <p><code class="token">{fresh}</code></p>
          <button onClick={() => navigator.clipboard?.writeText(fresh).then(() => showToast(t("Zkopírováno", "Copied")))}>
            {t("Kopírovat", "Copy")}
          </button>{" "}
          <button class="link" onClick={() => setFresh(null)}>{t("Skrýt", "Hide")}</button>
        </div>
      )}

      <h2>{t("Nový token", "New token")}</h2>
      <form class="tokform" onSubmit={create}>
        <label>{t("Název", "Name")}{" "}
          <input value={name} maxLength={64} required placeholder="ci-smoke"
                 onInput={(e: Event) => setName((e.target as HTMLInputElement).value)} />
        </label>
        <label>{t("Práva", "Scope")}{" "}
          <select value={scope} onChange={(e: Event) => setScope((e.target as HTMLSelectElement).value as "read" | "control")}>
            <option value="read">{t("jen čtení", "read only")}</option>
            <option value="control">{t("čtení + ovládání", "read + control")}</option>
          </select>
        </label>
        <label>{t("Platí dní", "Valid days")}{" "}
          <input type="number" min={1} max={data.max_days} value={days} placeholder={String(data.default_days)}
                 onInput={(e: Event) => setDays((e.target as HTMLInputElement).value)} />
        </label>
        <fieldset>
          <legend>{t("Budky (nic = všechny)", "Boards (none = all)")}</legend>
          {ids.map((id) => (
            <label class="inline">
              <input type="checkbox" checked={picked.includes(id)}
                     onChange={() => setPicked(picked.includes(id) ? picked.filter((x) => x !== id) : [...picked, id])} />
              {" "}{label(id)}
            </label>
          ))}
        </fieldset>
        <button type="submit" disabled={busy || !name.trim()}>{t("Vytvořit", "Create")}</button>
      </form>

      <h2>{t("Vydané tokeny", "Issued tokens")}</h2>
      {data.tokens.some((k) => k.mine && k.status === "active") && (
        <p>
          <ConfirmButton question={t("Zrušit všechny tvoje aktivní tokeny?", "Revoke all your active tokens?")}
                         yes={t("Zrušit vše", "Revoke all")} onYes={revokeAll}>
            {t("zrušit všechny moje tokeny", "revoke all my tokens")}
          </ConfirmButton>
        </p>
      )}
      <div class="scroll-x">
        <table class="kv">
          <thead>
            <tr><th>{t("Název", "Name")}</th><th>{t("Práva", "Scope")}</th><th>{t("Budky", "Boards")}</th>
                <th>{t("Vlastník", "Owner")}</th><th>{t("Platí do", "Expires")}</th>
                <th>{t("Naposledy", "Last used")}</th><th>{t("Stav", "Status")}</th><th /></tr>
          </thead>
          <tbody>
            {data.tokens.map((k) => (
              <tr>
                <td>{k.name} <span class="muted"><code>{k.id}</code></span></td>
                <td>{k.scope}</td>
                <td>{k.devices ? k.devices.map(label).join(", ") : t("všechny", "all")}</td>
                <td>{k.owner}</td>
                <td>{day(k.expires_at)}</td>
                <td>{day(k.last_used_at)}</td>
                <td><span class={`pill ${k.status === "active" ? "ok" : "err"}`}>{k.status}</span></td>
                <td>
                  {k.status === "active" && (
                    <ConfirmButton question={t(`Zrušit token ${k.name}?`, `Revoke token ${k.name}?`)}
                                   yes={t("Zrušit", "Revoke")} onYes={() => revoke(k.id)}>
                      {t("zrušit", "revoke")}
                    </ConfirmButton>
                  )}
                </td>
              </tr>
            ))}
            {!data.tokens.length && <tr><td colSpan={8} class="muted">{t("Žádné tokeny.", "No tokens.")}</td></tr>}
          </tbody>
        </table>
      </div>

      <h2>{t("Audit", "Audit")}</h2>
      <div class="scroll-x">
        <table class="kv">
          <thead>
            <tr><th>{t("Kdy", "When")}</th><th>{t("Kdo", "Who")}</th><th>{t("Co", "What")}</th>
                <th>{t("Budka", "Board")}</th><th>{t("Výsledek", "Result")}</th><th>IP</th></tr>
          </thead>
          <tbody>
            {audit.map((r) => (
              <tr>
                <td class="nowrap">{when(r.ts)}</td>
                <td>{r.actor}</td>
                <td>{r.operation}{r.detail ? <span class="muted"> {JSON.stringify(r.detail)}</span> : null}</td>
                <td>{r.device_id ?? "—"}</td>
                <td>{r.result}</td>
                <td class="muted">{r.ip ?? "—"}</td>
              </tr>
            ))}
            {!audit.length && <tr><td colSpan={6} class="muted">{t("Zatím nic.", "Nothing yet.")}</td></tr>}
          </tbody>
        </table>
      </div>
    </div>
  );
}

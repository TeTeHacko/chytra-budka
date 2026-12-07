import { useState } from "preact/hooks";
import { api, ApiError } from "../api";
import { t } from "../i18n";
import { auth, connectWs, refreshAuth, refreshDevices } from "../store";
import logoFull from "../logo-full.svg"; // the boot-screen logo with its lettering (#90)

export function LoginView() {
  const mode = auth.value?.mode ?? "password";
  const [password, setPassword] = useState("");
  const [error, setError] = useState<string | null>(null);
  const [busy, setBusy] = useState(false);

  const submit = async (e: Event) => {
    e.preventDefault();
    setBusy(true);
    setError(null);
    try {
      await api.post("/api/login", { password });
      await refreshAuth();
      await refreshDevices();
      connectWs();
    } catch (err) {
      setError(err instanceof ApiError && err.status === 401
        ? t("Špatné heslo", "Wrong password") : t("Přihlášení selhalo", "Login failed"));
    } finally {
      setBusy(false);
    }
  };

  return (
    <div class="login">
      <h1><img class="logo-full" src={logoFull} alt="Chytrá Budka" /></h1>
      {mode === "oidc" ? (
        // the hash (#/device/cb-…) the user came for must survive the IdP round trip (#74)
        <a class="btn" href={`/auth/oidc/login?next=${encodeURIComponent(location.hash.slice(1))}`}>
          {t("Přihlásit přes SSO", "Log in with SSO")}
        </a>
      ) : (
        <form onSubmit={submit}>
          <input
            type="password"
            placeholder={t("heslo operátora", "operator password")}
            value={password}
            onInput={(e: Event) => setPassword((e.target as HTMLInputElement).value)}
            autofocus
          />
          <button type="submit" disabled={busy || !password}>{t("Přihlásit", "Log in")}</button>
        </form>
      )}
      {error && <p class="err">{error}</p>}
    </div>
  );
}

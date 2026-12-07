"""Runtime configuration — env-first (12-factor), secrets via *_FILE mounts.

Every knob is a CB_* environment variable so the same image runs under
docker compose, Portainer and k8s without a config file. Secret material is
never passed as an env value: pass a path in CB_*_FILE and the value is read
from the mounted file.
"""

from __future__ import annotations

from functools import lru_cache
from pathlib import Path

from pydantic_settings import BaseSettings, SettingsConfigDict


class Settings(BaseSettings):
    model_config = SettingsConfigDict(env_prefix="CB_", extra="ignore")

    db_url: str = "sqlite+aiosqlite:////data/budka.db"
    # The running build (#128): image env from the Dockerfile's build args.
    build_sha: str = "dev"
    build_time: str = ""

    # --- MQTT (service account on the internal listener) ---
    mqtt_host: str = "mosquitto"
    mqtt_port: int = 1883
    mqtt_username: str = "svc-manager"
    mqtt_password_file: Path = Path("/secrets/svc_manager_pass")

    # --- photo archive ---
    archive_root: Path = Path("/photos")
    retention_days: int = 90

    # --- config write echo-wait ---
    echo_timeout_s: float = 6.0

    # --- enrollment CA ---
    enroll_mode: str = "https"  # off | https
    ca_cert_file: Path = Path("/secrets/sub_ca_budka.pem")
    ca_key_file: Path = Path("/secrets/sub_ca_budka.key")
    # Further sub-CAs (one per extra set of local domains), comma-separated.
    # Each entry is "<cert>:<key>", or just "<cert>" with the key next to it
    # under a .key suffix ("/secrets/x.pem" -> "/secrets/x.key").
    ca_extra_certs: str = ""
    enroll_validity_days: int = 90
    enroll_suffixes: str = ".lan,.lan,.local"
    enroll_retry_after_s: int = 60  # Retry-After for 202 pending responses
    enroll_max_per_hour: int = 3  # per-CN issuance rate limit
    # Device IDs allowed to re-key without a fresh operator approval. Meant for
    # bench boards: the HIL suite factory-resets them on every run, which wipes
    # the NVS key, and they are physically in reach. Empty = every re-key waits
    # for an operator (the safe default for anything deployed).
    enroll_trusted_devices: str = ""

    # --- OTA artifact store ---
    ota_dir: Path = Path("/ota")
    ota_token_file: Path = Path("/secrets/ota_token")
    # Coredump collector (#214). The DSN file holds the GlitchTip DSN (a secret);
    # without it a dump is decoded and shown but kept on the board.
    coredump_auto: bool = True
    glitchtip_dsn_file: Path = Path("/secrets/glitchtip_dsn")
    # Boards whose dumps the collector leaves alone: the HIL benches make dumps on
    # purpose and check download/send/erase themselves (their own POST to the
    # ingest is still answered 202, then dropped).
    coredump_skip: str = "cb-ex01,cb-ex05"
    coredump_gdb: str = ""  # xtensa-esp-elf-gdb (no-python variant); "" = esp-coredump's default

    # --- device push ingest (phase 6) ---
    ingest_token_file: Path = Path("/secrets/ingest_token")

    # --- Prusa Connect remote webcam (#136) ---
    # The per-board camera token is entered in the manager UI and stored in the
    # DB (devices.prusa_token); it never leaves through the API.
    prusa_base_url: str = "https://camera-service.prusa3d.com"

    # --- operator auth ---
    auth_mode: str = "password"  # password | oidc | off
    operator_password_file: Path = Path("/secrets/operator_password")
    session_secret_file: Path = Path("/secrets/session_secret")
    session_ttl_s: int = 7 * 86400
    public_base_url: str = ""  # e.g. https://budka.example.com (OIDC redirect)
    oidc_issuer: str = ""  # e.g. https://kc.example.com/realms/main
    oidc_client_id: str = "budka"
    oidc_client_secret_file: Path = Path("/secrets/oidc_client_secret")
    oidc_scopes: str = "openid profile email"
    oidc_allowed_users: str = ""  # comma-separated allow-list; empty = all

    # API tokens (#141): off unless switched on here, and never in auth mode
    # "off" (no operator identity to own them). Tokens are only honoured from
    # these networks (the client address as uvicorn sees it, see #143).
    api_tokens: str = "off"  # on | off
    api_allow_nets: str = "10.0.0.0/8,172.16.0.0/12,192.168.0.0/16"
    api_token_default_days: int = 90
    api_token_max_days: int = 365
    audit_retention_days: int = 180
    audit_max_rows: int = 100_000

    @property
    def tokens_enabled(self) -> bool:
        return self.api_tokens.strip().lower() == "on" and self.auth_mode != "off"

    # Devices the operator may run destructive commands on (factory/config
    # reset, cert re-enroll, WiFi/endpoint change, OLED logo overwrite):
    # comma-separated device ids, "*" = all. Empty (default) = none — the API
    # refuses them with 403 and the UI does not offer them.
    ui_danger_devices: str = ""

    # Give every board without a web login one (cmd/auth, random per board,
    # remembered here) as soon as it is online. Skip list: boards that manage
    # their login themselves — the HIL bench (factory-reset every run).
    web_login_auto: bool = True
    web_login_auto_skip: str = ""

    @property
    def web_login_skip_set(self) -> set[str]:
        return {d.strip() for d in self.web_login_auto_skip.split(",") if d.strip()}

    def danger_allowed(self, device_id: str) -> bool:
        ids = {d.strip() for d in self.ui_danger_devices.split(",") if d.strip()}
        return "*" in ids or device_id in ids

    @property
    def oidc_allowed_users_list(self) -> tuple[str, ...]:
        return tuple(u.strip() for u in self.oidc_allowed_users.split(",") if u.strip())

    @property
    def ca_extra_pairs(self) -> tuple[tuple[Path, Path], ...]:
        pairs: list[tuple[Path, Path]] = []
        for entry in (e.strip() for e in self.ca_extra_certs.split(",")):
            if not entry:
                continue
            cert, _, key = entry.partition(":")
            pairs.append((Path(cert), Path(key) if key else Path(cert).with_suffix(".key")))
        return tuple(pairs)

    @property
    def enroll_suffix_tuple(self) -> tuple[str, ...]:
        return tuple(s.strip() for s in self.enroll_suffixes.split(",") if s.strip())

    @property
    def enroll_trusted_tuple(self) -> tuple[str, ...]:
        return tuple(d.strip() for d in self.enroll_trusted_devices.split(",") if d.strip())

    @property
    def coredump_skip_set(self) -> set[str]:
        return {d.strip() for d in self.coredump_skip.split(",") if d.strip()}

    def read_token(self, path: Path) -> str | None:
        try:
            return path.read_text().strip() or None
        except OSError:
            return None


@lru_cache
def get_settings() -> Settings:
    return Settings()

/* i18n.c — see i18n.h. Translation table + current-language accessor.
 *
 * Strings are raw UTF-8 (every web page declares charset=utf-8). Symbols and
 * emoji use numeric/named HTML entities (&#…; / &mdash; / &larr; …) so glyphs
 * render regardless of client font coverage and the source stays unambiguous.
 * _FMT strings are printf templates: keep the same %-specifier set AND order
 * across languages (ESP picolibc has no positional %N$ — reorder = stack read). */

#include "i18n.h"

#include <stdatomic.h>
#include <stddef.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "i18n";

const char *const I18N_LANG_NAMES[LANG_COUNT] = {
    [LANG_CS] = "Čeština",
    [LANG_EN] = "English",
};

static const char *const MSG[LANG_COUNT][STR_COUNT] = {
    [LANG_CS] = {
        [STR_NAV_PHOTO] = "foto", [STR_NAV_CAPTURE] = "vyfotit",
        [STR_NAV_STREAM] = "stream", [STR_NAV_SELFTEST] = "selftest",
        [STR_NAV_HOME] = "Domů", [STR_NAV_GALLERY] = "Galerie",
        [STR_ACTIONS] = "Akce", [STR_BTN_OTA] = "OTA check",
        [STR_BTN_REBOOT] = "Restart", [STR_BTN_RESET_CFG] = "Reset nastavení",
        [STR_BTN_FACTORY] = "Factory reset",
        [STR_CONFIRM_REBOOT] = "Restartovat?",
        [STR_CONFIRM_RESET_CFG] = "Reset nastavení na výchozí?",
        [STR_CONFIRM_FACTORY] = "FACTORY RESET (cfg+TLS+WiFi)?",
        [STR_SETTINGS] = "Nastavení", [STR_BTN_SAVE_SETTINGS] = "Uložit nastavení", [STR_BTN_KNOB_DEFAULT] = "Výchozí", [STR_CFG_ONLY_CHANGED] = "jen změněné", [STR_CFG_NONE_CHANGED] = "Nic se neliší od výchozích hodnot.",
        [STR_WIFI_STA] = "WiFi (stanice)", [STR_LBL_SSID] = "SSID:",
        [STR_LBL_PASS] = "Heslo:",
        [STR_BTN_STA_SAVE] = "Uložit &amp; přepnout na STA + restart",
        [STR_CONFIRM_STA_SAVE] = "Uložit WiFi a přepnout na STA mode + restart?",
        [STR_AP_SECTION] = "AP (záchranný)", [STR_LBL_AP_SSID] = "AP SSID:",
        [STR_LBL_AP_PASS] = "AP heslo (prázdné = výchozí „chytrabudka“):",
        [STR_BTN_AP_SAVE] = "Uložit AP &amp; zapnout AP-only + restart",
        [STR_CONFIRM_AP_SAVE] = "Uložit AP a zapnout AP-only? STA/MQTT se vypne, zpět jen přes tuto stránku nebo BOOT.",
        [STR_AUTH_SECTION] = "Přihlášení správce (web)",
        [STR_LBL_AUTH_USER] = "Uživatel:",
        [STR_LBL_AUTH_PASS] = "Heslo (uživatel i heslo prázdné = bez přihlášení):",
        [STR_LBL_AUTH_PASS2] = "Heslo znovu (kontrola):",
        [STR_BTN_AUTH_SAVE] = "Uložit přihlášení (platí ihned)",
        [STR_CONFIRM_AUTH_SAVE] = "Změnit přihlašovací údaje web administrace?",
        [STR_BTN_WIFI_SCAN] = "&#128246; Vyhledat WiFi",
        [STR_SCAN_TITLE] = "Dostupné WiFi sítě",
        [STR_SCAN_NONE] = "Žádné sítě nenalezeny.",
        [STR_SCAN_UNAVAIL] = "Scan není dostupný v tomto režimu (zadejte SSID ručně).",
        [STR_SCAN_SIGNAL] = "signál",
        [STR_LBL_MIC_GAIN] = "Zesílení",
        [STR_WARN_AP_DEFAULT] = "AP běží na výchozím hesle (chytrabudka) — změňte ho v sekci AP níže.",
        [STR_WARN_AUTH_DEFAULT] = "Web administrace má slabé výchozí heslo „cb“ — nastavte vlastní.",
        [STR_WARN_AUTH_OFF] = "Web budky nemá přihlášení — kdokoli na síti uvidí stream, mikrofon i nastavení.",
        [STR_CFG_LOCKED] = "Nastavení je dostupné, až bude mít budka přihlášení — bez něj by je mohl měnit kdokoli na síti.",
        [STR_CFG_LOCKED_MGR] = "Nastavte ho v manageru: budka → Ovládání → Login webu budky.",
        [STR_CFG_LOCKED_AP] = "Nebo přes záchranný AP portál, který budka otevře, když se nedostane na svou WiFi (a po factory resetu) — tam je nastavení přístupné.",
        [STR_R_OTA_STARTED] = "OTA check spuštěn.", [STR_R_REBOOTING] = "Restartuji&hellip;",
        [STR_R_CFG_RESET] = "Nastavení resetováno, restartuji&hellip;",
        [STR_R_FACTORY] = "Factory reset, restartuji&hellip;",
        [STR_R_UNKNOWN_CMD] = "Neznámý příkaz.",
        [STR_R_WIFI_SAVED] = "WiFi uloženo, přepínám na STA mode + restart&hellip;",
        [STR_R_WIFI_BAD] = "Neplatné WiFi údaje.",
        [STR_R_AP_SAVED] = "AP uloženo, zapínám AP-only + restart&hellip;",
        [STR_R_AP_BAD] = "Neplatné AP údaje.",
        [STR_R_AUTH_SAVED] = "Přihlášení správce uloženo (platí od dalšího požadavku).",
        [STR_R_AUTH_BAD] = "Neplatný uživatel/heslo (oba 1&ndash;31 / 1&ndash;63 znaků).",
        [STR_R_AUTH_MISMATCH] = "Hesla se neshodují.",
        [STR_R_AUTH_WEAK] = "Slabé heslo — zvolte aspoň 6 znaků.",
        [STR_R_CFG_SAVED] = "Nastavení uloženo.", [STR_R_CFG_NOCHANGE] = "Nic ke změně.",
        [STR_BACK] = "&larr; zpět",
        [STR_HINT_QUALITY] = " <small>(4 = nejlepší/větší, 32 = horší/menší)</small>",
        [STR_WIFI_TITLE] = "&#128038; Chytrá Budka &mdash; WiFi setup",
        [STR_WIFI_SSID_LABEL] = "Síť (SSID)", [STR_WIFI_PASS_LABEL] = "Heslo",
        [STR_WIFI_SAVE_BTN] = "Uložit a restartovat",
        [STR_WIFI_HELP] = "Po uložení se budka restartuje a zkusí se připojit. Když se to nepodaří, za pár minut se tato síť znovu objeví.",
        [STR_WIFI_ADVANCED_LINK] = "&#9881; Pokročilé nastavení (AP, vše)",
        [STR_WIFI_BAD_CREDS] = "&#10060; Neplatné údaje (SSID 1&ndash;32 znaků, heslo prázdné nebo 8&ndash;63).",
        [STR_WIFI_SAVED_REBOOT] = "&#9989; Uloženo. Budka se restartuje a zkouší se připojit&hellip;",
        [STR_PH_SD_UNMOUNTED] = "SD karta není připojena.", [STR_PH_TITLE] = "Fotky na /sdcard",
        [STR_PH_OPENDIR_FAIL] = "opendir selhal",
        [STR_PH_EMPTY] = "Zatím žádné fotky.", [STR_PH_COUNT] = "fotek",
        [STR_PH_SHOWING] = "zobrazeno", [STR_PH_NEWER] = "&larr; novější",
        [STR_PH_OLDER] = "starší &rarr;",
        [STR_PH_ALL_DAYS] = "&larr; všechny dny",
        [STR_PH_ROOT_BUCKET] = "Starší / neutříděné",
        [STR_PH_BOOT_BUCKET] = "Před synchronizací času",
        [STR_H_SELFTEST] = "Autotest", [STR_H_SENSORS] = "Senzory",
        [STR_H_STATUS] = "Stav", [STR_H_DIAGNOSTICS] = "Diagnostika",
        [STR_H_DEVICE] = "Zařízení", [STR_H_PINMAP] = "Mapa pinů",
        [STR_H_ENDPOINTS] = "Endpointy", [STR_H_LIVEMIC] = "Živý mikrofon",
        [STR_H_READY_ALL] = "vše připraveno", [STR_H_DEGRADED] = "některé senzory nezapojeny",
        [STR_ST_AP_MODE] = "AP režim (bez STA)", [STR_ST_ASSOC] = "připojeno",
        [STR_ST_NO_ASSOC] = "nepřipojeno", [STR_ST_NA_AP] = "n/a (AP režim)",
        [STR_ST_BROKER_OK] = "broker připojen", [STR_ST_DISCONNECTED] = "odpojeno",
        [STR_ST_OPEN] = "otevřeno", [STR_ST_CLOSED] = "zavřeno", [STR_ST_READY] = "připraveno",
        [STR_HP_CAPTURE] = "Vyfotit", [STR_HP_STREAM] = "Stream", [STR_HP_STOP] = "Stop",
        [STR_LBL_CAMERA] = "Kamera (OV3660)", [STR_LBL_MIC] = "Mikrofon (PDM)",
        [STR_LBL_AUDIO_TASK] = "Audio úloha (CPU1)", [STR_LBL_CAM_WORKER] = "Kamera worker (CPU1)",
        [STR_LBL_TRH0] = "Teplota/RH bus0 (SHT41)", [STR_LBL_TRH1] = "Teplota/RH bus1 (SHT41 bit-bang)",
        [STR_LBL_REED] = "Jazýčkový kontakt (dveře/víko)", [STR_LBL_BATTERY] = "Baterie (MAX17048)",
        [STR_LBL_SOLAR] = "Solární (INA226)",
        [STR_LBL_SONAR] = "Ultrazvuk (vzdálenost)", [STR_LBL_SOIL] = "Půdní vlhkost",
        [STR_LBL_CHARGER] = "Nabíječka", [STR_LBL_PUMP] = "Čerpadlo", [STR_LBL_WATER] = "Voda v kbelíku",
        [STR_ST_LOCKED] = "zablokováno", [STR_ST_RUNNING] = "běží", [STR_ST_EMPTY] = "prázdno",
        [STR_D_SCCB] = "SCCB neodpovídá", [STR_D_MIC_OK] = "snímá 16 kHz", [STR_D_MIC_NO] = "I²S bez dat",
        [STR_D_TASK_OK10] = "připnuto, prio 10", [STR_D_TASK_OK5] = "připnuto, prio 5",
        [STR_D_TASK_FAIL] = "xTaskCreate selhal", [STR_D_SD_FULL_FMT] = "%u%% plné (%llu / %llu MB)",
        [STR_D_SD_MOUNTED] = "/sdcard připojeno", [STR_D_NOT_MOUNTED] = "nepřipojeno",
        [STR_D_SHT_OK] = "0x44 ok", [STR_D_SHT0_NO] = "nezapojeno / bez odpovědi",
        [STR_D_SHT1_NO] = "nezapojeno (i2c1 volitelné)", [STR_D_PIR_ARMED_FMT] = "aktivní na GPIO%d",
        [STR_D_PIR_NOPIN] = "žádný pin (pin_<slot>=pir)", [STR_D_PIR_FLOAT_FMT] = "nezapojeno (GPIO%d plave)",
        [STR_D_REED_ARMED_FMT] = "aktivní na GPIO%d (%s)", [STR_D_REED_OFF] = "vypnuto (reed_enabled=OFF)",
        [STR_D_BAT_OK] = "0x36 měřič", [STR_D_BAT_NO] = "nezapojeno (USB napájení)",
        [STR_D_INA_OK] = "0x40 monitor", [STR_D_INA_NO] = "nezapojeno (volitelné)",
        [STR_S_TEMP0] = "Teplota (bus0)", [STR_S_HUM0] = "Vlhkost (bus0)",
        [STR_S_TEMP1] = "Teplota (bus1)", [STR_S_HUM1] = "Vlhkost (bus1)",
        [STR_S_BATT_SOC] = "Baterie SOC", [STR_S_BATT] = "Baterie", [STR_S_USB_POWER] = "USB napájení",
        [STR_S_MOTION] = "Pohybové události", [STR_S_BURSTS] = "Audio dávky",
        [STR_S_PHOTOS] = "Pořízené fotky", [STR_S_UPTIME] = "Doba běhu", [STR_S_MCU_TEMP] = "Teplota MCU",
        [STR_S_FREE_HEAP] = "Volná paměť", [STR_S_HEAP_MINEVER] = "min", [STR_S_HTTP_STACK] = "HTTP stack volný",
        [STR_S_SDCARD] = "SD karta", [STR_S_FREE] = "volných", [STR_S_EVENTS] = "událostí",
        [STR_DEV_ID] = "ID zařízení", [STR_DEV_VERSION] = "Verze", [STR_DEV_BUILT] = "Sestaveno",
        [STR_PM_FUNCTION] = "Funkce",
        [STR_EP_LASTJPG] = "poslední foto", [STR_EP_CAPTURE] = "pořídit foto",
        [STR_EP_PHOTO] = "syrové bajty fotky (bez HTML)", [STR_EP_PHOTOS] = "archiv fotek na SD",
        [STR_EP_MIC] = "živý mic stream (WAV)", [STR_EP_STREAM] = "živá kamera (MJPEG)",
        [STR_EP_SELFTEST] = "autotest periferií (JSON)", [STR_EP_I2C] = "živý sken I²C",
        [STR_EP_SHT1] = "jednorázové čtení bus1 SHT41", [STR_EP_MAX1] = "jednorázové čtení bus1 měřiče",
        [STR_EP_I2CDIAG] = "diagnostika bus1",
        [STR_VIEW_TITLE] = "Fotka", [STR_EXIF_META] = "EXIF metadata",
        [STR_DL_ORIGINAL] = "Stáhnout originál", [STR_NO_EXIF] = "Bez EXIF metadat",
        [STR_NO_CLOCK] = "bez hodin", [STR_HP_NOPHOTO] = "zatím žádná fotka",
        [STR_H_DEVTOOLS] = "Pro vývojáře — endpointy a ladicí nástroje",
        [STR_MIC_LISTEN] = "▶ Poslouchat živě", [STR_MIC_STOP] = "■ Zastavit",
        [STR_MIC_VOLUME] = "hlasitost", [STR_MIC_HINT] = "zastaví se, když stránku opustíte",
        [STR_HP_OPEN_LAST] = "otevřít poslední fotku",
        [STR_MIC_FAIL] = "nejde spustit — přihlaste se k budce (odkaz z manageru) a zkuste znovu",
        [STR_DEV_TOOLS] = "Nástroje",
        [STR_DEV_DESTRUCTIVE] = "Potenciálně destruktivní",
        [STR_DEV_SEND] = "Odeslat",
        [STR_DEV_STOP] = "Stop",
        [STR_DEV_RUN] = "Provést",
        [STR_DEV_SURE] = "Opravdu? Klikněte znovu",
        [STR_PINS_TITLE] = "Mapa pinů",
        [STR_PINS_HINT] = "Jen ke čtení — mapa platná od posledního startu (stejná data jako state/pins).",
        [STR_PINS_EDIT] = "Upravit v manageru: budka → záložka Piny",
        [STR_PINS_EMPTY] = "Žádný slot nemá přiřazenou funkci.",
        [STR_PINS_COL_SLOT] = "Slot",
        [STR_PINS_COL_FN] = "Funkce",
        [STR_PINS_COL_RAIL] = "Napájení",
        [STR_PINS_COL_STATE] = "Stav",
        [STR_PINS_XP] = "Expandery",
        [STR_PINS_NO_XP] = "Žádný expander není nastaven.",
        [STR_PINS_MAPWARN] = "Varování mapy",
    },
    [LANG_EN] = {
        [STR_NAV_PHOTO] = "photo", [STR_NAV_CAPTURE] = "capture",
        [STR_NAV_STREAM] = "stream", [STR_NAV_SELFTEST] = "selftest",
        [STR_NAV_HOME] = "Home", [STR_NAV_GALLERY] = "Gallery",
        [STR_ACTIONS] = "Actions", [STR_BTN_OTA] = "OTA check",
        [STR_BTN_REBOOT] = "Reboot", [STR_BTN_RESET_CFG] = "Reset config",
        [STR_BTN_FACTORY] = "Factory reset",
        [STR_CONFIRM_REBOOT] = "Reboot?",
        [STR_CONFIRM_RESET_CFG] = "Reset settings to defaults?",
        [STR_CONFIRM_FACTORY] = "FACTORY RESET (cfg+TLS+WiFi)?",
        [STR_SETTINGS] = "Settings", [STR_BTN_SAVE_SETTINGS] = "Save settings", [STR_BTN_KNOB_DEFAULT] = "Default", [STR_CFG_ONLY_CHANGED] = "only changed", [STR_CFG_NONE_CHANGED] = "Nothing differs from the defaults.",
        [STR_WIFI_STA] = "WiFi (station)", [STR_LBL_SSID] = "SSID:",
        [STR_LBL_PASS] = "Password:",
        [STR_BTN_STA_SAVE] = "Save &amp; switch to STA + reboot",
        [STR_CONFIRM_STA_SAVE] = "Save WiFi and switch to STA mode + reboot?",
        [STR_AP_SECTION] = "AP (recovery)", [STR_LBL_AP_SSID] = "AP SSID:",
        [STR_LBL_AP_PASS] = "AP password (empty = default \"chytrabudka\"):",
        [STR_BTN_AP_SAVE] = "Save AP &amp; enable AP-only + reboot",
        [STR_CONFIRM_AP_SAVE] = "Save AP and enable AP-only? STA/MQTT will stop; return only via this page or BOOT.",
        [STR_AUTH_SECTION] = "Web admin login",
        [STR_LBL_AUTH_USER] = "Username:",
        [STR_LBL_AUTH_PASS] = "Password (both user and password empty = no login):",
        [STR_LBL_AUTH_PASS2] = "Password again (confirm):",
        [STR_BTN_AUTH_SAVE] = "Save admin login (applies immediately)",
        [STR_CONFIRM_AUTH_SAVE] = "Change the web-admin login credentials?",
        [STR_BTN_WIFI_SCAN] = "&#128246; Scan WiFi",
        [STR_SCAN_TITLE] = "Available WiFi networks",
        [STR_SCAN_NONE] = "No networks found.",
        [STR_SCAN_UNAVAIL] = "Scan unavailable in this mode (enter SSID manually).",
        [STR_SCAN_SIGNAL] = "signal",
        [STR_LBL_MIC_GAIN] = "Gain",
        [STR_WARN_AP_DEFAULT] = "AP is on the default password (chytrabudka) — change it in the AP section below.",
        [STR_WARN_AUTH_DEFAULT] = "Web admin has the weak default password \"cb\" — set your own.",
        [STR_WARN_AUTH_OFF] = "The board's web UI has no login — anyone on the network can see the stream, the microphone and the settings.",
        [STR_CFG_LOCKED] = "Settings open once the board has a login — without one anybody on the network could change them.",
        [STR_CFG_LOCKED_MGR] = "Set it in the manager: board → Controls → Board web login.",
        [STR_CFG_LOCKED_AP] = "Or through the recovery AP portal the board opens when it cannot reach its WiFi (and after a factory reset) — settings are reachable there.",
        [STR_R_OTA_STARTED] = "OTA check started.", [STR_R_REBOOTING] = "Rebooting&hellip;",
        [STR_R_CFG_RESET] = "Settings reset, rebooting&hellip;",
        [STR_R_FACTORY] = "Factory reset, rebooting&hellip;",
        [STR_R_UNKNOWN_CMD] = "Unknown command.",
        [STR_R_WIFI_SAVED] = "WiFi saved, switching to STA mode + reboot&hellip;",
        [STR_R_WIFI_BAD] = "Invalid WiFi credentials.",
        [STR_R_AP_SAVED] = "AP saved, enabling AP-only + reboot&hellip;",
        [STR_R_AP_BAD] = "Invalid AP credentials.",
        [STR_R_AUTH_SAVED] = "Web-admin login saved (effective from the next request).",
        [STR_R_AUTH_BAD] = "Invalid username/password (both 1&ndash;31 / 1&ndash;63 chars).",
        [STR_R_AUTH_MISMATCH] = "Passwords don't match.",
        [STR_R_AUTH_WEAK] = "Weak password — choose at least 6 characters.",
        [STR_R_CFG_SAVED] = "Settings saved.", [STR_R_CFG_NOCHANGE] = "Nothing to change.",
        [STR_BACK] = "&larr; back",
        [STR_HINT_QUALITY] = " <small>(4 = best/larger, 32 = worse/smaller)</small>",
        [STR_WIFI_TITLE] = "&#128038; Chytrá Budka &mdash; WiFi setup",
        [STR_WIFI_SSID_LABEL] = "Network (SSID)", [STR_WIFI_PASS_LABEL] = "Password",
        [STR_WIFI_SAVE_BTN] = "Save and reboot",
        [STR_WIFI_HELP] = "After saving, the box reboots and tries to connect. If it fails, this network reappears in a few minutes.",
        [STR_WIFI_ADVANCED_LINK] = "&#9881; Advanced settings (AP, all)",
        [STR_WIFI_BAD_CREDS] = "&#10060; Invalid credentials (SSID 1&ndash;32 chars, password empty or 8&ndash;63).",
        [STR_WIFI_SAVED_REBOOT] = "&#9989; Saved. The box is rebooting and trying to connect&hellip;",
        [STR_PH_SD_UNMOUNTED] = "SD card not mounted.", [STR_PH_TITLE] = "Photos on /sdcard",
        [STR_PH_OPENDIR_FAIL] = "opendir failed",
        [STR_PH_EMPTY] = "No photos yet.", [STR_PH_COUNT] = "photo(s)",
        [STR_PH_SHOWING] = "showing", [STR_PH_NEWER] = "&larr; newer",
        [STR_PH_OLDER] = "older &rarr;",
        [STR_PH_ALL_DAYS] = "&larr; all days",
        [STR_PH_ROOT_BUCKET] = "Older / unsorted",
        [STR_PH_BOOT_BUCKET] = "Before clock sync",
        [STR_H_SELFTEST] = "Self-test", [STR_H_SENSORS] = "Sensors",
        [STR_H_STATUS] = "Status", [STR_H_DIAGNOSTICS] = "Diagnostics",
        [STR_H_DEVICE] = "Device", [STR_H_PINMAP] = "Pin map",
        [STR_H_ENDPOINTS] = "Endpoints", [STR_H_LIVEMIC] = "Live mic",
        [STR_H_READY_ALL] = "everything ready", [STR_H_DEGRADED] = "some sensors not wired",
        [STR_ST_AP_MODE] = "AP mode (no STA)", [STR_ST_ASSOC] = "associated",
        [STR_ST_NO_ASSOC] = "no association", [STR_ST_NA_AP] = "n/a (AP mode)",
        [STR_ST_BROKER_OK] = "broker connected", [STR_ST_DISCONNECTED] = "disconnected",
        [STR_ST_OPEN] = "open", [STR_ST_CLOSED] = "closed", [STR_ST_READY] = "ready",
        [STR_HP_CAPTURE] = "Capture", [STR_HP_STREAM] = "Stream", [STR_HP_STOP] = "Stop",
        [STR_LBL_CAMERA] = "Camera (OV3660)", [STR_LBL_MIC] = "Microphone (PDM)",
        [STR_LBL_AUDIO_TASK] = "Audio task (CPU1)", [STR_LBL_CAM_WORKER] = "Camera worker (CPU1)",
        [STR_LBL_TRH0] = "Temp/RH bus0 (SHT41)", [STR_LBL_TRH1] = "Temp/RH bus1 (SHT41 bit-bang)",
        [STR_LBL_REED] = "Reed (door/lid)", [STR_LBL_BATTERY] = "Battery (MAX17048)",
        [STR_LBL_SOLAR] = "Solar (INA226)",
        [STR_LBL_SONAR] = "Ultrasonic (distance)", [STR_LBL_SOIL] = "Soil moisture",
        [STR_LBL_CHARGER] = "Charger", [STR_LBL_PUMP] = "Pump", [STR_LBL_WATER] = "Water in bucket",
        [STR_ST_LOCKED] = "locked out", [STR_ST_RUNNING] = "running", [STR_ST_EMPTY] = "empty",
        [STR_D_SCCB] = "SCCB not responding", [STR_D_MIC_OK] = "16 kHz capturing", [STR_D_MIC_NO] = "I²S no data",
        [STR_D_TASK_OK10] = "pinned, prio 10", [STR_D_TASK_OK5] = "pinned, prio 5",
        [STR_D_TASK_FAIL] = "xTaskCreate failed", [STR_D_SD_FULL_FMT] = "%u%% full (%llu / %llu MB)",
        [STR_D_SD_MOUNTED] = "/sdcard mounted", [STR_D_NOT_MOUNTED] = "not mounted",
        [STR_D_SHT_OK] = "0x44 ready", [STR_D_SHT0_NO] = "not wired or no response",
        [STR_D_SHT1_NO] = "not wired (i2c1 pair optional)", [STR_D_PIR_ARMED_FMT] = "armed on GPIO%d",
        [STR_D_PIR_NOPIN] = "no pin assigned (pin_<slot>=pir)", [STR_D_PIR_FLOAT_FMT] = "not wired (GPIO%d floating)",
        [STR_D_REED_ARMED_FMT] = "armed on GPIO%d (%s)", [STR_D_REED_OFF] = "disabled (reed_enabled=OFF)",
        [STR_D_BAT_OK] = "0x36 fuel gauge", [STR_D_BAT_NO] = "not wired (USB power)",
        [STR_D_INA_OK] = "0x40 monitor", [STR_D_INA_NO] = "not wired (optional)",
        [STR_S_TEMP0] = "Temperature (bus0)", [STR_S_HUM0] = "Humidity (bus0)",
        [STR_S_TEMP1] = "Temperature (bus1)", [STR_S_HUM1] = "Humidity (bus1)",
        [STR_S_BATT_SOC] = "Battery SOC", [STR_S_BATT] = "Battery", [STR_S_USB_POWER] = "USB power",
        [STR_S_MOTION] = "Motion events", [STR_S_BURSTS] = "Audio bursts",
        [STR_S_PHOTOS] = "Photo captures", [STR_S_UPTIME] = "Uptime", [STR_S_MCU_TEMP] = "MCU temperature",
        [STR_S_FREE_HEAP] = "Free heap", [STR_S_HEAP_MINEVER] = "min ever", [STR_S_HTTP_STACK] = "HTTP task stack free",
        [STR_S_SDCARD] = "SD card", [STR_S_FREE] = "free", [STR_S_EVENTS] = "events",
        [STR_DEV_ID] = "Device ID", [STR_DEV_VERSION] = "Version", [STR_DEV_BUILT] = "Built",
        [STR_PM_FUNCTION] = "Function",
        [STR_EP_LASTJPG] = "last captured photo", [STR_EP_CAPTURE] = "trigger fresh photo",
        [STR_EP_PHOTO] = "raw photo bytes (no HTML)", [STR_EP_PHOTOS] = "browse SD card photo archive",
        [STR_EP_MIC] = "live mic stream (WAV, chunked)", [STR_EP_STREAM] = "live camera (MJPEG)",
        [STR_EP_SELFTEST] = "peripheral self-test (JSON)", [STR_EP_I2C] = "live I²C bus scan",
        [STR_EP_SHT1] = "on-demand bus1 SHT41 read", [STR_EP_MAX1] = "on-demand bus1 fuel-gauge read",
        [STR_EP_I2CDIAG] = "bus1 line + reinit diag",
        [STR_VIEW_TITLE] = "Photo", [STR_EXIF_META] = "EXIF metadata",
        [STR_DL_ORIGINAL] = "Download original", [STR_NO_EXIF] = "No EXIF metadata",
        [STR_NO_CLOCK] = "no clock", [STR_HP_NOPHOTO] = "no photo yet",
        [STR_H_DEVTOOLS] = "For developers — endpoints and debug tools",
        [STR_MIC_LISTEN] = "▶ Listen live", [STR_MIC_STOP] = "■ Stop",
        [STR_MIC_VOLUME] = "volume", [STR_MIC_HINT] = "stops when you leave the page",
        [STR_HP_OPEN_LAST] = "open the last photo",
        [STR_MIC_FAIL] = "can't start — log in to the board (the manager's link) and try again",
        [STR_DEV_TOOLS] = "Tools",
        [STR_DEV_DESTRUCTIVE] = "Potentially destructive",
        [STR_DEV_SEND] = "Send",
        [STR_DEV_STOP] = "Stop",
        [STR_DEV_RUN] = "Run",
        [STR_DEV_SURE] = "Sure? Click again",
        [STR_PINS_TITLE] = "Pin map",
        [STR_PINS_HINT] = "Read-only — the map in effect since the last boot (the same data as state/pins).",
        [STR_PINS_EDIT] = "Edit in the manager: board → Pins tab",
        [STR_PINS_EMPTY] = "No slot has a function assigned.",
        [STR_PINS_COL_SLOT] = "Slot",
        [STR_PINS_COL_FN] = "Function",
        [STR_PINS_COL_RAIL] = "Supply",
        [STR_PINS_COL_STATE] = "State",
        [STR_PINS_XP] = "Expanders",
        [STR_PINS_NO_XP] = "No expander is configured.",
        [STR_PINS_MAPWARN] = "Map warnings",
    },
};

_Static_assert(sizeof(MSG) / sizeof(MSG[0]) == LANG_COUNT, "MSG row count != LANG_COUNT");
_Static_assert(sizeof(MSG[0]) / sizeof(MSG[0][0]) == STR_COUNT, "MSG col count != STR_COUNT");

static _Atomic i18n_lang_t s_lang = LANG_EN;  /* default until app_config seeds ui_lang */

/* Request override: valid only on the task that set it (the httpd task). */
static TaskHandle_t _Atomic s_req_task = NULL;
static _Atomic i18n_lang_t  s_req_lang = LANG_EN;

void i18n_set_lang(i18n_lang_t lang) {
    if (lang >= 0 && lang < LANG_COUNT) atomic_store(&s_lang, lang);
}

void i18n_set_request_lang(int lang) {
    if (lang < 0 || lang >= LANG_COUNT) {
        atomic_store(&s_req_task, NULL);
        return;
    }
    atomic_store(&s_req_lang, (i18n_lang_t)lang);
    atomic_store(&s_req_task, xTaskGetCurrentTaskHandle());
}

i18n_lang_t i18n_get_lang(void) {
    TaskHandle_t t = atomic_load(&s_req_task);
    if (t && t == xTaskGetCurrentTaskHandle()) return atomic_load(&s_req_lang);
    return atomic_load(&s_lang);
}

const char *tr_l(i18n_lang_t lang, i18n_str_t id) {
    if (id < 0 || id >= STR_COUNT) return "";
    if (lang < 0 || lang >= LANG_COUNT) lang = LANG_EN;
    const char *s = MSG[lang][id];
    if (!s) s = MSG[LANG_EN][id]; /* untranslated cell → English */
    return s ? s : "";
}
const char *tr(i18n_str_t id) { return tr_l(i18n_get_lang(), id); }

void i18n_init(void) {
    /* Dev safety net: a forgotten cell falls back to English at runtime; log it
     * once at boot so it's caught (mirrors app_config's NVS-key boot guard). */
    int missing = 0;
    for (int l = 0; l < LANG_COUNT; l++)
        for (int i = 0; i < STR_COUNT; i++)
            if (!MSG[l][i]) {
                ESP_LOGE(TAG, "missing translation: lang=%d id=%d", l, i);
                missing++;
            }
    if (missing) ESP_LOGE(TAG, "%d untranslated string(s) — falling back to EN", missing);
}

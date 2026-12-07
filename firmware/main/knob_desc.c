/* knob_desc.c — the knob descriptions (#187). See knob_desc.h.
 *
 * Write what the number MEANS and what its extremes do, in one or two
 * sentences; the label already names the knob. No double quotes or
 * backslashes (they would need JSON escaping): Czech uses „…“. */
#include "knob_desc.h"

#include <string.h>

static const knob_desc_t DESC[] = {
    /* ── mode + power ─────────────────────────────────────────────────── */
    {"power_profile",
     "Jak moc budka pracuje: max = stream i focení bez spánku, active = VAD + pohyb, eco = jen pohyb, "
     "sentinel = jen senzory, hibernate = hluboký spánek. auto volí podle baterie.",
     "How hard the box works: max = stream + capture, no sleep; active = VAD + motion; eco = motion only; "
     "sentinel = sensors only; hibernate = deep sleep. auto picks by battery."},
    {"tlm_max_s",
     "Jak často se posílá telemetrie v profilu max (sekundy).",
     "How often telemetry is sent in the max profile (seconds)."},
    {"tlm_mid_s",
     "Jak často se posílá telemetrie v profilech active a eco (sekundy).",
     "How often telemetry is sent in the active and eco profiles (seconds)."},
    {"tlm_low_s",
     "Jak často se posílá telemetrie v profilu sentinel (sekundy) — jen udržovací signál.",
     "How often telemetry is sent in the sentinel profile (seconds) — a keep-alive heartbeat."},
    {"wifi_listen_iv",
     "Kolik beaconů smí WiFi prospat, než se zeptá na data. Víc = menší spotřeba, ale příkazy dojdou "
     "později. Platí jen v úsporném režimu, po novém připojení.",
     "How many beacons the WiFi may doze through before checking for data. Higher = less power, but "
     "commands arrive later. Only in power save, after the next reconnect."},
    {"soc_max_en",
     "Profil auto přejde do max, když baterie stoupne na tuto úroveň.",
     "The auto profile enters max when the battery reaches this charge."},
    {"soc_act_en",
     "Profil auto přejde do active, když baterie stoupne na tuto úroveň.",
     "The auto profile enters active when the battery reaches this charge."},
    {"soc_eco_en",
     "Profil auto přejde do eco, když baterie stoupne na tuto úroveň; pod ní je sentinel.",
     "The auto profile enters eco at this charge; below it runs sentinel."},
    {"soc_hib_en",
     "Pod tímto nabitím profil auto uspí budku do hibernace. 0 = auto nikdy sám nehibernuje.",
     "Below this charge the auto profile hibernates the box. 0 = auto never hibernates by itself."},
    {"ds_sleep_s",
     "Hibernace: po jaké době se budka sama probudí, pošle data a zase usne.",
     "Hibernate: how long the box sleeps before it wakes on its own, reports and sleeps again."},
    {"ds_wake_s",
     "Hibernace: jak dlouho nejvýš zůstane vzhůru po probuzení časovačem.",
     "Hibernate: the longest the box stays awake after a timer wake."},
    {"ds_pir_win_s",
     "Hibernace: po probuzení pohybem zůstane vzhůru ještě tolik sekund po posledním pohybu.",
     "Hibernate: after a motion wake, stay awake this long after the last motion."},
    {"ds_pir_photo",
     "Hibernace: vyfotit při probuzení pohybem.",
     "Hibernate: take a photo on a motion wake."},
    {"ds_ota_every",
     "Hibernace: kontrolovat aktualizace nejvýš jednou za tolik hodin. 0 = při hibernaci nikdy.",
     "Hibernate: check for updates at most once per this many hours. 0 = never while hibernating."},
    {"ds_settle_ms",
     "Hibernace: nejdelší čekání na odeslání MQTT zpráv před usnutím.",
     "Hibernate: the longest wait for MQTT messages to go out before sleeping."},
    {"ota_min_soc",
     "Aktualizace jen při nabití baterie aspoň na tuto úroveň (ochrana před výpadkem při zápisu). "
     "Na napájení z USB neplatí. 0 = bez omezení.",
     "Update only when the battery is at least this charged (no brownout mid-write). Ignored on USB "
     "power. 0 = no limit."},
    {"ina_shunt_mohm",
     "Hodnota bočníku na modulu INA226: 10 pro LaskaKit (R010), 100 pro fialové moduly (R100). Špatná "
     "hodnota zkreslí proud a výkon, napětí ne.",
     "The INA226 module's shunt: 10 for LaskaKit (R010), 100 for the purple boards (R100). A wrong "
     "value scales current and power, not voltage."},
    {"bq_ichg_ma",
     "Nabíjecí proud článku (rev4). Zhruba polovina kapacity článku, u jednoho 18650 asi 1000 mA; firmware víc než 1200 mA nepustí.",
     "Cell charge current (rev4). About half the cell capacity, about 1000 mA for one 18650; the firmware caps it at 1200 mA."},
    {"bq_chg_allow",
     "Vypnuto = nabíjení je zakázané hned a i po restartu, ať detekce článku říká cokoli.",
     "Off = charging is stopped at once and stays off across reboots, whatever the cell detection says."},
    {"bat_cut_mv",
     "Pod tímto napětím článku budka hibernuje — jen když běží z baterie bez jiného napájení.",
     "Below this cell voltage the box hibernates — only when it runs on the battery with no other input."},
    {"mdns_enabled",
     "Budka odpovídá na cb-ID.local (ID = konec MAC) i v síti bez místního DNS (hotspot, cizí Wi-Fi). Doma netřeba.",
     "The box answers as cb-ID.local (ID = the MAC tail) on a network without local DNS (a hotspot, someone else's Wi-Fi). Not needed at home."},
    {"bat_wake_mv",
     "Z hibernace po odpojení se budka vrátí, až článek zase přesáhne toto napětí (nebo se objeví jiné napájení).",
     "After a cut-off the box comes back once the cell is above this voltage again (or another input appears)."},
    /* ── camera ───────────────────────────────────────────────────────── */
    {"cam_enabled",
     "Kamera zapnuta. Vypnuto = žádné fotky ani stream.",
     "Camera on. Off = no photos and no stream."},
    {"tlapse_min",
     "Fotka každých N minut, bez ohledu na pohyb. 0 = vypnuto.",
     "A photo every N minutes, motion or not. 0 = off."},
    {"cam_rotate_180",
     "Otočí obraz kamery o 180°, když je kamera namontovaná vzhůru nohama.",
     "Turns the camera image by 180° for a camera mounted upside down."},
    {"cam_framesize",
     "Rozlišení fotek: 10 = 640×480, 11 = 800×600, 12 = 1024×768, 13 = 1280×720, 14 = 1280×1024, "
     "15 = 1600×1200 (největší).",
     "Photo resolution: 10 = 640×480, 11 = 800×600, 12 = 1024×768, 13 = 1280×720, 14 = 1280×1024, "
     "15 = 1600×1200 (largest)."},
    {"cam_quality",
     "JPEG kvalita fotek: menší číslo = lepší a větší soubor. Pod 10 se fotka 1600×1200 nemusí vejít "
     "do MQTT.",
     "Photo JPEG quality: lower = better and bigger. Below 10 a 1600×1200 photo may not fit MQTT."},
    {"mjpg_framesize",
     "Rozlišení živého streamu, stejná čísla jako u fotek (12 = 1024×768).",
     "Live stream resolution, same numbers as for photos (12 = 1024×768)."},
    {"mjpg_quality",
     "JPEG kvalita streamu: menší číslo = lepší obraz, ale méně snímků za sekundu.",
     "Stream JPEG quality: lower = better image, but fewer frames per second."},
    {"cam_brightness", "Jas obrazu, -2 až +2, 0 = neutrální.", "Image brightness, -2 to +2, 0 = neutral."},
    {"cam_contrast", "Kontrast obrazu, -2 až +2, 0 = neutrální.", "Image contrast, -2 to +2, 0 = neutral."},
    {"cam_saturation", "Sytost barev, -2 až +2, 0 = neutrální.", "Colour saturation, -2 to +2, 0 = neutral."},
    {"cam_sharpness", "Doostření obrazu, -2 až +2, 0 = neutrální.", "Image sharpening, -2 to +2, 0 = neutral."},
    {"cam_ae_level",
     "Korekce automatické expozice, -2 (tmavší) až +2 (světlejší).",
     "Auto-exposure correction, -2 (darker) to +2 (brighter)."},
    {"cam_wb_mode",
     "Vyvážení bílé: 0 automaticky, 1 slunce, 2 zataženo, 3 kancelář, 4 doma.",
     "White balance: 0 auto, 1 sun, 2 cloudy, 3 office, 4 home."},
    {"cam_special_fx",
     "Barevný efekt: 0 žádný, 2 odstíny šedi, 6 sépie.",
     "Colour effect: 0 none, 2 greyscale, 6 sepia."},
    {"cam_gainceil",
     "Nejvyšší zesílení snímače: 0 = 2×, 4 = 32×, 6 = 128×. Víc = světlejší fotky za šera, ale víc šumu. "
     "IR se rozhoduje podle tohoto zesílení.",
     "Highest sensor gain: 0 = 2×, 4 = 32×, 6 = 128×. Higher = brighter dusk photos, but more noise. "
     "The IR decision uses this gain."},
    {"ir_led_enabled",
     "IR přisvícení povoleno. Vypnuto = nikdy nesvítí, ať je jakákoli tma.",
     "IR fill light allowed. Off = never lights, however dark."},
    {"ir_agc_thresh",
     "Kdy svítit IR: když zesílení snímače (1 = jasný den, 32 = tma) dosáhne této hodnoty. "
     "0 = IR při každé fotce, 99 = prakticky nikdy.",
     "When to light IR: when the sensor gain (1 = bright day, 32 = dark) reaches this value. "
     "0 = IR on every photo, 99 = practically never."},
    {"ir_level",
     "Síla IR přisvícení při focení v procentech. 100 = plný výkon (jako dřív), "
     "méně = slabší světlo, menší odběr a méně přepálené blízké věci.",
     "IR fill strength for photos, in percent. 100 = full power (as before); "
     "lower = dimmer light, less current and fewer blown-out close objects."},
    {"cap_led_en",
     "Při focení blikne LED blesku.",
     "The capture LED flashes on each photo."},
    {"cap_beep_en",
     "Při focení krátce pípne bzučák (jen když je nějaký pin nastavený jako bzučák).",
     "A short beep on each photo (only when a pin is mapped as the buzzer)."},
    /* ── audio ────────────────────────────────────────────────────────── */
    {"vad_enabled",
     "Detekce zvuku. Vypnuto = zvuk nespouští záznam ani fotku; mikrofon dál měří hlasitost.",
     "Sound detection. Off = sound starts no recording or photo; the mic still measures loudness."},
    {"vad_thr_dbfs",
     "Hlasitost, od které zvuk spustí záznam. Blíž k -20 = jen hlasité zvuky, blíž k -80 = i šepot.",
     "The loudness that starts a recording. Towards -20 = only loud sounds, towards -80 = even a whisper."},
    {"vad_burst_ms",
     "Jak dlouhý záznam se pořídí po spuštění zvukem.",
     "How long a recording runs once sound starts it."},
    {"vad_rearm_ms",
     "Pauza po záznamu, než může zvuk spustit další.",
     "The pause after a recording before sound can start the next one."},
    {"audio_on_h",
     "Mikrofon běží jen od této hodiny do hodiny „do“. Stejné hodnoty od a do = pořád.",
     "The mic runs only from this hour to the until hour. Same from and until = always."},
    {"audio_off_h",
     "Konec okna, kdy běží mikrofon. Okno může přejít přes půlnoc (např. 22 až 6).",
     "End of the window the mic runs in. The window may wrap midnight (e.g. 22 to 6)."},
    {"flac_enabled",
     "Zvuk se posílá komprimovaný FLAC (asi 15 % dat). Vypnuto = surové PCM.",
     "Audio goes out as FLAC (about 15 % of the data). Off = raw PCM."},
    {"spkr_tone",
     "Zapnuto = bzučák hraje tóny (pasivní piezo nebo reproduktor). Vypnuto = aktivní bzučák, jen rytmus.",
     "On = the buzzer plays real notes (passive piezo or speaker). Off = active buzzer, rhythm only."},
    {"buzzer_vol",
     "Hlasitost všech zvuků bzučáku, 100 = nejhlasitější (dnešní), 0 = ticho. Aktivní bzučák umí jen zapnuto/ticho.",
     "Volume of every buzzer sound, 100 = loudest (as before), 0 = muted. An active buzzer is only on or muted."},
    /* ── sensors ──────────────────────────────────────────────────────── */
    {"pir_enabled",
     "Pohybové čidlo spouští fotky.",
     "The motion sensor triggers photos."},
    {"reed_enabled",
     "Jazýčkový kontakt (dvířka, víko) je zapojený a hlídaný.",
     "The reed contact (door, lid) is wired and watched."},
    {"reed_db_ms",
     "Jak dlouho musí kontakt držet nový stav, než se počítá. Víc = odolnější proti rušení.",
     "How long the contact must hold a new state to count. Higher = more immune to noise."},
    {"sonar_enabled",
     "Ultrazvukový dálkoměr je zapojený a měří.",
     "The ultrasonic ranger is wired and measuring."},
    {"sonar_poll_s",
     "Jak často se vzdálenost posílá do MQTT. Na displeji se měří rychleji.",
     "How often the distance is sent to MQTT. The display page measures faster."},
    {"sonar_trig_cm",
     "Když něco přijde blíž než tolik cm, budka vyfotí. 0 = vypnuto.",
     "Take a photo when something comes closer than this. 0 = off."},
    {"sonar_clear_cm",
     "Měření od této vzdálenosti dál se hlásí jako „volno“ (odfiltruje falešný odraz). 0 = vypnuto.",
     "Readings at or beyond this report as clear (filters the module's fake echo). 0 = off."},
    {"soil_enabled",
     "Půdní čidla jsou zapojená a měří.",
     "The soil probes are wired and measuring."},
    {"soil_poll_s",
     "Jak často se vlhkost půdy posílá do MQTT.",
     "How often soil moisture is sent to MQTT."},
    {"soil#_dry",
     "Kalibrace: napětí sondy na suchu (na vzduchu). Zkopíruj sem naměřené mV. Zalévání čeká, než je "
     "nastavené sucho i mokro.",
     "Calibration: the probe's mV when dry (in air). Copy the measured mV here. Watering waits until "
     "both dry and wet are set."},
    {"soil#_wet",
     "Kalibrace: napětí sondy v mokré půdě. Zkopíruj sem naměřené mV.",
     "Calibration: the probe's mV in wet soil. Copy the measured mV here."},
    {"soil#_5v",
     "Port je přepnutý propojkou na 5 V; firmware to nevidí, proto to nastav tady.",
     "The port's jumper is set to 5 V; the firmware can't see it, so set it here."},
    {"soil_min_mv",
     "Pod tímto napětím sonda „nečte“ (odpojená nebo úplně suchá) a čerpadlo podle ní nezalévá.",
     "Below this a probe gives no reading (unplugged or bone dry) and its pump does not water."},
    {"pump_max_s",
     "Nejdelší jeden běh čerpadla, i při ručním spuštění.",
     "The longest single pump run, manual runs included."},
    {"pump_dose_s",
     "Jak dlouho čerpadlo běží při jedné automatické dávce.",
     "How long one automatic dose runs the pump."},
    {"pump_gap_min",
     "Nejkratší pauza mezi automatickými dávkami. Tři dávky bez nárůstu vlhkosti čerpadlo zamknou.",
     "The shortest pause between automatic doses. Three doses without the moisture rising lock the pump."},
    {"pump_max_on",
     "Kolik čerpadel smí běžet najednou. Vstup zahrady je dimenzovaný na jedno.",
     "How many pumps may run at once. The garden input is sized for one."},
    {"pump#_on",
     "Automatické zalévání začne, když vlhkost klesne pod toto %. 0 = bez automatiky.",
     "Automatic watering starts when moisture drops below this %. 0 = no automation."},
    {"pump#_off",
     "Automatické zalévání skončí, když vlhkost dosáhne tohoto %.",
     "Automatic watering stops when moisture reaches this %."},
    {"level_enabled",
     "Čidlo hladiny je zapojené; čerpadla nečerpají naprázdno.",
     "The water level sensor is wired; pumps won't run dry."},
    {"level_thr_mv",
     "Nad tímto napětím je voda (nebo sepnutý plovák), pod ním je nádrž prázdná a nečerpá se.",
     "Above this there is water (or the float is closed); below it the tank is empty and nothing pumps."},
    /* ── display + LEDs ───────────────────────────────────────────────── */
    {"oled_enabled",
     "Displej zapnutý. Vypnuto = zhasne a přestane se překreslovat.",
     "Display on. Off = blank, no redraws."},
    {"oled_sleep_s",
     "Displej zhasne po tolika sekundách bez stisku tlačítka. -1 = automaticky (300 s, když je "
     "tlačítko), 0 = nikdy.",
     "The display blanks after this many seconds without a button press. -1 = auto (300 s when a "
     "button is wired), 0 = never."},
    {"oled_rot",
     "Otočení displeje: 0 nebo 180 stupňů.",
     "Display orientation: 0 or 180 degrees."},
    {"status_led_en",
     "Stavová LED svítí. Vypnuto šetří energii a nesvítí do budky; focení a OTA ji rozsvítí i tak.",
     "The status LED is on. Off saves power and keeps the nest dark; capture and OTA still light it."},
    {"status_led_dbg",
     "Stavová LED ukazuje podrobné ladicí vzory.",
     "The status LED shows detailed debug patterns."},
    /* ── SD card ──────────────────────────────────────────────────────── */
    {"sd_autoprune",
     "Když dochází místo, smažou se nejstarší dny fotek. Vypnuto = plná karta prostě přestane ukládat.",
     "When space runs low, the oldest days of photos are deleted. Off = a full card just stops saving."},
    {"sd_min_free",
     "Úklid začne, když volné místo klesne pod toto %, a maže, dokud není o 5 % víc.",
     "Cleanup starts when free space drops below this % and deletes until it is 5 % above."},
    {"sd_keep_days",
     "Fotky starší než tolik dní se smažou. 0 = podle stáří se nemaže.",
     "Photos older than this many days are deleted. 0 = no age limit."},
    {"sd_enabled",
     "SD karta se používá. Vypnuto uvolní piny d8 až d10 pro jiné účely. Po restartu.",
     "The SD card is used. Off frees pins d8 to d10 for other uses. After a reboot."},
    /* ── OTA + Bluetooth ──────────────────────────────────────────────── */
    {"ota_enabled",
     "Budka si sama stahuje nové verze firmwaru.",
     "The box fetches new firmware versions by itself."},
    {"ble_enabled",
     "Bluetooth hledá měřiče energie. Bere hodně paměti.",
     "Bluetooth scans for power meters. Uses a lot of memory."},
    /* ── pins + UART (wiring: no def, see #187) ───────────────────────── */
    {"board",
     "Typ desky. auto = rozpozná se při startu. Výběr rev4/garden přepíše mapu pinů na výchozí pro "
     "desku. Po restartu.",
     "Board type. auto = detected at boot. Picking rev4/garden rewrites the pin map to that board's "
     "preset. After a reboot."},
    {"xp_poll_ms",
     "Jak často se čtou vstupy na expanderu.",
     "How often the expander's inputs are read."},
    {"oled_pwr",
     "Napájecí větev, která napájí displej. 0 = displej je napájený napevno.",
     "The power rail that feeds the display. 0 = the display is always powered."},
    {"mc_pwr",
     "Napájecí větev rádia MeshCore. 0 = rádio je napájené napevno.",
     "The power rail of the MeshCore radio. 0 = the radio is always powered."},
    {"uart_baud",
     "Rychlost sériové linky pro servo / rozšíření.",
     "Serial line speed for the servo / extension bus."},
    {"pwr#_mode",
     "Kdy je větev zapnutá: on = vždy, awake = mimo hibernaci, lowbat = mimo vybitou baterii, "
     "demand = jen když ji něco potřebuje, off = nikdy.",
     "When the rail is on: on = always, awake = except in hibernate, lowbat = except on a low "
     "battery, demand = only while something needs it, off = never."},
    {"xp#_type",
     "Typ expanderu na tomto místě. none = žádný, na jeho adresu se nesahá.",
     "Expander type in this slot. none = no expander, its address is never touched."},
    {"xp#_addr",
     "I2C adresa expanderu na sběrnici 0.",
     "The expander's I2C address on bus 0."},
    {"xp#_irq",
     "Výstup INT expanderu je zapojený na pin irq.",
     "The expander's INT output is wired to the irq pin."},
    {"pin_*_inv",
     "Pin je aktivní v nule (invertovaný).",
     "The pin is active-low (inverted)."},
    {"pin_*_pwr",
     "Napájecí větev, ze které je napájené zařízení na tomto pinu. 0 = žádná.",
     "The power rail feeding the device on this pin. 0 = none."},
    {"pin_*",
     "Funkce pinu (např. pir.1, button, i2c0_sda). Po restartu.",
     "The pin's function (e.g. pir.1, button, i2c0_sda). After a reboot."},
    /* ── other ────────────────────────────────────────────────────────── */
    {"log_ring_level",
     "Co se ukládá do vzdáleného logu: 1 = chyby, 2 = + varování, 3 = + informace.",
     "What goes into the remote log: 1 = errors, 2 = + warnings, 3 = + info."},
    {"ui_lang",
     "Jazyk webu budky a názvů v Home Assistantu: 0 = čeština, 1 = angličtina.",
     "Language of the board's web pages and Home Assistant names: 0 = Czech, 1 = English."},
};

#define N_DESC (sizeof(DESC) / sizeof(DESC[0]))

static int is_alnum_lc(char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); }

int knob_desc_match(const char *pat, const char *key) {
    if (!pat || !key) return 0;
    while (*pat) {
        if (*pat == '#' || *pat == '*') {
            int any = (*pat == '*');
            const char *k0 = key;
            while (*key && (any ? is_alnum_lc(*key) : (*key >= '0' && *key <= '9'))) key++;
            if (key == k0) return 0;
            /* Greedy is enough: the character after a wildcard is never one
             * the wildcard could also eat ('_' or the end). */
            pat++;
            continue;
        }
        if (*pat != *key) return 0;
        pat++;
        key++;
    }
    return *key == '\0';
}

const knob_desc_t *knob_desc_for(const char *key) {
    for (size_t i = 0; i < N_DESC; i++)
        if (knob_desc_match(DESC[i].pat, key)) return &DESC[i];
    return NULL;
}

size_t knob_desc_count(void) { return N_DESC; }

const knob_desc_t *knob_desc_at(size_t i) { return i < N_DESC ? &DESC[i] : NULL; }

# Native test harness for Chytrá Budka firmware core.
#
#   make           # build all unit tests + integration runner
#   make test      # build + run unit tests
#   make stream-to-relay  # just the integration runner
#   make clean

CXX      ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror
LDFLAGS  ?=

CORE_DIR := ../../components/cb_core
CORE_SRC := $(CORE_DIR)/src
CORE_INC := $(CORE_DIR)/include
BUILD    := build

# FLAC: cb::FlacEncoder wraps esphome/micro-flac. The tests compile its
# portable C++ sources, downloaded at the exact version the firmware pins in
# ../../main/idf_component.yml — no IDF needed. test_flac_encoder decodes
# with the system libFLAC (`pacman -S flac` / `libflac-dev`), an independent
# check of the encoder's output.
FLAC_CFLAGS ?= $(shell pkg-config --cflags flac 2>/dev/null)
FLAC_LIBS   ?= $(shell pkg-config --libs flac 2>/dev/null || echo -lFLAC)

MICRO_FLAC_VER := $(shell sed -n '/^  esphome\/micro-flac:/,/version:/s/.*version: *"\([0-9][0-9.]*\)".*/\1/p' ../../main/idf_component.yml)
MICRO_FLAC_DIR := $(BUILD)/micro-flac-$(MICRO_FLAC_VER)
MICRO_FLAC_URL := https://components-file.espressif.com/components/esphome/micro-flac/$(MICRO_FLAC_VER)/esphome__micro-flac-v$(MICRO_FLAC_VER).zip
MICRO_FLAC_SRCS := crc frame_header pcm_packing flac_encoder lpc_analysis \
                   rice_partitions subframe_coding
MICRO_FLAC_OBJS := $(patsubst %,$(BUILD)/mflac_%.o,$(MICRO_FLAC_SRCS))
# Third-party: its own warning set, not ours under -Werror.
MICRO_FLAC_CXXFLAGS := -std=c++17 -O2 -DNDEBUG -DMICRO_FLAC_DISABLE_OGG
CORE_DEFS   := -I$(MICRO_FLAC_DIR)/include

CORE_SRCS := $(CORE_SRC)/vad.cpp $(CORE_SRC)/chunked_poster.cpp \
             $(CORE_SRC)/mode_fsm.cpp $(CORE_SRC)/flac_encoder.cpp
CORE_OBJS := $(patsubst $(CORE_SRC)/%.cpp,$(BUILD)/core_%.o,$(CORE_SRCS))

UNIT_BINS := $(BUILD)/test_vad $(BUILD)/test_vad_wrap $(BUILD)/test_mode_fsm \
             $(BUILD)/test_power_mode \
             $(BUILD)/test_chunked_post $(BUILD)/test_chunked_errors \
             $(BUILD)/test_flac_encoder $(BUILD)/test_sd_layout $(BUILD)/test_knob_desc $(BUILD)/test_ir_level $(BUILD)/test_ota_diag $(BUILD)/test_audio_alloc $(BUILD)/test_ms_timeouts $(BUILD)/test_profile_republish $(BUILD)/test_ble_guard $(BUILD)/test_ram_placement $(BUILD)/test_photo_hold \
             $(BUILD)/test_ble_parse $(BUILD)/test_exif \
             $(BUILD)/test_device_url $(BUILD)/test_melody \
             $(BUILD)/test_flat_json \
             $(BUILD)/test_bmp280_comp $(BUILD)/test_spl07_comp \
             $(BUILD)/test_bq25798 $(BUILD)/test_pinmap \
             $(BUILD)/test_pinio $(BUILD)/test_power_rail \
             $(BUILD)/test_i18n \
             $(BUILD)/test_utf8_trim \
             $(BUILD)/test_water_model \
             $(BUILD)/test_mqtt_sync \
             $(BUILD)/test_ota_version \
             $(BUILD)/test_boot_journal \
             $(BUILD)/test_oled_orient \
             $(BUILD)/test_oled_power_label $(BUILD)/test_bq25798_json \
             $(BUILD)/test_text_append $(BUILD)/test_uc_json \
             $(BUILD)/test_key_arm $(BUILD)/test_pinmap_guard $(BUILD)/test_lowbat $(BUILD)/test_ce_policy $(BUILD)/test_ina_fast \
             $(BUILD)/test_charger_adc_cmd $(BUILD)/test_bq25798_dbg $(BUILD)/test_board_detect \
             $(BUILD)/test_log_ring \
             $(BUILD)/test_i2c_inventory $(BUILD)/test_selftest_core $(BUILD)/test_coredump_push $(BUILD)/test_buzzer_vol \
             $(BUILD)/test_cb_ds_wake $(BUILD)/test_fw_id

# mbedtls-dependent tests (CSR build + SAN canonicalisation). IDF v6.0.1
# ships mbedtls 4.0.0, and the firmware (tls_enroll.c / tls_store.c) is
# written against the 4.x API (5-arg mbedtls_pk_parse_key, 3-arg
# mbedtls_x509write_csr_pem). They therefore only compile on a host whose
# system mbedtls is ALSO >= 4.x. Many distros (Arch as of 2026-05) still
# ship 3.6.x, where those symbols take extra RNG args — so we DETECT the
# host major version and only build these two tests when it's >= 4,
# otherwise skip them with a notice (rather than fail the whole suite).
FW_MAIN_DIR := ../../main
MBEDTLS_LIBS ?= -lmbedtls -lmbedx509 -lmbedcrypto
# (A literal '#' via $(HASH): GNU make >= 4.3 keeps the backslash of '\#'
# inside $(shell ...), which silently broke this probe and skipped the tests.)
HASH := \#
MBEDTLS_MAJOR := $(shell echo '$(HASH)include <mbedtls/build_info.h>' | $(CC) -E -dM - 2>/dev/null | sed -n 's/^$(HASH)define MBEDTLS_VERSION_MAJOR \([0-9]*\).*/\1/p')
MBEDTLS_OK := $(shell test "$(MBEDTLS_MAJOR)" -ge 4 2>/dev/null && echo yes)
ifeq ($(MBEDTLS_OK),yes)
UNIT_BINS += $(BUILD)/test_csr $(BUILD)/test_san_fp $(BUILD)/test_subca_chain $(BUILD)/test_web_token
endif
ALL_BINS  := $(UNIT_BINS) $(BUILD)/stream_to_relay

.PHONY: hil-unit all test clean stream-to-relay pki
all: $(ALL_BINS)

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/core_%.o: $(CORE_SRC)/%.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(CORE_DEFS) -I$(CORE_INC) -c $< -o $@

$(BUILD)/core_flac_encoder.o: $(MICRO_FLAC_DIR)/.stamp

$(MICRO_FLAC_DIR)/.stamp: | $(BUILD)
	@test -n "$(MICRO_FLAC_VER)" || { echo "no exact esphome/micro-flac version in main/idf_component.yml" >&2; exit 1; }
	rm -rf $(MICRO_FLAC_DIR) && mkdir -p $(MICRO_FLAC_DIR)
	curl -fsSL -o $(MICRO_FLAC_DIR).zip $(MICRO_FLAC_URL)
	unzip -q $(MICRO_FLAC_DIR).zip -d $(MICRO_FLAC_DIR) && rm $(MICRO_FLAC_DIR).zip
	touch $@

$(BUILD)/mflac_%.o: $(MICRO_FLAC_DIR)/.stamp
	$(CXX) $(MICRO_FLAC_CXXFLAGS) -I$(MICRO_FLAC_DIR)/include -I$(MICRO_FLAC_DIR)/src \
	      -c $(MICRO_FLAC_DIR)/src/$*.cpp -o $@

$(BUILD)/test_vad: test_vad.cpp $(BUILD)/core_vad.o | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(CORE_INC) $^ -o $@ $(LDFLAGS)

$(BUILD)/test_vad_wrap: test_vad_wrap.cpp $(BUILD)/core_vad.o | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(CORE_INC) $^ -o $@ $(LDFLAGS)

$(BUILD)/test_mode_fsm: test_mode_fsm.cpp $(BUILD)/core_mode_fsm.o | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(CORE_INC) $^ -o $@ $(LDFLAGS)

$(BUILD)/test_power_mode: test_power_mode.cpp $(BUILD)/core_power_mode.o | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(CORE_INC) $^ -o $@ $(LDFLAGS)

# knob_desc.c (#187): every literal SCHEMA key in app_config.c must have a
# description — the key list is scraped from the source so a new knob without
# a text fails here (the generated families are listed in the test itself).
$(BUILD)/knob_keys.h: $(FW_MAIN_DIR)/app_config.c | $(BUILD)
	grep -oE '^ *\{ "[a-z0-9_]+", *T_' $< | grep -oE '"[a-z0-9_]+"' | sed 's/$$/,/' > $@
	test -s $@

$(BUILD)/test_ota_diag: test_ota_diag.c $(FW_MAIN_DIR)/ota_diag.c $(FW_MAIN_DIR)/ota_diag.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -I$(FW_MAIN_DIR) test_ota_diag.c $(FW_MAIN_DIR)/ota_diag.c -o $@ $(LDFLAGS)

$(BUILD)/test_ir_level: test_ir_level.c $(FW_MAIN_DIR)/ir_level.h $(FW_MAIN_DIR)/app_config.c | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -I$(FW_MAIN_DIR) -DFW_MAIN_DIR='"$(FW_MAIN_DIR)"' test_ir_level.c -o $@ $(LDFLAGS)

$(BUILD)/test_knob_desc: test_knob_desc.c $(FW_MAIN_DIR)/knob_desc.c $(FW_MAIN_DIR)/knob_desc.h $(BUILD)/knob_keys.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -I$(FW_MAIN_DIR) -I$(BUILD) test_knob_desc.c $(FW_MAIN_DIR)/knob_desc.c -o $@ $(LDFLAGS)

# sd_layout.c is plain libc (no FATFS / ESP-IDF) — compile + test on host.
$(BUILD)/sd_layout.o: $(FW_MAIN_DIR)/sd_layout.c $(FW_MAIN_DIR)/sd_layout.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -I$(FW_MAIN_DIR) -c $< -o $@

$(BUILD)/test_sd_layout: test_sd_layout.c $(BUILD)/sd_layout.o | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -I$(FW_MAIN_DIR) $^ -o $@ $(LDFLAGS)

# device_id.c on host: esp_mac.h stubbed locally (fixed MAC).
# -I. is BEFORE -I$(FW_MAIN_DIR) so the stub esp_mac.h wins (the firmware dir
# has none — it's an ESP-IDF header on device).
$(BUILD)/device_id.o: $(FW_MAIN_DIR)/device_id.c $(FW_MAIN_DIR)/device_id.h esp_shim.h esp_mac.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -I. -I$(FW_MAIN_DIR) \
	      -include esp_shim.h -c $< -o $@

$(BUILD)/test_device_url: test_device_url.c $(BUILD)/device_id.o | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -I. -I$(FW_MAIN_DIR) $^ -o $@ $(LDFLAGS)

# ble_parse.c is plain libc (no NimBLE / ESP-IDF) — compile + test on host.
$(BUILD)/ble_parse.o: $(FW_MAIN_DIR)/ble_parse.c $(FW_MAIN_DIR)/ble_parse.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -I$(FW_MAIN_DIR) -c $< -o $@

$(BUILD)/test_ble_parse: test_ble_parse.c $(BUILD)/ble_parse.o | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -I$(FW_MAIN_DIR) $^ -o $@ $(LDFLAGS) -lm

# exif_read.c is plain libc (no ESP-IDF) — compile + test on host.
$(BUILD)/exif_read.o: $(FW_MAIN_DIR)/exif_read.c $(FW_MAIN_DIR)/exif_read.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -I$(FW_MAIN_DIR) -c $< -o $@

$(BUILD)/test_exif: test_exif.c $(BUILD)/exif_read.o | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -I$(FW_MAIN_DIR) $^ -o $@ $(LDFLAGS) -lm

# melody.c is plain libc + speaker.h (stdint only, no ESP-IDF) — host-testable.
$(BUILD)/melody.o: $(FW_MAIN_DIR)/melody.c $(FW_MAIN_DIR)/melody.h $(FW_MAIN_DIR)/speaker.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -I$(FW_MAIN_DIR) -c $< -o $@

$(BUILD)/test_melody: test_melody.c $(BUILD)/melody.o | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -I$(FW_MAIN_DIR) $^ -o $@ $(LDFLAGS)

# flat_json.c is plain libc — host-testable (feeds net_store's cmd/endpoint parsing).
$(BUILD)/flat_json.o: $(FW_MAIN_DIR)/flat_json.c $(FW_MAIN_DIR)/flat_json.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -I$(FW_MAIN_DIR) -c $< -o $@

$(BUILD)/test_flat_json: test_flat_json.c $(BUILD)/flat_json.o | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -I$(FW_MAIN_DIR) $^ -o $@ $(LDFLAGS)

$(BUILD)/test_chunked_post: test_chunked_post.cpp $(BUILD)/core_chunked_poster.o | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(CORE_INC) $^ -o $@ $(LDFLAGS)

$(BUILD)/test_chunked_errors: test_chunked_errors.cpp $(BUILD)/core_chunked_poster.o | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(CORE_INC) $^ -o $@ $(LDFLAGS)

$(BUILD)/test_flac_encoder: test_flac_encoder.cpp $(BUILD)/core_flac_encoder.o $(MICRO_FLAC_OBJS) | $(BUILD)
	$(CXX) $(CXXFLAGS) $(FLAC_CFLAGS) -I$(CORE_INC) $^ -o $@ $(LDFLAGS) $(FLAC_LIBS)

# tls_enroll.c is a plain C source; build it as C, not C++. Use -include
# esp_shim.h so the file's "esp_err.h" / "esp_log.h" symbols resolve.
$(BUILD)/tls_enroll.o: $(FW_MAIN_DIR)/tls_enroll.c $(FW_MAIN_DIR)/tls_enroll.h esp_shim.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Werror -I$(FW_MAIN_DIR) -I. \
	      -include esp_shim.h \
	      -c $< -o $@

$(BUILD)/test_csr: test_csr.c $(BUILD)/tls_enroll.o | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -I$(FW_MAIN_DIR) -I. \
	      -include esp_shim.h \
	      $^ -o $@ $(MBEDTLS_LIBS)

$(BUILD)/test_subca_chain: test_subca_chain.c $(BUILD)/tls_enroll.o | $(BUILD) $(BUILD)/pki/root.pem
	$(CC) -std=c17 -O2 -Wall -Wextra -Werror -I$(FW_MAIN_DIR) -I. \
	      -include esp_shim.h \
	      $(filter %.c %.o,$^) -o $@ $(MBEDTLS_LIBS)

# Fresh throwaway PKI (openssl CLI) for test_subca_chain. Its certs live 30
# days, so `make test` regenerates it on EVERY run (`pki`, ~0.2 s): a build/
# that regenerated only when gen_subca_pki.sh changed failed leaf_main with
# -0x2700 once they expired (#241). The script itself refuses certs that
# expire within a day.
$(BUILD)/pki/root.pem: gen_subca_pki.sh | $(BUILD)
	rm -rf $(BUILD)/pki && ./gen_subca_pki.sh $(BUILD)/pki

pki: | $(BUILD)
	rm -rf $(BUILD)/pki && ./gen_subca_pki.sh $(BUILD)/pki

# tls_store.c on host: NVS APIs stubbed (nvs_stub.c). The native test
# only exercises the canonicalisation helper which doesn't touch NVS.
$(BUILD)/tls_store.o: $(FW_MAIN_DIR)/tls_store.c $(FW_MAIN_DIR)/tls_store.h esp_shim.h nvs.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Werror -I$(FW_MAIN_DIR) -I. \
	      -include esp_shim.h \
	      -c $< -o $@

$(BUILD)/nvs_stub.o: nvs_stub.c nvs.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -I$(FW_MAIN_DIR) -I. -c $< -o $@

$(BUILD)/test_web_token: test_web_token.c $(FW_MAIN_DIR)/web_token.c $(FW_MAIN_DIR)/web_token.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Werror -I$(FW_MAIN_DIR) \
	      test_web_token.c $(FW_MAIN_DIR)/web_token.c -o $@ $(MBEDTLS_LIBS)

$(BUILD)/test_bmp280_comp: test_bmp280_comp.c $(FW_MAIN_DIR)/bmp280_comp.c $(FW_MAIN_DIR)/bmp280_comp.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Werror -I$(FW_MAIN_DIR) \
	      test_bmp280_comp.c $(FW_MAIN_DIR)/bmp280_comp.c -o $@ -lm

$(BUILD)/test_spl07_comp: test_spl07_comp.c $(FW_MAIN_DIR)/spl07_comp.c $(FW_MAIN_DIR)/spl07_comp.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Werror -I$(FW_MAIN_DIR) \
	      test_spl07_comp.c $(FW_MAIN_DIR)/spl07_comp.c -o $@ -lm

$(BUILD)/test_pinmap: test_pinmap.c $(FW_MAIN_DIR)/pinmap.c $(FW_MAIN_DIR)/pinmap.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -I$(FW_MAIN_DIR) \
	      test_pinmap.c $(FW_MAIN_DIR)/pinmap.c -o $@

$(BUILD)/test_pinio: test_pinio.c $(FW_MAIN_DIR)/pinio.c $(FW_MAIN_DIR)/pinio.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -I$(FW_MAIN_DIR) \
	      test_pinio.c $(FW_MAIN_DIR)/pinio.c -o $@

$(BUILD)/test_i18n: test_i18n.c $(FW_MAIN_DIR)/i18n.c $(FW_MAIN_DIR)/i18n.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -I. -I$(FW_MAIN_DIR) \
	      test_i18n.c -o $@

$(BUILD)/test_utf8_trim: test_utf8_trim.c $(FW_MAIN_DIR)/text_util.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -I$(FW_MAIN_DIR) \
	      test_utf8_trim.c -o $@

$(BUILD)/test_water_model: test_water_model.c $(FW_MAIN_DIR)/water_model.c $(FW_MAIN_DIR)/water_model.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -I$(FW_MAIN_DIR) \
	      test_water_model.c $(FW_MAIN_DIR)/water_model.c -o $@ -lm

$(BUILD)/test_mqtt_sync: test_mqtt_sync.c $(FW_MAIN_DIR)/mqtt_sync.c $(FW_MAIN_DIR)/mqtt_sync.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -I$(FW_MAIN_DIR) \
	      test_mqtt_sync.c $(FW_MAIN_DIR)/mqtt_sync.c -o $@

$(BUILD)/test_ota_version: test_ota_version.c $(FW_MAIN_DIR)/ota_version.c $(FW_MAIN_DIR)/ota_version.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -I$(FW_MAIN_DIR) \
	      test_ota_version.c $(FW_MAIN_DIR)/ota_version.c -o $@

$(BUILD)/test_boot_journal: test_boot_journal.c $(FW_MAIN_DIR)/boot_journal_core.c $(FW_MAIN_DIR)/boot_journal_core.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -I$(FW_MAIN_DIR) \
	      test_boot_journal.c $(FW_MAIN_DIR)/boot_journal_core.c -o $@

$(BUILD)/test_oled_orient: test_oled_orient.c $(FW_MAIN_DIR)/oled_orient.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -I$(FW_MAIN_DIR) \
	      test_oled_orient.c -o $@

$(BUILD)/test_oled_power_label: test_oled_power_label.c $(FW_MAIN_DIR)/oled_power_label.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -I$(FW_MAIN_DIR) \
	      test_oled_power_label.c -o $@

$(BUILD)/test_power_rail: test_power_rail.c $(FW_MAIN_DIR)/power_model.c $(FW_MAIN_DIR)/power_model.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -I$(FW_MAIN_DIR) \
	      test_power_rail.c $(FW_MAIN_DIR)/power_model.c -o $@

# Header-only decode under test; -I. picks up the esp_err.h shim for sc16is740.h.
$(BUILD)/test_text_append: test_text_append.c $(FW_MAIN_DIR)/text_util.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Werror -I. -I$(FW_MAIN_DIR) test_text_append.c -o $@

$(BUILD)/test_board_detect: test_board_detect.c $(FW_MAIN_DIR)/board_detect_core.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Werror -I. -I$(FW_MAIN_DIR) test_board_detect.c -o $@

$(BUILD)/test_log_ring: test_log_ring.c $(FW_MAIN_DIR)/log_ring_core.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Werror -I. -I$(FW_MAIN_DIR) test_log_ring.c -o $@
$(BUILD)/test_i2c_inventory: test_i2c_inventory.c $(FW_MAIN_DIR)/i2c_inventory_core.h $(FW_MAIN_DIR)/text_util.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Werror -I. -I$(FW_MAIN_DIR) test_i2c_inventory.c -o $@

$(BUILD)/test_selftest_core: test_selftest_core.c $(FW_MAIN_DIR)/selftest_core.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Werror -I. -I$(FW_MAIN_DIR) test_selftest_core.c -o $@

$(BUILD)/test_cb_ds_wake: test_cb_ds_wake.c $(FW_MAIN_DIR)/cb_ds_wake.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Werror -I. -I$(FW_MAIN_DIR) test_cb_ds_wake.c -o $@

$(BUILD)/test_bq25798_dbg: test_bq25798_dbg.c $(FW_MAIN_DIR)/bq25798_dbg.h $(FW_MAIN_DIR)/charger_adc_cmd.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Werror -I. -I$(FW_MAIN_DIR) test_bq25798_dbg.c -o $@

$(BUILD)/test_charger_adc_cmd: test_charger_adc_cmd.c $(FW_MAIN_DIR)/charger_adc_cmd.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Werror -I. -I$(FW_MAIN_DIR) test_charger_adc_cmd.c -o $@

$(BUILD)/test_pinmap_guard: test_pinmap_guard.c $(FW_MAIN_DIR)/pinmap_guard_core.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Werror -I. -I$(FW_MAIN_DIR) test_pinmap_guard.c -o $@

$(BUILD)/test_lowbat: test_lowbat.c $(FW_MAIN_DIR)/lowbat_core.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Werror -I. -I$(FW_MAIN_DIR) test_lowbat.c -o $@

$(BUILD)/test_ina_fast: test_ina_fast.c $(FW_MAIN_DIR)/ina_fast_core.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Werror -I. -I$(FW_MAIN_DIR) test_ina_fast.c -lm -o $@

$(BUILD)/test_fw_id: test_fw_id.c $(FW_MAIN_DIR)/fw_id.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Werror -I. -I$(FW_MAIN_DIR) test_fw_id.c -o $@

$(BUILD)/test_ce_policy: test_ce_policy.c $(FW_MAIN_DIR)/ce_policy.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Werror -I. -I$(FW_MAIN_DIR) test_ce_policy.c -o $@

$(BUILD)/test_coredump_push: test_coredump_push.c $(FW_MAIN_DIR)/coredump_push_core.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -I. -I$(FW_MAIN_DIR) test_coredump_push.c -o $@

$(BUILD)/test_buzzer_vol: test_buzzer_vol.c $(FW_MAIN_DIR)/buzzer_vol.h | $(BUILD)
	$(CC) -std=gnu17 -O2 -Wall -Wextra -Werror -I. -I$(FW_MAIN_DIR) test_buzzer_vol.c -o $@ -lm

$(BUILD)/test_key_arm: test_key_arm.c $(FW_MAIN_DIR)/key_arm.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Werror -I. -I$(FW_MAIN_DIR) test_key_arm.c -o $@

$(BUILD)/test_uc_json: test_uc_json.c $(FW_MAIN_DIR)/uc_json.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Werror -I. -I$(FW_MAIN_DIR) test_uc_json.c -o $@

$(BUILD)/test_bq25798_json: test_bq25798_json.c $(FW_MAIN_DIR)/bq25798_json.h $(FW_MAIN_DIR)/bq25798_regs.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Werror -I. -I$(FW_MAIN_DIR) test_bq25798_json.c -o $@

$(BUILD)/test_bq25798: test_bq25798.c $(FW_MAIN_DIR)/bq25798_regs.h $(FW_MAIN_DIR)/sc16is740.h | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Werror -I. -I$(FW_MAIN_DIR) test_bq25798.c -o $@ -lm

$(BUILD)/test_san_fp: test_san_fp.c $(BUILD)/tls_store.o $(BUILD)/nvs_stub.o | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -I$(FW_MAIN_DIR) -I. \
	      -include esp_shim.h \
	      $^ -o $@ $(MBEDTLS_LIBS)

$(BUILD)/transport_posix.o: transport_posix.cpp transport_posix.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(CORE_INC) -c $< -o $@

$(BUILD)/stream_to_relay: stream_to_relay.cpp $(BUILD)/transport_posix.o $(CORE_OBJS) $(MICRO_FLAC_OBJS) | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(CORE_INC) $^ -o $@ $(LDFLAGS) -lpthread

stream-to-relay: $(BUILD)/stream_to_relay

# Grep-gate against the pdMS_TO_TICKS(<10ms) → 0-ticks footgun. At
# CONFIG_FREERTOS_HZ=100 a sub-10ms pdMS_TO_TICKS rounds to 0, and
# vTaskDelay(0) does not yield → busy-spin → task_wdt (the v0.4.4 crash).
# All short waits must go through cb_delay_ms() (cb_time.h), which floors at
# one tick. A bare single-digit-ms vTaskDelay(pdMS_TO_TICKS(N)) is forbidden.
MAIN_DIR := $(CURDIR)/../../main
.PHONY: lint-delays
lint-delays:
	@echo "== lint: no vTaskDelay(pdMS_TO_TICKS(<10ms)) (use cb_delay_ms) =="
	@if grep -rnE --exclude=cb_time.h 'vTaskDelay\(pdMS_TO_TICKS\([0-9]\)' $(MAIN_DIR) ; then \
	  echo "ERROR: sub-tick vTaskDelay above rounds to 0 ticks at HZ=100 and"; \
	  echo "       busy-spins instead of yielding. Replace with cb_delay_ms()."; \
	  exit 1; \
	fi
	@echo "  ok — no bare sub-tick vTaskDelay"

# Grep-gate against the `o += snprintf(buf + o, cap - o, …)` accumulator
# (#244, CodeQL cpp/overflowing-snprintf): a truncation leaves o past the
# end, `cap - o` wraps to a huge size_t and the next call writes past the
# buffer. Use text_appendf / text_append (text_util.h). Comment lines that
# quote the old pattern are skipped.
SNPRINTF_ACC_RE := \+= *(\([a-z_ ]+\) *)?v?snprintf *\(
.PHONY: lint-snprintf
lint-snprintf:
	@echo "== lint: no '+= snprintf(' accumulators (use text_appendf) =="
	@if grep -rnE '$(SNPRINTF_ACC_RE)' $(MAIN_DIR) $(CURDIR)/../../components $(CURDIR) --include='*.c' --include='*.h' --include='*.cpp' \
	    | grep -vE '^[^:]+:[0-9]+:[[:space:]]*(\*|/\*|//)'; then \
	  echo "ERROR: '+= snprintf(' above overflows on truncation (size_t wrap)."; \
	  echo "       Use o = text_appendf(buf, cap, o, ...) from text_util.h."; \
	  exit 1; \
	fi
	@echo "  ok — no snprintf accumulators"

# The HIL harness's pure helpers (tests/hil_unit, no board): the venv of
# this tree's tests/hil, else the main checkout's, else a python3 with pytest.
HIL_PY := $(firstword $(wildcard ../hil/.venv/bin/python) $(wildcard $(shell git rev-parse --path-format=absolute --git-common-dir 2>/dev/null)/../firmware/tests/hil/.venv/bin/python))
hil-unit:
	@py="$(HIL_PY)"; [ -n "$$py" ] || py=python3; \
	if $$py -c 'import pytest' 2>/dev/null; then \
	  echo "== hil_unit =="; $$py -m pytest -q -p no:cacheprovider ../hil_unit; \
	else echo "NOTE: tests/hil_unit SKIPPED — no python with pytest (make the tests/hil venv)"; fi

test: lint-delays lint-snprintf $(if $(MBEDTLS_OK),pki) $(UNIT_BINS) hil-unit
	@set -e; for b in $(UNIT_BINS); do echo "== $$b =="; PKI_DIR=$(BUILD)/pki $$b; done
	@if [ "$(MBEDTLS_OK)" != "yes" ]; then \
	  echo "NOTE: test_csr + test_san_fp + test_subca_chain + test_web_token SKIPPED — host mbedtls major='$(MBEDTLS_MAJOR)' < 4;"; \
	  echo "      firmware uses the mbedtls 4.x API (IDF v6.1). Install mbedtls >= 4 to run them."; \
	fi
	@echo "ALL UNIT TESTS PASSED"

clean:
	rm -rf $(BUILD)

$(BUILD)/test_audio_alloc: test_audio_alloc.c $(FW_MAIN_DIR)/audio_alloc.h $(FW_MAIN_DIR)/main.cpp $(FW_MAIN_DIR)/audio.cpp | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -I$(FW_MAIN_DIR) -DFW_MAIN_DIR='"$(FW_MAIN_DIR)"' test_audio_alloc.c -o $@ $(LDFLAGS)

$(BUILD)/test_profile_republish: test_profile_republish.c $(FW_MAIN_DIR)/mqtt.c | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -DFW_MAIN_DIR='"$(FW_MAIN_DIR)"' test_profile_republish.c -o $@ $(LDFLAGS)

$(BUILD)/test_ble_guard: test_ble_guard.c $(FW_MAIN_DIR)/ble_guard.h $(FW_MAIN_DIR)/ble.c | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -I$(FW_MAIN_DIR) -DFW_MAIN_DIR='"$(FW_MAIN_DIR)"' test_ble_guard.c -o $@ $(LDFLAGS)

$(BUILD)/test_ram_placement: test_ram_placement.c $(FW_MAIN_DIR)/glitchtip.c | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -DFW_MAIN_DIR='"$(FW_MAIN_DIR)"' test_ram_placement.c -o $@ $(LDFLAGS)

$(BUILD)/test_photo_hold: test_photo_hold.c $(FW_MAIN_DIR)/photo_hold.h $(FW_MAIN_DIR)/photo_queue.c | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -I$(FW_MAIN_DIR) -DFW_MAIN_DIR='"$(FW_MAIN_DIR)"' test_photo_hold.c -o $@ $(LDFLAGS)

$(BUILD)/test_ms_timeouts: test_ms_timeouts.c $(wildcard $(FW_MAIN_DIR)/*.c $(FW_MAIN_DIR)/*.cpp) | $(BUILD)
	$(CC) -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -DFW_MAIN_DIR='"$(FW_MAIN_DIR)"' test_ms_timeouts.c -o $@ $(LDFLAGS)

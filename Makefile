# SPDX-License-Identifier: GPL-3.0-or-later
CC ?= cc
.DEFAULT_GOAL := all
CPPFLAGS += -Iinclude -D_POSIX_C_SOURCE=200809L
CFLAGS ?= -O2 -g
CFLAGS += $(TARGET_CFLAGS) -std=c11 -Wall -Wextra -Wpedantic -Werror
LDLIBS += -lm -pthread $(TARGET_LDLIBS)
SOURCES = src/astronomy.c src/image_frame.c src/alpaca_contract.c src/alpaca.c src/controller.c src/site_store.c src/alpaca_http.c src/imagebytes.c src/mini_motor.c src/mount_model.c src/motor_protocol.c src/motor_transport.c src/motor_session.c src/mini_camera.c src/temperature.c src/camera_binding.c src/camera_job.c src/camera_raw.c src/camera_pipeline.c src/camera_params.c src/camera_prepare.c src/mini_filter.c src/filter_binding.c src/filter_control.c src/filter_linux.c src/network_time.c src/time_sync.c src/main.c
BUILD_DIR ?= build
HEADERS = $(wildcard include/*.h)
MOTOR_SOURCES = src/motor_protocol.c src/motor_transport.c src/motor_session.c
FILTER_TEST_SOURCES = tests/test_filter_lifecycle.c src/controller.c src/alpaca.c src/alpaca_contract.c src/astronomy.c src/site_store.c src/image_frame.c src/filter_binding.c src/filter_control.c
.PHONY: all clean test-filter
all: $(BUILD_DIR)/dwarf-mini-alpaca $(BUILD_DIR)/bilbo $(BUILD_DIR)/dwarf-wifi-setup $(BUILD_DIR)/dwarf-mini-motor-probe
$(BUILD_DIR):
	mkdir -p $@
$(BUILD_DIR)/dwarf-mini-alpaca: $(SOURCES) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) $(SOURCES) $(LDLIBS) -o $@
# The device bundle keeps the existing immutable candidate basename.
$(BUILD_DIR)/bilbo: $(BUILD_DIR)/dwarf-mini-alpaca
	cp $< $@
$(BUILD_DIR)/wifi_setup_page.h: web/wifi-setup.html tools/embed_wifi_setup.py | $(BUILD_DIR)
	python3 tools/embed_wifi_setup.py $< $@
$(BUILD_DIR)/dwarf-wifi-setup: tools/wifi_setup.c $(BUILD_DIR)/wifi_setup_page.h | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -I$(BUILD_DIR) $< -o $@
$(BUILD_DIR)/dwarf-mini-motor-probe: tools/mini_motor_probe.c $(MOTOR_SOURCES) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) $(MOTOR_SOURCES) $< $(LDLIBS) -o $@
$(BUILD_DIR)/test-filter-lifecycle: $(FILTER_TEST_SOURCES) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) $(FILTER_TEST_SOURCES) $(LDLIBS) -o $@
test-filter: $(BUILD_DIR)/test-filter-lifecycle
	./$(BUILD_DIR)/test-filter-lifecycle
clean:
	rm -rf build

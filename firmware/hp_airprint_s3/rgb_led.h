#pragma once

#include "config_store.h"
#include <stdint.h>

void rgb_led_init(const AppConfig *cfg);
void rgb_led_apply_config(const AppConfig *cfg);

// Trigger bright white identify flash (called from IPP Identify-Printer or Web UI).
void rgb_led_identify(uint32_t duration_ms = 2400);

// Temporarily preview a specific RGB color on the physical LED (e.g. while picking a status color).
void rgb_led_preview(uint8_t r, uint8_t g, uint8_t b, uint32_t duration_ms = 1600);

// Call regularly from loop().
void rgb_led_loop(bool ap_mode, bool wifi_ok, bool usb_ok, bool printing, bool error_state);

// Helpers for Web UI JSON serialization
const char *rgb_mode_to_str(uint8_t mode);
uint8_t rgb_mode_from_str(const char *s);

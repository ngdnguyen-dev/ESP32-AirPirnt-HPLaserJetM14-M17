#pragma once

#include <Arduino.h>
#include <stdint.h>

enum RgbMode : uint8_t {
  RGB_OFF = 0,
  RGB_STATUS = 1,
  RGB_SOLID = 2,
  RGB_RAINBOW = 3,
  RGB_BREATHE = 4
};

struct AppConfig {
  char wifi_ssid[64];
  char wifi_pass[64];
  char printer_name[64];
  char hostname[48];
  uint8_t rgb_mode;       // RgbMode (default RGB_STATUS)
  uint8_t rgb_brightness; // 0..100 (default 25)
  uint8_t rgb_r;          // 0..255
  uint8_t rgb_g;          // 0..255
  uint8_t rgb_b;          // 0..255
  uint8_t rgb_pin;        // GPIO 48 (default) or 38
};

void config_load(AppConfig *cfg);
void config_save(const AppConfig *cfg);
void config_clear_wifi();

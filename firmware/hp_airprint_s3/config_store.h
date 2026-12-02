#pragma once

#include <Arduino.h>
#include <stdint.h>

#define FW_VERSION "1.5.0"
#define OTA_GITHUB_REPO "ngdnguyen-dev/ESP32-AirPirnt-HPLaserJetM14-M17"

enum RgbMode : uint8_t {
  RGB_OFF = 0,
  RGB_STATUS = 1,
  RGB_SOLID = 2,
  RGB_RAINBOW = 3,
  RGB_BREATHE = 4
};

// Default 0x00RRGGBB status colors
static constexpr uint32_t RGB_DEF_READY = 0x00DC41u;
static constexpr uint32_t RGB_DEF_PRINT = 0x00B4FFu;
static constexpr uint32_t RGB_DEF_NOUSB = 0xFF8C00u;
static constexpr uint32_t RGB_DEF_AP    = 0xA028FFu;
static constexpr uint32_t RGB_DEF_WIFI  = 0xFFC800u;
static constexpr uint32_t RGB_DEF_ERROR = 0xFF1400u;

struct AppConfig {
  char wifi_ssid[64];
  char wifi_pass[64];
  char printer_name[64];
  char hostname[48];
  uint8_t rgb_mode;       // RgbMode (default RGB_STATUS)
  uint8_t rgb_brightness; // 0..100 (default 25)
  uint8_t rgb_r;          // 0..255 (solid / breathe color)
  uint8_t rgb_g;          // 0..255
  uint8_t rgb_b;          // 0..255
  uint8_t rgb_pin;        // GPIO 48 (default) or 38
  // Per-state RGB status colors (0x00RRGGBB)
  uint32_t rgb_col_ready;
  uint32_t rgb_col_print;
  uint32_t rgb_col_nousb;
  uint32_t rgb_col_ap;
  uint32_t rgb_col_wifi;
  uint32_t rgb_col_error;
  // Hardware PAGECOUNT-based Smart Toner Tracker (CF248A default = 1000 pages)
  uint32_t toner_base_page; // Hardware pagecount at 100% (0xFFFFFFFF = uncalibrated)
  uint32_t toner_used_fb;   // Fallback NVS page counter if HW PAGECOUNT unavailable (0xFFFFFFFF = uncalibrated)
  uint16_t toner_yield;     // Rated pages per cartridge (default 1000)
};

void config_load(AppConfig *cfg);
void config_save(const AppConfig *cfg);
void config_clear_wifi();

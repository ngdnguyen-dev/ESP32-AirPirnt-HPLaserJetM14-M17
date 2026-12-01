#pragma once

#include <Arduino.h>

struct AppConfig {
  char wifi_ssid[64];
  char wifi_pass[64];
  char printer_name[64];
  char hostname[48];
};

void config_load(AppConfig *cfg);
void config_save(const AppConfig *cfg);
void config_clear_wifi();

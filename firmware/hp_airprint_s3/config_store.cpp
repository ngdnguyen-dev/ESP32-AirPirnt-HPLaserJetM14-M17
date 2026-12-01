#include "config_store.h"
#include <Preferences.h>
#include <string.h>

static const char *NVS_NS = "airprint";

static void sanitize_hostname(char *s, size_t cap) {
  size_t w = 0;
  for (size_t i = 0; s[i] && w + 1 < cap; i++) {
    char c = s[i];
    if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-') {
      s[w++] = c;
    } else if (c == ' ' || c == '_') {
      s[w++] = '-';
    }
  }
  while (w > 0 && s[w - 1] == '-') w--;
  s[w] = '\0';
  if (w == 0) strlcpy(s, "hp-airprint", cap);
}

static void clamp_rgb(AppConfig *cfg) {
  if (cfg->rgb_mode > RGB_BREATHE) cfg->rgb_mode = RGB_STATUS;
  if (cfg->rgb_brightness > 100) cfg->rgb_brightness = 100;
  if (cfg->rgb_pin == 0 || cfg->rgb_pin > 48) cfg->rgb_pin = 48;
}

void config_load(AppConfig *cfg) {
  memset(cfg, 0, sizeof(*cfg));
  // Defaults
  strlcpy(cfg->printer_name, "HP LaserJet M15a (ESP32)", sizeof(cfg->printer_name));
  strlcpy(cfg->hostname, "hp-airprint", sizeof(cfg->hostname));
  cfg->rgb_mode = RGB_STATUS;
  cfg->rgb_brightness = 25;
  cfg->rgb_r = 0;
  cfg->rgb_g = 140;
  cfg->rgb_b = 255;
  cfg->rgb_pin = 48;

  Preferences p;
  if (p.begin(NVS_NS, true)) {
    String ssid = p.getString("ssid", "");
    String pass = p.getString("pass", "");
    String name = p.getString("name", "HP LaserJet M15a (ESP32)");
    String host = p.getString("host", "hp-airprint");
    cfg->rgb_mode = p.getUChar("rgb_mode", RGB_STATUS);
    cfg->rgb_brightness = p.getUChar("rgb_bri", 25);
    cfg->rgb_r = p.getUChar("rgb_r", 0);
    cfg->rgb_g = p.getUChar("rgb_g", 140);
    cfg->rgb_b = p.getUChar("rgb_b", 255);
    cfg->rgb_pin = p.getUChar("rgb_pin", 48);
    p.end();

    strlcpy(cfg->wifi_ssid, ssid.c_str(), sizeof(cfg->wifi_ssid));
    strlcpy(cfg->wifi_pass, pass.c_str(), sizeof(cfg->wifi_pass));
    strlcpy(cfg->printer_name, name.c_str(), sizeof(cfg->printer_name));
    strlcpy(cfg->hostname, host.c_str(), sizeof(cfg->hostname));
  }
  sanitize_hostname(cfg->hostname, sizeof(cfg->hostname));
  clamp_rgb(cfg);
}

void config_save(const AppConfig *cfg) {
  AppConfig clean = *cfg;
  if (!clean.printer_name[0]) {
    strlcpy(clean.printer_name, "HP LaserJet M15a (ESP32)", sizeof(clean.printer_name));
  }
  sanitize_hostname(clean.hostname, sizeof(clean.hostname));
  clamp_rgb(&clean);

  Preferences p;
  if (p.begin(NVS_NS, false)) {
    p.putString("ssid", clean.wifi_ssid);
    p.putString("pass", clean.wifi_pass);
    p.putString("name", clean.printer_name);
    p.putString("host", clean.hostname);
    p.putUChar("rgb_mode", clean.rgb_mode);
    p.putUChar("rgb_bri", clean.rgb_brightness);
    p.putUChar("rgb_r", clean.rgb_r);
    p.putUChar("rgb_g", clean.rgb_g);
    p.putUChar("rgb_b", clean.rgb_b);
    p.putUChar("rgb_pin", clean.rgb_pin);
    p.end();
  }
}

void config_clear_wifi() {
  Preferences p;
  if (p.begin(NVS_NS, false)) {
    p.remove("ssid");
    p.remove("pass");
    p.end();
  }
}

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

void config_load(AppConfig *cfg) {
  memset(cfg, 0, sizeof(*cfg));
  Preferences p;
  if (p.begin(NVS_NS, true)) {
    String ssid = p.getString("ssid", "");
    String pass = p.getString("pass", "");
    String name = p.getString("name", "HP LaserJet M15a (ESP32)");
    String host = p.getString("host", "hp-airprint");
    p.end();

    strlcpy(cfg->wifi_ssid, ssid.c_str(), sizeof(cfg->wifi_ssid));
    strlcpy(cfg->wifi_pass, pass.c_str(), sizeof(cfg->wifi_pass));
    strlcpy(cfg->printer_name, name.c_str(), sizeof(cfg->printer_name));
    strlcpy(cfg->hostname, host.c_str(), sizeof(cfg->hostname));
  } else {
    strlcpy(cfg->printer_name, "HP LaserJet M15a (ESP32)", sizeof(cfg->printer_name));
    strlcpy(cfg->hostname, "hp-airprint", sizeof(cfg->hostname));
  }
  sanitize_hostname(cfg->hostname, sizeof(cfg->hostname));
}

void config_save(const AppConfig *cfg) {
  AppConfig clean = *cfg;
  if (!clean.printer_name[0]) {
    strlcpy(clean.printer_name, "HP LaserJet M15a (ESP32)", sizeof(clean.printer_name));
  }
  sanitize_hostname(clean.hostname, sizeof(clean.hostname));

  Preferences p;
  if (p.begin(NVS_NS, false)) {
    p.putString("ssid", clean.wifi_ssid);
    p.putString("pass", clean.wifi_pass);
    p.putString("name", clean.printer_name);
    p.putString("host", clean.hostname);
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

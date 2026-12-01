#include "airprint_mdns.h"
#include "ipp_probe.h"
#include "log_ring.h"

#include "mdns.h"
#include <string.h>

static const char *TAG = "MDNS";
static bool s_started = false;

static void register_services(const char *hostname, const char *printer_name) {
  PrinterCaps caps;
  ipp_caps_get(&caps);

  char adminurl[96];
  char product[112];
  snprintf(adminurl, sizeof(adminurl), "http://%s.local/", hostname);
  snprintf(product, sizeof(product), "(%s)", caps.make_model[0] ? caps.make_model : "HP LaserJet Pro M14-M17");

  const char *ty = caps.make_model[0] ? caps.make_model : "HP LaserJet M15a";
  const char *pdl = caps.pdl[0] ? caps.pdl : "image/urf,image/pwg-raster,application/octet-stream";
  const char *urf = caps.urf[0] ? caps.urf : "V1.4,W8,SRGB24,CP1,RS300-600,DM1,PQ4";
  const char *uuid = caps.uuid[0] ? caps.uuid : "45535033-3253-4300-8000-000000000001";
  const char *mfg = caps.usb_mfg[0] ? caps.usb_mfg : "HP";
  const char *mdl = caps.usb_mdl[0] ? caps.usb_mdl : "HP LaserJet M14-M17";

  // Web UI HTTP service on port 80
  mdns_service_add(printer_name, "_http", "_tcp", 80, nullptr, 0);

  // Apple AirPrint / Bonjour Printing / IPP Everywhere TXT records on port 631
  mdns_txt_item_t txt[] = {
    {"txtvers", "1"},
    {"qtotal", "1"},
    {"rp", "ipp/print"},
    {"ty", ty},
    {"product", product},
    {"note", "ESP32-S3 AirPrint"},
    {"adminurl", adminurl},
    {"priority", "50"},
    {"pdl", pdl},
    {"URF", urf},
    {"UUID", uuid},
    {"Color", caps.color ? "T" : "F"},
    {"Duplex", caps.duplex ? "T" : "F"},
    {"Copies", "T"},
    {"kind", "document"},
    {"PaperMax", "legal-A4"},
    {"usb_MFG", mfg},
    {"usb_MDL", mdl},
    {"air", "none"},
    {"Transparent", "T"},
    {"Binary", "T"},
    {"TBCP", "F"},
    {"Scan", "F"},
    {"Fax", "F"}
  };

  esp_err_t err = mdns_service_add(printer_name, "_ipp", "_tcp", 631,
                                   txt, sizeof(txt) / sizeof(txt[0]));
  if (err != ESP_OK) {
    log_printf(TAG, "mdns_service_add(_ipp) failed: %s", esp_err_to_name(err));
    return;
  }

  // CRITICAL for iPhone/iPad AirPrint discovery: _universal._sub._ipp._tcp
  err = mdns_service_subtype_add_for_host(printer_name, "_ipp", "_tcp", nullptr, "_universal");
  if (err != ESP_OK) {
    log_printf(TAG, "subtype _universal failed: %s", esp_err_to_name(err));
  }
  // Standard IPP Everywhere subtype (macOS, Android Mopria, Linux, Windows)
  mdns_service_subtype_add_for_host(printer_name, "_ipp", "_tcp", nullptr, "_print");

  log_printf(TAG, "AirPrint advertised: \"%s\" at %s.local:631 (URF=%s)",
             printer_name, hostname, urf);
}

bool airprint_mdns_start(const char *hostname, const char *printer_name) {
  if (s_started) {
    airprint_mdns_update(hostname, printer_name);
    return true;
  }
  esp_err_t err = mdns_init();
  if (err != ESP_OK) {
    log_printf(TAG, "mdns_init failed: %s", esp_err_to_name(err));
    return false;
  }
  mdns_hostname_set(hostname);
  mdns_instance_name_set(printer_name);
  s_started = true;
  register_services(hostname, printer_name);
  return true;
}

void airprint_mdns_update(const char *hostname, const char *printer_name) {
  if (!s_started) {
    airprint_mdns_start(hostname, printer_name);
    return;
  }
  mdns_service_remove_all();
  mdns_hostname_set(hostname);
  mdns_instance_name_set(printer_name);
  register_services(hostname, printer_name);
}

void airprint_mdns_stop() {
  if (!s_started) return;
  mdns_service_remove_all();
  mdns_free();
  s_started = false;
}

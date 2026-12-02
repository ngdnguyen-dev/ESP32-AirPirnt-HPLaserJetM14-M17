#include "web_ui.h"
#include "web_assets.h"
#include "usb_ipp.h"
#include "ipp_probe.h"
#include "ipp_proxy.h"
#include "airprint_mdns.h"
#include "rgb_led.h"
#include "ota_github.h"
#include "log_ring.h"

#include <WiFi.h>
#include <time.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Update.h>
#include <esp_ota_ops.h>
#include <esp_system.h>
#include <esp_task_wdt.h>

static const char *web_reset_reason_str() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON:   return "poweron";
    case ESP_RST_EXT:       return "ext_pin";
    case ESP_RST_SW:        return "sw_reboot";
    case ESP_RST_PANIC:     return "panic";
    case ESP_RST_INT_WDT:   return "int_wdt";
    case ESP_RST_TASK_WDT:  return "task_wdt";
    case ESP_RST_WDT:       return "other_wdt";
    case ESP_RST_DEEPSLEEP: return "deepsleep";
    case ESP_RST_BROWNOUT:  return "brownout";
    case ESP_RST_SDIO:      return "sdio";
    case ESP_RST_USB:       return "usb";
    case ESP_RST_JTAG:      return "jtag";
    default:                return "unknown";
  }
}

static const char *TAG = "WEB";

static WebServer s_srv(80);
static DNSServer s_dns;
static AppConfig *s_cfg = nullptr;
static bool s_ap_mode = false;
static bool s_dns_running = false;
static bool s_reboot_pending = false;
static uint32_t s_reboot_at = 0;

// Web OTA upload session state
static bool s_ota_active = false;
static bool s_ota_started = false;
static bool s_ota_ok = false;
static size_t s_ota_written = 0;
static uint32_t s_ota_last_led = 0;
static bool s_ota_led_phase = false;
static String s_ota_err;

static String json_escape(const char *s) {
  String out;
  if (!s) return out;
  out.reserve(strlen(s) + 8);
  for (; *s; s++) {
    char c = *s;
    if (c == '"') out += "\\\"";
    else if (c == '\\') out += "\\\\";
    else if (c == '\n') out += "\\n";
    else if (c == '\r') out += "\\r";
    else if (c == '\t') out += "\\t";
    else if ((uint8_t)c >= 0x20) out += c;
  }
  return out;
}

static bool serve_static_asset(const char *path) {
  const WebAsset *a = web_asset_find(path);
  if (!a) return false;

  if (s_srv.hasHeader("If-None-Match") && s_srv.header("If-None-Match") == a->etag) {
    s_srv.sendHeader("ETag", a->etag);
    s_srv.send(304, "", "");
    return true;
  }

  s_srv.sendHeader("Content-Encoding", "gzip");
  s_srv.sendHeader("ETag", a->etag);
  if (strncmp(a->path, "/assets/", 8) == 0) {
    s_srv.sendHeader("Cache-Control", "public, max-age=31536000, immutable");
  } else {
    s_srv.sendHeader("Cache-Control", "no-cache");
  }
  s_srv.send_P(200, a->content_type, (const char *)a->data, a->len);
  return true;
}

static void handle_root() {
  if (!serve_static_asset("/index.html")) {
    s_srv.send(500, "text/plain", "Web UI assets missing");
  }
}

static void handle_state() {
  static uint32_t last_ps_ms = 0;
  ProxyStats p;
  ipp_proxy_get_stats(&p);
  if (p.active_job_id == 0 && usb_ipp_has_ipp_channels() && (millis() - last_ps_ms) >= 5000) {
    last_ps_ms = millis();
    uint8_t ps = 0x18;
    usb_ipp_get_port_status(&ps);
  }

  UsbPrinterInfo u;
  usb_ipp_get_info(&u);
  PrinterCaps c;
  ipp_caps_get(&c);
  ProxyJob jobs[PROXY_MAX_JOBS];
  size_t njobs = ipp_proxy_get_jobs(jobs, PROXY_MAX_JOBS);

  String ip = s_ap_mode ? WiFi.softAPIP().toString() : WiFi.localIP().toString();
  char vp[16];
  snprintf(vp, sizeof(vp), "%04X:%04X", u.vid, u.pid);

  bool dry_run = ipp_proxy_get_dry_run();
  const char *pstate = "idle";
  if (p.active_job_id != 0 || c.state == 4) pstate = "processing";
  else if ((!u.has_raw_printer && !dry_run) || (u.has_raw_printer && ((u.port_status & 0x20) || !(u.port_status & 0x08))) || c.state == 5) pstate = "stopped";

  const char *pmessage = dry_run ? "Ready (Dry-Run)" : "Ready";
  if (!u.connected && !dry_run) pmessage = "Printer not connected";
  else if (!u.has_raw_printer && !dry_run) pmessage = "USB connected (no Printer interface)";
  else if (u.has_raw_printer && (u.port_status & 0x20)) pmessage = "Out of paper";
  else if (u.has_raw_printer && !(u.port_status & 0x08)) pmessage = "Printer error";
  else if (p.active_job_id != 0) pmessage = dry_run ? "Printing (Dry-Run)" : "Printing";
  else if (c.state == 5 && !dry_run) pmessage = "Stopped";

  String j;
  j.reserve(2600);
  j += "{";

  // 1) Svelte UI standard `printer` snapshot
  j += "\"printer\":{";
  j += "\"name\":\"" + json_escape(s_cfg ? s_cfg->printer_name : "HP LaserJet") + "\",";
  j += "\"model\":\"" + json_escape(c.make_model[0] ? c.make_model : u.product) + "\",";
  j += "\"connected\":" + String((u.has_ipp_usb || dry_run) ? "true" : "false") + ",";
  j += "\"state\":\"" + String(pstate) + "\",";
  j += "\"message\":\"" + json_escape(pmessage) + "\",";

  // reasons array (live EP0 paper-out/fault first, then probed reasons)
  j += "\"reasons\":[";
  bool first_reason = true;
  bool has_live_paper = u.has_raw_printer && ((u.port_status & 0x20) != 0);
  bool has_live_err = u.has_raw_printer && ((u.port_status & 0x08) == 0);
  if (has_live_paper) {
    j += "\"media-empty-error\"";
    first_reason = false;
  } else if (has_live_err) {
    j += "\"other-error\"";
    first_reason = false;
  }
  if (u.connected && c.probed && c.state_reasons[0] && strcmp(c.state_reasons, "none") != 0) {
    const char *rp = c.state_reasons;
    while (*rp) {
      const char *comma = strchr(rp, ',');
      size_t rlen = comma ? (size_t)(comma - rp) : strlen(rp);
      if (rlen > 0 && !(rlen == 4 && strncmp(rp, "none", 4) == 0)) {
        char tok[64];
        if (rlen >= sizeof(tok)) rlen = sizeof(tok) - 1;
        memcpy(tok, rp, rlen);
        tok[rlen] = '\0';
        bool dup = (has_live_paper && (strcmp(tok, "media-empty") == 0 || strcmp(tok, "media-empty-error") == 0)) ||
                   (has_live_err && strcmp(tok, "other-error") == 0);
        if (!dup) {
          if (!first_reason) j += ",";
          j += "\"" + json_escape(tok) + "\"";
          first_reason = false;
        }
      }
      if (!comma) break;
      rp = comma + 1;
    }
  }
  if (u.has_raw_printer && c.toner_level >= 0 && c.toner_level <= 10) {
    if (!first_reason) j += ",";
    j += "\"toner-low-warning\"";
  }
  j += "],";

  // supplies (Black toner - emitted when calibrated against hardware PAGECOUNT)
  j += "\"supplies\":[";
  if (u.has_raw_printer && c.toner_level >= 0) {
    j += "{\"name\":\"Black Toner (CF248A)\",\"color\":\"#111827\",\"level\":" + String(c.toner_level) + "}";
  }
  j += "],";

  j += "\"active\":" + String(p.active_job_id) + ",";
  j += "\"jobs\":[";
  for (size_t i = 0; i < njobs; i++) {
    if (i > 0) j += ",";
    j += "{\"id\":" + String(jobs[i].id) + ",";
    j += "\"name\":\"" + json_escape(jobs[i].name) + "\",";
    j += "\"user\":\"" + json_escape(jobs[i].user) + "\",";
    j += "\"state\":\"" + json_escape(jobs[i].state) + "\",";
    j += "\"reason\":\"" + json_escape(jobs[i].reason) + "\",";
    j += "\"pages\":" + String(jobs[i].pages) + ",";
    j += "\"bytes\":" + String(jobs[i].bytes) + ",";
    j += "\"time\":" + String((unsigned long)jobs[i].time) + "}";
  }
  j += "]";
  j += "},";

  // 2) Extended HP / USB / Wi-Fi diagnostics for SettingsView
  j += "\"usb\":{";
  j += "\"connected\":" + String(u.connected ? "true" : "false") + ",";
  j += "\"has_ipp_usb\":" + String(u.has_ipp_usb ? "true" : "false") + ",";
  j += "\"ipp_channels\":" + String(u.ipp_channel_count) + ",";
  j += "\"vid_pid\":\"" + String(vp) + "\",";
  j += "\"manufacturer\":\"" + json_escape(u.manufacturer) + "\",";
  j += "\"product\":\"" + json_escape(u.product) + "\",";
  j += "\"serial\":\"" + json_escape(u.serial) + "\",";
  j += "\"interfaces\":\"" + json_escape(u.iface_summary) + "\",";
  j += "\"ieee1284\":\"" + json_escape(u.ieee1284_id) + "\"";
  j += "},";

  j += "\"ipp\":{";
  j += "\"probed\":" + String(c.probed ? "true" : "false") + ",";
  j += "\"make_model\":\"" + json_escape(c.make_model) + "\",";
  j += "\"urf\":\"" + json_escape(c.urf) + "\",";
  j += "\"pdl\":\"" + json_escape(c.pdl) + "\",";
  j += "\"uuid\":\"" + json_escape(c.uuid) + "\",";
  j += "\"state\":" + String(c.state) + ",";
  j += "\"state_reasons\":\"" + json_escape(c.state_reasons) + "\",";
  j += "\"toner_level\":" + String(c.toner_level) + ",";
  j += "\"preferred_dpi\":" + String(c.preferred_dpi) + ",";
  j += "\"color\":" + String(c.color ? "true" : "false");
  j += "},";

  j += "\"proxy\":{";
  j += "\"total_requests\":" + String(p.total_requests) + ",";
  j += "\"print_requests\":" + String(p.print_requests) + ",";
  j += "\"bytes_sent\":" + String((unsigned long)p.bytes_sent_to_printer) + ",";
  j += "\"errors\":" + String(p.errors);
  j += "},";

  j += "\"net\":{";
  j += "\"ap_mode\":" + String(s_ap_mode ? "true" : "false") + ",";
  j += "\"ssid\":\"" + json_escape(s_ap_mode ? "HP-AirPrint-Setup" : WiFi.SSID().c_str()) + "\",";
  j += "\"ip\":\"" + ip + "\",";
  j += "\"rssi\":" + String(s_ap_mode ? 0 : WiFi.RSSI());
  j += "},";

  j += "\"cfg\":{";
  j += "\"wifi_ssid\":\"" + json_escape(s_cfg ? s_cfg->wifi_ssid : "") + "\",";
  j += "\"printer_name\":\"" + json_escape(s_cfg ? s_cfg->printer_name : "") + "\",";
  j += "\"hostname\":\"" + json_escape(s_cfg ? s_cfg->hostname : "") + "\"";
  j += "},";

  char hex_col[10];
  snprintf(hex_col, sizeof(hex_col), "#%02x%02x%02x",
           s_cfg ? s_cfg->rgb_r : 0, s_cfg ? s_cfg->rgb_g : 140, s_cfg ? s_cfg->rgb_b : 255);
  auto fmt24 = [](uint32_t c) -> String {
    char b[10];
    snprintf(b, sizeof(b), "#%06lx", (unsigned long)(c & 0xFFFFFFu));
    return String(b);
  };
  j += "\"rgb\":{";
  j += "\"mode\":\"" + String(rgb_mode_to_str(s_cfg ? s_cfg->rgb_mode : RGB_STATUS)) + "\",";
  j += "\"brightness\":" + String(s_cfg ? s_cfg->rgb_brightness : 25) + ",";
  j += "\"color\":\"" + String(hex_col) + "\",";
  j += "\"pin\":" + String(s_cfg ? s_cfg->rgb_pin : 48) + ",";
  j += "\"status_colors\":{";
  j += "\"ready\":\"" + fmt24(s_cfg ? s_cfg->rgb_col_ready : RGB_DEF_READY) + "\",";
  j += "\"print\":\"" + fmt24(s_cfg ? s_cfg->rgb_col_print : RGB_DEF_PRINT) + "\",";
  j += "\"nousb\":\"" + fmt24(s_cfg ? s_cfg->rgb_col_nousb : RGB_DEF_NOUSB) + "\",";
  j += "\"ap\":\""    + fmt24(s_cfg ? s_cfg->rgb_col_ap    : RGB_DEF_AP)    + "\",";
  j += "\"wifi\":\""  + fmt24(s_cfg ? s_cfg->rgb_col_wifi  : RGB_DEF_WIFI)  + "\",";
  j += "\"error\":\"" + fmt24(s_cfg ? s_cfg->rgb_col_error : RGB_DEF_ERROR) + "\"";
  j += "}},";

  j += "\"toner\":{";
  j += "\"page_count\":" + String((long)c.page_count) + ",";
  j += "\"calibrated\":" + String((s_cfg && (s_cfg->toner_base_page != 0xFFFFFFFFu || s_cfg->toner_used_fb != 0xFFFFFFFFu)) ? "true" : "false") + ",";
  j += "\"level\":" + String(c.toner_level) + ",";
  j += "\"remaining\":" + String((long)c.toner_remaining) + ",";
  j += "\"yield\":" + String(s_cfg ? s_cfg->toner_yield : 1000) + ",";
  j += "\"base_page\":" + String((unsigned long)(s_cfg ? s_cfg->toner_base_page : 0xFFFFFFFFu));
  j += "},";

  const esp_partition_t *run_part = esp_ota_get_running_partition();
  time_t now_t = time(nullptr);
  bool time_synced = (now_t >= 1700000000L);
  j += "\"sys\":{";
  j += "\"free_heap\":" + String(ESP.getFreeHeap()) + ",";
  j += "\"min_free_heap\":" + String(ESP.getMinFreeHeap()) + ",";
  j += "\"psram_total\":" + String(ESP.getPsramSize()) + ",";
  j += "\"psram_free\":" + String(ESP.getFreePsram()) + ",";
  j += "\"uptime_s\":" + String(millis() / 1000UL) + ",";
  j += "\"reset_reason\":\"" + String(web_reset_reason_str()) + "\",";
  j += "\"dry_run\":" + String(dry_run ? "true" : "false") + ",";
  j += "\"time_synced\":" + String(time_synced ? "true" : "false") + ",";
  j += "\"epoch\":" + String(time_synced ? (unsigned long)now_t : 0UL) + ",";
  j += "\"fw_version\":\"" + String(FW_VERSION) + "\",";
  j += "\"build_date\":\"" + String(__DATE__ " " __TIME__) + "\",";
  j += "\"ota_max\":" + String((unsigned long)ESP.getFreeSketchSpace()) + ",";
  j += "\"ota_part\":\"" + json_escape(run_part ? run_part->label : "app0") + "\",";
  j += "\"ota_repo\":\"" + String(OTA_GITHUB_REPO) + "\"";
  j += "}";
  j += "}";

  s_srv.sendHeader("Cache-Control", "no-store");
  s_srv.send(200, "application/json", j);
}

static void handle_scan() {
  if (WiFi.scanComplete() == WIFI_SCAN_RUNNING) {
    uint32_t t0 = millis();
    while (WiFi.scanComplete() == WIFI_SCAN_RUNNING && (millis() - t0) < 3000) {
      esp_task_wdt_reset();
      delay(25);
    }
  }
  WiFi.scanDelete();
  esp_task_wdt_reset();
  int n = WiFi.scanNetworks(false, false, false, 180);
  esp_task_wdt_reset();
  String j = "[";
  for (int i = 0; i < n; i++) {
    if (i > 0) j += ",";
    j += "{\"ssid\":\"" + json_escape(WiFi.SSID(i).c_str()) + "\",";
    j += "\"rssi\":" + String(WiFi.RSSI(i)) + ",";
    j += "\"open\":" + String(WiFi.encryptionType(i) == WIFI_AUTH_OPEN ? "true" : "false") + "}";
  }
  j += "]";
  WiFi.scanDelete();
  s_srv.send(200, "application/json", j);
}

static void handle_config() {
  if (!s_cfg) {
    s_srv.send(500, "application/json", "{\"ok\":false,\"message\":\"No config\"}");
    return;
  }
  String ssid = s_srv.arg("ssid");
  String pass = s_srv.arg("pass");
  String name = s_srv.arg("name");
  String host = s_srv.arg("host");

  ssid.trim();
  name.trim();
  host.trim();
  if (ssid.length() == 0) {
    s_srv.send(400, "application/json", "{\"ok\":false,\"message\":\"Wi-Fi SSID cannot be empty\"}");
    return;
  }

  bool same_ssid = (strcmp(s_cfg->wifi_ssid, ssid.c_str()) == 0);
  strlcpy(s_cfg->wifi_ssid, ssid.c_str(), sizeof(s_cfg->wifi_ssid));
  if (!same_ssid || pass.length() > 0) {
    strlcpy(s_cfg->wifi_pass, pass.c_str(), sizeof(s_cfg->wifi_pass));
  }
  if (name.length() > 0) strlcpy(s_cfg->printer_name, name.c_str(), sizeof(s_cfg->printer_name));
  if (host.length() > 0) strlcpy(s_cfg->hostname, host.c_str(), sizeof(s_cfg->hostname));

  config_save(s_cfg);
  log_printf(TAG, "Saved config: SSID=\"%s\" Name=\"%s\" Host=\"%s\"",
             s_cfg->wifi_ssid, s_cfg->printer_name, s_cfg->hostname);

  s_srv.send(200, "application/json",
             "{\"ok\":true,\"message\":\"Saved! ESP32-S3 is rebooting to connect to the new Wi-Fi...\"}");
  s_reboot_pending = true;
  s_reboot_at = millis() + 2000;
}

static void handle_probe() {
  bool ok = ipp_probe_printer();
  if (ok && s_cfg && !s_ap_mode) {
    airprint_mdns_update(s_cfg->hostname, s_cfg->printer_name);
  }
  String resp = String("{\"ok\":") + (ok ? "true" : "false") +
                ",\"message\":\"" + (ok ? "USB printer probed and AirPrint refreshed." : "Could not probe USB printer (check USB OTG cable).") + "\"}";
  s_srv.send(200, "application/json", resp);
}

static void handle_testprint() {
  String msg;
  bool ok = ipp_send_test_page(msg);
  ipp_proxy_record_job("Test Page (A4)", "Web UI", ok, 0, ok ? 1 : 0);
  String resp = String("{\"ok\":") + (ok ? "true" : "false") +
                ",\"message\":\"" + json_escape(msg.c_str()) + "\"}";
  s_srv.send(200, "application/json", resp);
}

static void handle_usbreset() {
  SoftResetResult res = {};
  bool ok = ipp_soft_reset_printer(&res);
  if (ok && s_cfg && !s_ap_mode) {
    airprint_mdns_update(s_cfg->hostname, s_cfg->printer_name);
  }
  const char *msg = "Soft reset failed (printer not connected).";
  if (ok) {
    msg = res.ready
            ? "Soft reset complete (USB SOFT_RESET + PJL EOJ/RESET). Printer is Ready."
            : "Soft reset sent, but printer still reports an error (check paper / cover / jam).";
  }
  String resp = "{";
  resp += "\"ok\":" + String(ok ? "true" : "false") + ",";
  resp += "\"usb_reset\":" + String(res.usb_reset_ok ? "true" : "false") + ",";
  resp += "\"pjl_reset\":" + String(res.pjl_reset_ok ? "true" : "false") + ",";
  resp += "\"ready\":" + String(res.ready ? "true" : "false") + ",";
  resp += "\"port_status\":" + String((unsigned)res.port_status) + ",";
  resp += "\"state_reasons\":\"" + json_escape(res.state_reasons) + "\",";
  resp += "\"message\":\"" + json_escape(msg) + "\"";
  resp += "}";
  s_srv.send(200, "application/json", resp);
}

static void handle_ota_upload() {
  HTTPUpload &up = s_srv.upload();

  if (up.status == UPLOAD_FILE_START) {
    s_ota_active = true;
    s_ota_started = false;
    s_ota_ok = false;
    s_ota_written = 0;
    s_ota_err = "";
    s_ota_last_led = 0;
    s_ota_led_phase = false;

    if (ota_github_is_running()) {
      s_ota_err = "GitHub OTA is already in progress";
      s_ota_active = false;
      return;
    }

    ProxyStats p;
    ipp_proxy_get_stats(&p);
    if (p.active_job_id != 0) {
      s_ota_err = "Printer is busy with an active print job";
      s_ota_active = false;
      log_printf(TAG, "OTA rejected: active print job #%u", (unsigned)p.active_job_id);
      return;
    }

    log_printf(TAG, "OTA upload started: %s", up.filename.c_str());
    rgb_led_preview(0, 140, 255, 30000);
  } else if (up.status == UPLOAD_FILE_WRITE) {
    if (!s_ota_active || s_ota_err.length() > 0 || up.currentSize == 0) return;

    if (!s_ota_started) {
      // Validate ESP32-S3 application image header before touching flash
      if (up.buf[0] != 0xE9) {
        s_ota_err = "Invalid firmware file (missing 0xE9 ESP32 header)";
        s_ota_active = false;
        log_printf(TAG, "OTA rejected: bad magic 0x%02X", up.buf[0]);
        rgb_led_preview(255, 20, 0, 2500);
        return;
      }
      if (up.currentSize >= 14) {
        uint16_t chip_id = (uint16_t)up.buf[12] | ((uint16_t)up.buf[13] << 8);
        if (chip_id != 0x0009) { // ESP_CHIP_ID_ESP32S3
          s_ota_err = "Wrong chip firmware (expected ESP32-S3 .ino.bin)";
          s_ota_active = false;
          log_printf(TAG, "OTA rejected: wrong chip_id=0x%04X (expected 0x0009)", chip_id);
          rgb_led_preview(255, 20, 0, 2500);
          return;
        }
      }
      if (up.currentSize >= 36) {
        // ESP-IDF esp_app_desc_t.magic_word (0xABCD5432 LE) sits at offset 32 in app .bin, NOT in bootloader/merged.bin
        uint32_t app_magic = (uint32_t)up.buf[32] | ((uint32_t)up.buf[33] << 8) |
                             ((uint32_t)up.buf[34] << 16) | ((uint32_t)up.buf[35] << 24);
        if (app_magic != 0xABCD5432u) {
          s_ota_err = "Not an app binary (upload hp_airprint_s3.ino.bin, not merged.bin)";
          s_ota_active = false;
          log_printf(TAG, "OTA rejected: missing ESP app descriptor (got 0x%08lX)", (unsigned long)app_magic);
          rgb_led_preview(255, 20, 0, 2500);
          return;
        }
      }

      if (!Update.begin(UPDATE_SIZE_UNKNOWN, U_FLASH)) {
        s_ota_err = String("Update.begin failed: ") + Update.errorString();
        s_ota_active = false;
        log_printf(TAG, "OTA %s", s_ota_err.c_str());
        rgb_led_preview(255, 20, 0, 2500);
        return;
      }
      s_ota_started = true;
    }

    size_t written = Update.write(up.buf, up.currentSize);
    if (written != up.currentSize) {
      s_ota_err = String("Flash write error: ") + Update.errorString();
      Update.abort();
      s_ota_active = false;
      log_printf(TAG, "OTA %s (at %u B)", s_ota_err.c_str(), (unsigned)s_ota_written);
      rgb_led_preview(255, 20, 0, 2500);
      return;
    }
    s_ota_written += written;
    esp_task_wdt_reset();

    uint32_t now = millis();
    if (now - s_ota_last_led >= 160) {
      s_ota_last_led = now;
      s_ota_led_phase = !s_ota_led_phase;
      if (s_ota_led_phase) rgb_led_preview(0, 190, 255, 5000);
      else rgb_led_preview(0, 40, 120, 5000);
    }
  } else if (up.status == UPLOAD_FILE_END) {
    if (s_ota_active && s_ota_started && s_ota_err.length() == 0) {
      if (s_ota_written < 65536) {
        Update.abort();
        s_ota_err = "Firmware file is too small";
        log_printf(TAG, "OTA rejected: only %u B received", (unsigned)s_ota_written);
        rgb_led_preview(255, 20, 0, 2500);
      } else if (Update.end(true)) {
        s_ota_ok = true;
        log_printf(TAG, "OTA SUCCESS! Flashed %u bytes -> rebooting into new partition...",
                   (unsigned)s_ota_written);
        rgb_led_preview(0, 255, 80, 4000);
      } else {
        s_ota_err = String("Update.end failed: ") + Update.errorString();
        log_printf(TAG, "OTA %s", s_ota_err.c_str());
        rgb_led_preview(255, 20, 0, 2500);
      }
    } else if (!s_ota_started && s_ota_err.length() == 0) {
      s_ota_err = "No firmware data received";
    }
    s_ota_active = false;
  } else if (up.status == UPLOAD_FILE_ABORTED) {
    if (s_ota_started) Update.abort();
    s_ota_err = "Upload aborted";
    s_ota_active = false;
    log_printf(TAG, "OTA upload aborted at %u B", (unsigned)s_ota_written);
    rgb_led_preview(255, 20, 0, 2500);
  }
}

static void handle_ota_done() {
  s_srv.sendHeader("Connection", "close");
  if (s_ota_ok) {
    String resp = "{\"ok\":true,\"bytes\":" + String((unsigned long)s_ota_written) +
                  ",\"message\":\"Firmware updated! Rebooting ESP32-S3...\"}";
    s_srv.send(200, "application/json", resp);
    s_reboot_pending = true;
    s_reboot_at = millis() + 1500;
  } else {
    String err = s_ota_err.length() ? s_ota_err : "No firmware file uploaded";
    String resp = "{\"ok\":false,\"message\":\"" + json_escape(err.c_str()) + "\"}";
    s_srv.send(400, "application/json", resp);
  }
}

static void handle_ota_github() {
  String url = s_srv.arg("url");
  String err;
  if (!ota_github_start(url.c_str(), err)) {
    String resp = "{\"ok\":false,\"message\":\"" + json_escape(err.c_str()) + "\"}";
    s_srv.send(400, "application/json", resp);
    return;
  }
  s_srv.send(200, "application/json", "{\"ok\":true,\"started\":true,\"message\":\"GitHub OTA started\"}");
}

static void handle_ota_status() {
  OtaGithubStatus st;
  ota_github_get_status(&st);
  String resp = "{";
  resp += "\"state\":\"" + json_escape(st.state) + "\",";
  resp += "\"written\":" + String((unsigned long)st.written) + ",";
  resp += "\"total\":" + String((unsigned long)st.total) + ",";
  resp += "\"percent\":" + String((unsigned)st.percent) + ",";
  resp += "\"message\":\"" + json_escape(st.message) + "\"";
  resp += "}";
  s_srv.sendHeader("Cache-Control", "no-store");
  s_srv.send(200, "application/json", resp);
}

static void handle_ota_check() {
  String resp;
  bool ok = ota_github_check_latest(resp);
  s_srv.sendHeader("Cache-Control", "no-store");
  s_srv.send(ok ? 200 : 502, "application/json", resp);
}

static bool parse_hex24(const String &raw, uint32_t &out) {
  String c = raw;
  c.trim();
  if (c.startsWith("#")) c = c.substring(1);
  if (c.length() != 6) return false;
  out = (uint32_t)strtoul(c.c_str(), nullptr, 16) & 0xFFFFFFu;
  return true;
}

static void handle_rgb() {
  if (!s_cfg) {
    s_srv.send(500, "application/json", "{\"ok\":false,\"message\":\"No config\"}");
    return;
  }
  if (s_srv.hasArg("reset_colors") && s_srv.arg("reset_colors") == "1") {
    s_cfg->rgb_col_ready = RGB_DEF_READY;
    s_cfg->rgb_col_print = RGB_DEF_PRINT;
    s_cfg->rgb_col_nousb = RGB_DEF_NOUSB;
    s_cfg->rgb_col_ap    = RGB_DEF_AP;
    s_cfg->rgb_col_wifi  = RGB_DEF_WIFI;
    s_cfg->rgb_col_error = RGB_DEF_ERROR;
  }
  if (s_srv.hasArg("mode")) {
    s_cfg->rgb_mode = rgb_mode_from_str(s_srv.arg("mode").c_str());
  }
  if (s_srv.hasArg("brightness")) {
    int b = s_srv.arg("brightness").toInt();
    if (b < 0) b = 0;
    if (b > 100) b = 100;
    s_cfg->rgb_brightness = (uint8_t)b;
  }
  uint32_t v = 0;
  if (s_srv.hasArg("color") && parse_hex24(s_srv.arg("color"), v)) {
    s_cfg->rgb_r = (uint8_t)((v >> 16) & 0xFFu);
    s_cfg->rgb_g = (uint8_t)((v >> 8) & 0xFFu);
    s_cfg->rgb_b = (uint8_t)(v & 0xFFu);
  }
  if (s_srv.hasArg("pin")) {
    int p = s_srv.arg("pin").toInt();
    if (p >= 1 && p <= 48) s_cfg->rgb_pin = (uint8_t)p;
  }
  if (s_srv.hasArg("c_ready") && parse_hex24(s_srv.arg("c_ready"), v)) s_cfg->rgb_col_ready = v;
  if (s_srv.hasArg("c_print") && parse_hex24(s_srv.arg("c_print"), v)) s_cfg->rgb_col_print = v;
  if (s_srv.hasArg("c_nousb") && parse_hex24(s_srv.arg("c_nousb"), v)) s_cfg->rgb_col_nousb = v;
  if (s_srv.hasArg("c_ap")    && parse_hex24(s_srv.arg("c_ap"),    v)) s_cfg->rgb_col_ap    = v;
  if (s_srv.hasArg("c_wifi")  && parse_hex24(s_srv.arg("c_wifi"),  v)) s_cfg->rgb_col_wifi  = v;
  if (s_srv.hasArg("c_err")   && parse_hex24(s_srv.arg("c_err"),   v)) s_cfg->rgb_col_error = v;

  rgb_led_apply_config(s_cfg);

  if (s_srv.hasArg("preview") && parse_hex24(s_srv.arg("preview"), v)) {
    rgb_led_preview((uint8_t)((v >> 16) & 0xFFu), (uint8_t)((v >> 8) & 0xFFu), (uint8_t)(v & 0xFFu), 1600);
  }

  bool persist = !(s_srv.hasArg("save") && s_srv.arg("save") == "0");
  if (persist) {
    config_save(s_cfg);
    log_printf(TAG, "RGB saved: mode=%s bri=%u%% color=#%02x%02x%02x pin=GPIO%u",
               rgb_mode_to_str(s_cfg->rgb_mode), s_cfg->rgb_brightness,
               s_cfg->rgb_r, s_cfg->rgb_g, s_cfg->rgb_b, s_cfg->rgb_pin);
  }
  s_srv.send(200, "application/json", "{\"ok\":true,\"message\":\"RGB LED settings updated.\"}");
}

static void handle_toner() {
  if (!s_cfg) {
    s_srv.send(500, "application/json", "{\"ok\":false,\"message\":\"No config\"}");
    return;
  }
  // Ensure we have latest hardware page count
  PrinterCaps c;
  ipp_caps_get(&c);
  int32_t pc = c.page_count;
  if (pc < 0 || (s_srv.hasArg("refresh") && s_srv.arg("refresh") == "1")) {
    int32_t fresh = ipp_refresh_pagecount();
    if (fresh >= 0) pc = fresh;
  }

  if (s_srv.hasArg("yield")) {
    long y = s_srv.arg("yield").toInt();
    if (y >= 100 && y <= 50000) s_cfg->toner_yield = (uint16_t)y;
  }

  String action = s_srv.arg("action");
  if (action == "clear") {
    s_cfg->toner_base_page = 0xFFFFFFFFu;
    s_cfg->toner_used_fb = 0xFFFFFFFFu;
    config_save(s_cfg);
    ipp_caps_recalc_toner();
    s_srv.send(200, "application/json", "{\"ok\":true,\"message\":\"Toner tracking cleared.\"}");
    return;
  }

  if (action == "refresh") {
    int32_t fresh = ipp_refresh_pagecount();
    String resp = String("{\"ok\":true,\"page_count\":") + String((long)fresh) + "}";
    s_srv.send(200, "application/json", resp);
    return;
  }

  int pct = 100;
  if (action == "refill") {
    pct = 100;
  } else if (s_srv.hasArg("percent")) {
    pct = s_srv.arg("percent").toInt();
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
  }

  uint32_t yield = s_cfg->toner_yield >= 100 ? s_cfg->toner_yield : 1000;
  uint32_t used = ((uint32_t)(100 - pct) * yield + 50u) / 100u;
  s_cfg->toner_used_fb = used;
  if (pc >= 0) {
    s_cfg->toner_base_page = ((uint32_t)pc > used) ? ((uint32_t)pc - used) : 0;
  } else {
    s_cfg->toner_base_page = 0xFFFFFFFFu; // Will auto-anchor once HW PAGECOUNT is read
  }
  config_save(s_cfg);
  ipp_caps_recalc_toner();

  log_printf(TAG, "Toner calibrated: pct=%d%% yield=%u hw_page=%ld used=%lu",
             pct, (unsigned)yield, (long)pc, (unsigned long)used);
  s_srv.send(200, "application/json", "{\"ok\":true,\"message\":\"Toner level updated!\"}");
}

static void handle_devmode() {
  if (s_srv.hasArg("on")) {
    String v = s_srv.arg("on");
    bool on = (v == "1" || v == "true" || v == "on");
    ipp_proxy_set_dry_run(on);
  }
  bool cur = ipp_proxy_get_dry_run();
  String resp = String("{\"ok\":true,\"dry_run\":") + (cur ? "true" : "false") + "}";
  s_srv.sendHeader("Cache-Control", "no-store");
  s_srv.send(200, "application/json", resp);
}

static void handle_identify() {
  rgb_led_identify(2600);
  log_printf(TAG, "RGB Identify flash triggered from Web UI");
  s_srv.send(200, "application/json", "{\"ok\":true,\"message\":\"Flashing RGB LED!\"}");
}

static void handle_reboot() {
  s_srv.send(200, "application/json", "{\"ok\":true,\"message\":\"Rebooting ESP32-S3...\"}");
  s_reboot_pending = true;
  s_reboot_at = millis() + 1000;
}

static void handle_logs() {
  s_srv.sendHeader("Cache-Control", "no-store");
  s_srv.send(200, "text/plain; charset=utf-8", log_ring_dump());
}

static void handle_logs_clear() {
  log_ring_clear();
  s_srv.send(200, "application/json", "{\"ok\":true}");
}

static void handle_not_found() {
  String uri = s_srv.uri();
  if (s_srv.method() == HTTP_GET && serve_static_asset(uri.c_str())) {
    return;
  }
  if (uri == "/favicon.ico") {
    if (!serve_static_asset("/icon.png")) s_srv.send(204, "", "");
    return;
  }
  if (s_ap_mode && !uri.startsWith("/api/")) {
    s_srv.sendHeader("Location", String("http://") + WiFi.softAPIP().toString() + "/", true);
    s_srv.send(302, "text/plain", "");
    return;
  }
  s_srv.send(404, "text/plain", "Not Found");
}

void web_ui_init(AppConfig *cfg, bool ap_mode) {
  s_cfg = cfg;
  web_ui_set_ap_mode(ap_mode);

  const char *hdrs[] = { "If-None-Match" };
  s_srv.collectHeaders(hdrs, 1);

  s_srv.on("/", HTTP_GET, handle_root);
  s_srv.on("/api/state", HTTP_GET, handle_state);
  s_srv.on("/api/status", HTTP_GET, handle_state);
  s_srv.on("/api/scan", HTTP_GET, handle_scan);
  s_srv.on("/api/config", HTTP_POST, handle_config);
  s_srv.on("/api/rgb", HTTP_POST, handle_rgb);
  s_srv.on("/api/toner", HTTP_POST, handle_toner);
  s_srv.on("/api/identify", HTTP_POST, handle_identify);
  s_srv.on("/api/devmode", HTTP_POST, handle_devmode);
  s_srv.on("/api/probe", HTTP_POST, handle_probe);
  s_srv.on("/api/testprint", HTTP_POST, handle_testprint);
  s_srv.on("/api/usbreset", HTTP_POST, handle_usbreset);
  s_srv.on("/api/ota", HTTP_POST, handle_ota_done, handle_ota_upload);
  s_srv.on("/api/ota/github", HTTP_POST, handle_ota_github);
  s_srv.on("/api/ota/status", HTTP_GET, handle_ota_status);
  s_srv.on("/api/ota/check", HTTP_GET, handle_ota_check);
  s_srv.on("/api/reboot", HTTP_POST, handle_reboot);
  s_srv.on("/api/logs", HTTP_GET, handle_logs);
  s_srv.on("/api/logs/clear", HTTP_POST, handle_logs_clear);
  s_srv.onNotFound(handle_not_found);
  s_srv.begin();
  log_printf(TAG, "Full Svelte Web UI + pdf.js started on port 80");
}

void web_ui_set_ap_mode(bool ap_mode) {
  s_ap_mode = ap_mode;
  if (ap_mode && !s_dns_running) {
    s_dns.start(53, "*", WiFi.softAPIP());
    s_dns_running = true;
  } else if (!ap_mode && s_dns_running) {
    s_dns.stop();
    s_dns_running = false;
  }
}

void web_ui_loop() {
  if (s_dns_running) s_dns.processNextRequest();
  s_srv.handleClient();
  if (s_reboot_pending && (int32_t)(millis() - s_reboot_at) >= 0) {
    ESP.restart();
  }
}

// HP LaserJet Pro M14-M17 USB-to-AirPrint Bridge for ESP32-S3
//
// Features:
//  - USB Host Printer Class driver on IF 0 (07/01/02, 1-way Bulk OUT + EP0 IEEE 1284 / Port Status)
//    Completely bypasses HP M15a Full-Speed USB Bulk IN BBLEER hardware bug!
//  - Local RFC 8010/8011 AirPrint IPP 2.0 Server on port 631 (iOS, macOS, Windows, Android, Web UI)
//  - On-the-fly streaming image/urf & image/pwg-raster -> PJL + PWG_RASTER (sgray_8, 300/600 dpi)
//  - Native Apple AirPrint (_universal._sub._ipp._tcp) & IPP Everywhere (_print) mDNS
//  - Offline Svelte 5 + pdf.js Web UI (PDF/Photo Print, Files library, Crop/ID Card copy, Wi-Fi Settings & Logs)
//  - BOOT button (GPIO 0): double-press = print A4 600dpi test page, hold 5s = reset Wi-Fi to AP mode

#include <Arduino.h>
#include <WiFi.h>
#include <esp_task_wdt.h>

#include "log_ring.h"
#include "config_store.h"
#include "usb_ipp.h"
#include "ipp_probe.h"
#include "ipp_proxy.h"
#include "airprint_mdns.h"
#include "web_ui.h"
#include "rgb_led.h"

static const char *TAG = "MAIN";
static constexpr int BOOT_BTN_PIN = 0;

// Give Arduino loopTask 16 KB stack (WebServer + OTA + USB probe safety headroom)
SET_LOOP_TASK_STACK_SIZE(16 * 1024);

static AppConfig g_cfg;
static bool g_ap_mode = false;
static volatile bool g_usb_connected_evt = false;
static volatile bool g_post_attach_pending = false;
static volatile bool g_probe_pending = false;
static uint32_t g_probe_next_ms = 0;
static int g_probe_retries = 0;

static uint32_t g_wifi_retry_ms = 0;

static void on_usb_printer_event(bool connected) {
  g_usb_connected_evt = connected;
  if (connected) {
    g_post_attach_pending = true;
    g_probe_pending = true;
    g_probe_retries = 2;
    g_probe_next_ms = millis() + 200;
  } else {
    g_post_attach_pending = false;
    g_probe_pending = false;
    g_probe_retries = 0;
    ipp_caps_init_defaults();
  }
}

static void start_ap_setup() {
  g_ap_mode = true;
  // CRITICAL: disable STA auto-reconnect & scanning before opening SoftAP!
  // ESP32-S3 has a single 2.4 GHz radio; if STA keeps scanning channels 1..13
  // for a missing old router, phones cannot join "HP-AirPrint-Setup".
  WiFi.setAutoReconnect(false);
  WiFi.disconnect(false, false);
  delay(120);
  WiFi.mode(WIFI_AP_STA);
  WiFi.setSleep(false);
  WiFi.softAP("HP-AirPrint-Setup", nullptr, 6, 0, 4);
  log_printf(TAG, "AP Setup mode started: Wi-Fi \"HP-AirPrint-Setup\" (ch 6) -> http://%s/",
             WiFi.softAPIP().toString().c_str());
  web_ui_set_ap_mode(true);
}

static bool connect_wifi_sta(uint32_t timeout_ms) {
  if (!g_cfg.wifi_ssid[0]) return false;

  log_printf(TAG, "Connecting to Wi-Fi \"%s\"...", g_cfg.wifi_ssid);
  WiFi.mode(WIFI_STA);
  WiFi.setHostname(g_cfg.hostname);
  WiFi.setAutoReconnect(true);
  WiFi.setSleep(false); // Low latency for AirPrint & mDNS responsiveness!
  WiFi.begin(g_cfg.wifi_ssid, g_cfg.wifi_pass);

  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && (millis() - t0) < timeout_ms) {
    rgb_led_loop(false, false, usb_ipp_has_ipp_channels(), false, false);
    delay(40);
  }

  if (WiFi.status() == WL_CONNECTED) {
    g_ap_mode = false;
    log_printf(TAG, "Wi-Fi connected! IP=%s RSSI=%d dBm",
               WiFi.localIP().toString().c_str(), WiFi.RSSI());
    return true;
  }

  log_printf(TAG, "Wi-Fi connect timeout (status=%d) -> stopping STA scan", (int)WiFi.status());
  WiFi.setAutoReconnect(false);
  WiFi.disconnect(false, false);
  return false;
}

static void handle_boot_button() {
  static bool last_low = false;
  static uint32_t press_start = 0;
  static uint32_t last_click = 0;
  static bool held_handled = false;

  bool low = (digitalRead(BOOT_BTN_PIN) == LOW);
  uint32_t now = millis();

  if (low && !last_low) {
    press_start = now;
    held_handled = false;
  } else if (low && !held_handled && (now - press_start) >= 5000) {
    held_handled = true;
    log_printf(TAG, "BOOT button held 5s -> clearing Wi-Fi config and rebooting to AP setup!");
    rgb_led_preview(160, 40, 255, 1000);
    config_clear_wifi();
    WiFi.disconnect(false, true); // Also wipe ESP-IDF nvs.net80211 cached credentials
    delay(500);
    ESP.restart();
  } else if (!low && last_low && !held_handled) {
    uint32_t dur = now - press_start;
    if (dur >= 40 && dur < 1000) {
      if (last_click > 0 && (now - last_click) <= 600) {
        last_click = 0;
        log_printf(TAG, "BOOT button double-press -> sending A4 test page");
        String msg;
        bool ok = ipp_send_test_page(msg);
        log_printf(TAG, "Test page result: %s (%s)", ok ? "OK" : "FAIL", msg.c_str());
      } else {
        last_click = now;
      }
    }
  }
  last_low = low;
}

void setup() {
  Serial.begin(115200);
  delay(400);
  pinMode(BOOT_BTN_PIN, INPUT_PULLUP);

  log_ring_init();
  log_printf(TAG, "==========================================");
  log_printf(TAG, "HP LaserJet M14-M17 AirPrint Bridge v%s (ESP32-S3)", FW_VERSION);
  log_printf(TAG, "Build: %s %s | Free Heap: %u B | PSRAM: %u B",
             __DATE__, __TIME__, ESP.getFreeHeap(), ESP.getPsramSize());

  config_load(&g_cfg);
  rgb_led_init(&g_cfg);
  ipp_caps_init_defaults();
  ipp_caps_bind_config(&g_cfg);

  // Config is persisted in our own NVS namespace; prevent ghost creds in ESP-IDF nvs.net80211
  WiFi.persistent(false);
  WiFi.setAutoReconnect(false);

  // Start USB Host first so printer enumerates right away while Wi-Fi connects
  usb_ipp_init(on_usb_printer_event);

  if (connect_wifi_sta(15000)) {
    airprint_mdns_start(g_cfg.hostname, g_cfg.printer_name);
    web_ui_init(&g_cfg, false);
  } else {
    start_ap_setup();
    web_ui_init(&g_cfg, true);
  }

  // Start local AirPrint IPP 2.0 server + streaming URF/PWG->PWG_RASTER on port 631
  ipp_proxy_start(631, g_cfg.printer_name);

  // Enable 25s Task Watchdog on loopTask so ESP32 auto-reboots instead of ever staying frozen
  esp_task_wdt_config_t wdt_cfg = {};
  wdt_cfg.timeout_ms = 25000;
  wdt_cfg.idle_core_mask = (1 << 0);
  wdt_cfg.trigger_panic = true;
  esp_task_wdt_reconfigure(&wdt_cfg);
  esp_task_wdt_add(nullptr);

  log_printf(TAG, "Ready! Web UI: http://%s/ | AirPrint: port 631",
             (g_ap_mode ? WiFi.softAPIP() : WiFi.localIP()).toString().c_str());
}

void loop() {
  esp_task_wdt_reset();
  web_ui_loop();
  handle_boot_button();

  // Handle post-attach USB control setup + asynchronous IPP probe
  if (g_post_attach_pending) {
    g_post_attach_pending = false;
    usb_ipp_post_attach_setup();
  }
  if (g_probe_pending && (int32_t)(millis() - g_probe_next_ms) >= 0) {
    if (usb_ipp_has_ipp_channels()) {
      bool ok = ipp_probe_printer();
      if (ok) {
        g_probe_pending = false;
        if (!g_ap_mode && WiFi.status() == WL_CONNECTED) {
          airprint_mdns_update(g_cfg.hostname, g_cfg.printer_name);
        }
      } else if (--g_probe_retries > 0) {
        log_printf(TAG, "Retrying IPP probe in 2.5s (%d left)...", g_probe_retries);
        g_probe_next_ms = millis() + 2500;
      } else {
        log_printf(TAG, "IPP probe exhausted retries; using HP M14-M17 defaults for AirPrint");
        g_probe_pending = false;
        if (!g_ap_mode && WiFi.status() == WL_CONNECTED) {
          airprint_mdns_update(g_cfg.hostname, g_cfg.printer_name);
        }
      }
    } else {
      g_probe_pending = false;
    }
  }

  // Auto-reconnect Wi-Fi STA with hard STA reset & watchdog reboot if wedged offline
  if (!g_ap_mode && g_cfg.wifi_ssid[0]) {
    static uint32_t s_wifi_down_since = 0;
    static int s_wifi_hard_resets = 0;
    if (WiFi.status() == WL_CONNECTED) {
      s_wifi_down_since = 0;
      s_wifi_hard_resets = 0;
    } else {
      uint32_t now = millis();
      if (s_wifi_down_since == 0) s_wifi_down_since = now;
      if ((int32_t)(now - g_wifi_retry_ms) >= 0) {
        g_wifi_retry_ms = now + 10000;
        if ((now - s_wifi_down_since) >= 45000) {
          s_wifi_hard_resets++;
          if (s_wifi_hard_resets >= 4) {
            log_printf(TAG, "Wi-Fi wedged offline >3m -> rebooting ESP32-S3 to recover!");
            delay(300);
            ESP.restart();
          }
          log_printf(TAG, "Wi-Fi hard STA reset #%d...", s_wifi_hard_resets);
          WiFi.disconnect(false, false);
          delay(150);
          WiFi.setSleep(false);
          WiFi.begin(g_cfg.wifi_ssid, g_cfg.wifi_pass);
          s_wifi_down_since = now;
        } else {
          log_printf(TAG, "Wi-Fi lost, reconnecting...");
          WiFi.reconnect();
        }
      }
    }
  }

  // In AP fallback with saved credentials: keep AP radio 100% quiet while clients
  // are setting up Wi-Fi. Only if 0 clients connect for 5 minutes (e.g. temporary
  // router power outage), reboot once to retry the saved Wi-Fi cleanly.
  if (g_ap_mode && g_cfg.wifi_ssid[0]) {
    static uint32_t s_ap_idle_since = 0;
    if (WiFi.softAPgetStationNum() > 0) {
      s_ap_idle_since = millis();
    } else {
      uint32_t now = millis();
      if (s_ap_idle_since == 0) s_ap_idle_since = now;
      if ((now - s_ap_idle_since) >= 300000UL) {
        log_printf(TAG, "AP setup idle 5m with saved Wi-Fi -> rebooting to retry STA...");
        delay(200);
        ESP.restart();
      }
    }
  }

  // Update onboard WS2812 RGB LED based on live status or user mode,
  // and auto-refresh hardware PAGECOUNT ~7s after any print job finishes.
  {
    static uint32_t s_last_print_count = 0;
    static uint32_t s_pc_refresh_at = 0;
    ProxyStats ps;
    ipp_proxy_get_stats(&ps);
    UsbPrinterInfo ui;
    usb_ipp_get_info(&ui);
    bool usb_ok = ui.has_raw_printer;
    bool err = usb_ok && ((ui.port_status & 0x20) != 0 || (ui.port_status & 0x08) == 0);
    rgb_led_loop(g_ap_mode, WiFi.status() == WL_CONNECTED, usb_ok, ps.active_job_id != 0, err);

    if (ps.print_requests != s_last_print_count && ps.active_job_id == 0) {
      s_last_print_count = ps.print_requests;
      s_pc_refresh_at = millis() + 7000;
    }
    if (s_pc_refresh_at != 0 && ps.active_job_id == 0 && (int32_t)(millis() - s_pc_refresh_at) >= 0) {
      s_pc_refresh_at = 0;
      ipp_refresh_pagecount();
    }
  }

  // Optional serial shortcuts for quick bench testing: 't' = print A4 test page, 'p' = read pagecount
  if (Serial.available()) {
    char c = (char)Serial.read();
    if (c == 't' || c == 'T') {
      log_printf(TAG, "Serial 't' -> sending A4 600dpi PWG_RASTER test page");
      String msg;
      bool ok = ipp_send_test_page(msg);
      ipp_proxy_record_job("Test Page (Serial)", "ESP32", ok, 0, ok ? 1 : 0);
      log_printf(TAG, "Test page result: %s (%s)", ok ? "OK" : "FAIL", msg.c_str());
    } else if (c == 'p' || c == 'P') {
      int32_t pc = ipp_refresh_pagecount();
      log_printf(TAG, "Serial 'p' -> PAGECOUNT=%ld", (long)pc);
    }
  }

  delay(5);
}

#include "ota_github.h"
#include "config_store.h"
#include "ipp_proxy.h"
#include "rgb_led.h"
#include "log_ring.h"

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Update.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

static const char *TAG = "OTA";

static SemaphoreHandle_t s_mtx = nullptr;
static OtaGithubStatus s_st = { "idle", 0, 0, 0, "" };
static volatile bool s_running = false;
static char s_target_url[384] = "";

static void ensure_mtx() {
  if (!s_mtx) s_mtx = xSemaphoreCreateMutex();
}

static void set_status(const char *state, uint32_t written, uint32_t total, const char *msg) {
  ensure_mtx();
  if (xSemaphoreTake(s_mtx, pdMS_TO_TICKS(100)) == pdTRUE) {
    strlcpy(s_st.state, state ? state : "idle", sizeof(s_st.state));
    s_st.written = written;
    s_st.total = total;
    if (total > 0) {
      uint32_t pct = (uint32_t)(((uint64_t)written * 100ULL) / (uint64_t)total);
      s_st.percent = (uint8_t)(pct > 100 ? 100 : pct);
    } else {
      s_st.percent = (strcmp(s_st.state, "rebooting") == 0) ? 100 : 0;
    }
    strlcpy(s_st.message, msg ? msg : "", sizeof(s_st.message));
    xSemaphoreGive(s_mtx);
  }
}

void ota_github_get_status(OtaGithubStatus *out) {
  if (!out) return;
  ensure_mtx();
  if (xSemaphoreTake(s_mtx, pdMS_TO_TICKS(100)) == pdTRUE) {
    *out = s_st;
    xSemaphoreGive(s_mtx);
  } else {
    memset(out, 0, sizeof(*out));
    strlcpy(out->state, "idle", sizeof(out->state));
  }
}

bool ota_github_is_running() {
  return s_running;
}

static String extract_host(const String &url) {
  int p = url.indexOf("://");
  if (p < 0) return "";
  int start = p + 3;
  int slash = url.indexOf('/', start);
  String host = (slash < 0) ? url.substring(start) : url.substring(start, slash);
  int colon = host.indexOf(':');
  if (colon >= 0) host = host.substring(0, colon);
  return host;
}

static void ota_gh_task(void *arg) {
  (void)arg;
  String cur_url(s_target_url);
  WiFiClientSecure *tls = nullptr;
  HTTPClient *http = nullptr;
  uint8_t *buf = (uint8_t *)malloc(4096);
  bool update_started = false;
  bool success = false;
  uint32_t written = 0;
  uint32_t total = 0;

  auto fail = [&](const char *reason) {
    log_printf(TAG, "GitHub OTA failed: %s", reason);
    if (update_started) {
      Update.abort();
      update_started = false;
    }
    set_status("error", written, total, reason);
    rgb_led_preview(255, 20, 0, 3000);
  };

  if (!buf) {
    fail("Out of RAM for HTTPS OTA");
    goto cleanup;
  }

  set_status("connecting", 0, 0, "Connecting to GitHub Releases...");
  rgb_led_preview(0, 140, 255, 30000);

  {
    int code = 0;
    for (int hop = 0; hop < 5; hop++) {
      if (http) { http->end(); delete http; http = nullptr; }
      if (tls) { tls->stop(); delete tls; tls = nullptr; }

      String host = extract_host(cur_url);
      IPAddress resolved_ip;
      bool dns_ok = host.length() > 0 && WiFi.hostByName(host.c_str(), resolved_ip);
      log_printf(TAG, "GitHub OTA GET (hop %d): host=%s ip=%s heap=%u",
                 hop + 1, host.c_str(), dns_ok ? resolved_ip.toString().c_str() : "DNS_FAIL",
                 ESP.getFreeHeap());

      tls = new WiFiClientSecure();
      http = new HTTPClient();
      if (!tls || !http) {
        fail("Out of RAM for TLS client");
        goto cleanup;
      }
      tls->setInsecure();
      tls->setHandshakeTimeout(15);

      if (!http->begin(*tls, cur_url)) {
        fail("HTTPS connection setup failed");
        goto cleanup;
      }
      http->setReuse(false);
      http->setConnectTimeout(15000);
      http->setTimeout(20000);
      http->setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
      http->setUserAgent("ESP32-S3-HP-AirPrint/" FW_VERSION);
      http->setAcceptEncoding("identity");
      const char *hdrs[] = { "Location" };
      http->collectHeaders(hdrs, 1);

      code = http->GET();
      if (code < 0) {
        char tls_err[96] = "";
        int err_no = tls->lastError(tls_err, sizeof(tls_err));
        log_printf(TAG, "Hop %d GET err=%d (%s) tls_err=%d (%s)",
                   hop + 1, code, http->errorToString(code).c_str(), err_no, tls_err);
      }
      if (code == HTTP_CODE_MOVED_PERMANENTLY || code == HTTP_CODE_FOUND ||
          code == HTTP_CODE_SEE_OTHER || code == HTTP_CODE_TEMPORARY_REDIRECT ||
          code == HTTP_CODE_PERMANENT_REDIRECT) {
        String loc = http->header("Location");
        if (!loc.startsWith("https://")) {
          fail("Invalid redirect from GitHub");
          goto cleanup;
        }
        cur_url = loc;
        continue;
      }
      break;
    }

    if (code != HTTP_CODE_OK) {
      char err[96];
      snprintf(err, sizeof(err), "GitHub HTTP error %d", code);
      fail(err);
      goto cleanup;
    }

    int len = http->getSize();
    uint32_t max_ota = ESP.getFreeSketchSpace();
    if (len <= 65536) {
      fail("Invalid firmware Content-Length from GitHub");
      goto cleanup;
    }
    if ((uint32_t)len > max_ota) {
      char err[96];
      snprintf(err, sizeof(err), "Firmware (%d B) exceeds OTA partition (%lu B)", len, (unsigned long)max_ota);
      fail(err);
      goto cleanup;
    }
    total = (uint32_t)len;
    log_printf(TAG, "Downloading firmware: %lu bytes (free heap=%u B)",
               (unsigned long)total, ESP.getFreeHeap());
    set_status("downloading", 0, total, "Downloading firmware...");

    WiFiClient *stream = http->getStreamPtr();
    if (!stream) {
      fail("No HTTPS stream");
      goto cleanup;
    }

    // Read header prefix (>= 36 bytes) and validate ESP32-S3 app binary before touching flash
    size_t hdr_got = 0;
    uint32_t hdr_deadline = millis() + 15000;
    while (hdr_got < 36 && millis() < hdr_deadline) {
      int r = stream->read(buf + hdr_got, 4096 - hdr_got);
      if (r > 0) {
        hdr_got += (size_t)r;
      } else if (!http->connected()) {
        break;
      } else {
        vTaskDelay(pdMS_TO_TICKS(10));
      }
    }
    if (hdr_got < 36) {
      fail("Truncated firmware header from GitHub");
      goto cleanup;
    }

    if (buf[0] != 0xE9) {
      fail("Invalid firmware magic (not 0xE9)");
      goto cleanup;
    }
    uint16_t chip_id = (uint16_t)buf[12] | ((uint16_t)buf[13] << 8);
    if (chip_id != 0x0009) {
      fail("Firmware is not built for ESP32-S3");
      goto cleanup;
    }
    uint32_t app_magic = (uint32_t)buf[32] | ((uint32_t)buf[33] << 8) |
                         ((uint32_t)buf[34] << 16) | ((uint32_t)buf[35] << 24);
    if (app_magic != 0xABCD5432u) {
      fail("Not an ESP32-S3 app binary (missing app descriptor)");
      goto cleanup;
    }

    if (!Update.begin(total, U_FLASH)) {
      String e = String("Update.begin failed: ") + Update.errorString();
      fail(e.c_str());
      goto cleanup;
    }
    update_started = true;

    if (Update.write(buf, hdr_got) != hdr_got) {
      String e = String("Flash write error: ") + Update.errorString();
      fail(e.c_str());
      goto cleanup;
    }
    written = (uint32_t)hdr_got;
    set_status("downloading", written, total, "Downloading & flashing...");

    uint32_t last_rx = millis();
    uint32_t last_led = 0;
    bool led_phase = false;

    while (written < total) {
      size_t rem = total - written;
      size_t want = rem > 4096 ? 4096 : rem;
      int got = stream->read(buf, want);
      if (got > 0) {
        last_rx = millis();
        if (Update.write(buf, (size_t)got) != (size_t)got) {
          String e = String("Flash write error: ") + Update.errorString();
          fail(e.c_str());
          goto cleanup;
        }
        written += (uint32_t)got;
        set_status("downloading", written, total, "Downloading & flashing...");

        uint32_t now = millis();
        if (now - last_led >= 180) {
          last_led = now;
          led_phase = !led_phase;
          if (led_phase) rgb_led_preview(0, 190, 255, 5000);
          else rgb_led_preview(0, 40, 120, 5000);
        }
        vTaskDelay(1);
      } else {
        if (!http->connected()) break;
        if (millis() - last_rx > 20000) {
          fail("Download timed out");
          goto cleanup;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
      }
    }

    if (written != total) {
      char err[96];
      snprintf(err, sizeof(err), "Incomplete download (%lu / %lu B)",
               (unsigned long)written, (unsigned long)total);
      fail(err);
      goto cleanup;
    }

    set_status("verifying", written, total, "Verifying firmware...");
    if (!Update.end(true)) {
      String e = String("Update.end failed: ") + Update.errorString();
      fail(e.c_str());
      goto cleanup;
    }
    update_started = false;
    success = true;
    log_printf(TAG, "GitHub OTA SUCCESS! Flashed %lu bytes -> rebooting...", (unsigned long)written);
    set_status("rebooting", written, total, "Firmware updated! Rebooting ESP32-S3...");
    rgb_led_preview(0, 255, 80, 5000);
  }

cleanup:
  if (http) {
    http->end();
    delete http;
  }
  if (tls) {
    tls->stop();
    delete tls;
  }
  free(buf);
  s_running = false;

  if (success) {
    vTaskDelay(pdMS_TO_TICKS(1800));
    ESP.restart();
  }
  vTaskDelete(nullptr);
}

bool ota_github_start(const char *url, String &err_out) {
  ensure_mtx();
  if (s_running) {
    err_out = "OTA update is already in progress";
    return false;
  }
  if (WiFi.status() != WL_CONNECTED) {
    err_out = "ESP32-S3 is not connected to Wi-Fi (Internet required)";
    return false;
  }
  ProxyStats ps;
  ipp_proxy_get_stats(&ps);
  if (ps.active_job_id != 0) {
    err_out = "Printer is busy with an active print job";
    return false;
  }

  String u = url ? String(url) : String();
  u.trim();
  const String allowed_prefix = "https://github.com/" OTA_GITHUB_REPO "/releases/download/";
  if (!u.startsWith(allowed_prefix) || !u.endsWith(".bin") || u.indexOf("..") >= 0 || u.length() >= sizeof(s_target_url)) {
    err_out = "URL must be a .bin asset from official GitHub Releases (" OTA_GITHUB_REPO ")";
    return false;
  }

  strlcpy(s_target_url, u.c_str(), sizeof(s_target_url));
  s_running = true;
  set_status("connecting", 0, 0, "Starting GitHub OTA...");

  BaseType_t ok = xTaskCreatePinnedToCore(ota_gh_task, "ota_gh", 10240, nullptr, 2, nullptr, 1);
  if (ok != pdPASS) {
    s_running = false;
    set_status("error", 0, 0, "Failed to start OTA task");
    err_out = "Failed to allocate OTA task";
    return false;
  }
  return true;
}

bool ota_github_check_latest(String &json_out) {
  if (WiFi.status() != WL_CONNECTED) {
    json_out = "{\"ok\":false,\"message\":\"ESP32-S3 is not connected to Wi-Fi\"}";
    return false;
  }
  if (s_running) {
    json_out = "{\"ok\":false,\"message\":\"OTA update is currently in progress\"}";
    return false;
  }

  WiFiClientSecure *tls = new WiFiClientSecure();
  HTTPClient *http = new HTTPClient();
  if (!tls || !http) {
    delete http;
    delete tls;
    json_out = "{\"ok\":false,\"message\":\"Out of RAM\"}";
    return false;
  }

  tls->setInsecure();
  String latest_url = "https://github.com/" OTA_GITHUB_REPO "/releases/latest";
  String tag;

  // 1) Resolve /releases/latest -> 302 Location: .../releases/tag/vX.Y.Z (zero API rate limit!)
  if (http->begin(*tls, latest_url)) {
    http->setConnectTimeout(8000);
    http->setTimeout(8000);
    http->setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
    const char *hdrs[] = { "Location" };
    http->collectHeaders(hdrs, 1);
    http->addHeader("User-Agent", "ESP32-S3-HP-AirPrint/" FW_VERSION);
    int code = http->sendRequest("HEAD");
    if (code == HTTP_CODE_MOVED_PERMANENTLY || code == HTTP_CODE_FOUND ||
        code == HTTP_CODE_SEE_OTHER || code == HTTP_CODE_TEMPORARY_REDIRECT ||
        code == HTTP_CODE_PERMANENT_REDIRECT) {
      String loc = http->header("Location");
      int idx = loc.lastIndexOf("/tag/");
      if (idx > 0) {
        tag = loc.substring(idx + 5);
        int q = tag.indexOf('?');
        if (q >= 0) tag = tag.substring(0, q);
        tag.trim();
      }
    }
    http->end();
    tls->stop();
  }

  if (tag.length() == 0) {
    delete http;
    delete tls;
    json_out = "{\"ok\":false,\"message\":\"Could not reach GitHub Releases\"}";
    return false;
  }

  String ver = tag;
  if (ver.startsWith("v") || ver.startsWith("V")) ver = ver.substring(1);

  // 2) Try fetching optional release.json asset (< 4 KB, zero API rate limit) for exact size & changelog
  String meta_url = "https://github.com/" OTA_GITHUB_REPO "/releases/download/" + tag + "/release.json";
  String meta_body;
  for (int hop = 0; hop < 4; hop++) {
    delete http;
    delete tls;
    tls = new WiFiClientSecure();
    http = new HTTPClient();
    if (!tls || !http) break;
    tls->setInsecure();
    tls->setHandshakeTimeout(10);
    if (!http->begin(*tls, meta_url)) break;
    http->setReuse(false);
    http->setConnectTimeout(8000);
    http->setTimeout(8000);
    http->setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
    http->setUserAgent("ESP32-S3-HP-AirPrint/" FW_VERSION);
    http->setAcceptEncoding("identity");
    const char *hdrs[] = { "Location" };
    http->collectHeaders(hdrs, 1);
    int code = http->GET();
    if (code == HTTP_CODE_MOVED_PERMANENTLY || code == HTTP_CODE_FOUND ||
        code == HTTP_CODE_SEE_OTHER || code == HTTP_CODE_TEMPORARY_REDIRECT ||
        code == HTTP_CODE_PERMANENT_REDIRECT) {
      String loc = http->header("Location");
      if (!loc.startsWith("https://")) break;
      meta_url = loc;
      continue;
    }
    if (code == HTTP_CODE_OK && http->getSize() > 0 && http->getSize() <= 4096) {
      meta_body = http->getString();
      meta_body.trim();
    }
    break;
  }
  if (http) { http->end(); delete http; }
  if (tls) { tls->stop(); delete tls; }

  if (meta_body.startsWith("{") && meta_body.endsWith("}")) {
    // Inject "ok":true into release.json payload
    json_out = String("{\"ok\":true,") + meta_body.substring(1);
    log_printf(TAG, "Checked GitHub Release: %s (metadata loaded)", tag.c_str());
    return true;
  }

  // Fallback for releases without release.json: construct standard release payload from resolved tag
  String bin_url = "https://github.com/" OTA_GITHUB_REPO "/releases/download/" + tag + "/hp_airprint_s3.ino.bin";
  String html_url = "https://github.com/" OTA_GITHUB_REPO "/releases/tag/" + tag;
  json_out = "{\"ok\":true,\"tag\":\"" + tag + "\",\"version\":\"" + ver +
             "\",\"bin_name\":\"hp_airprint_s3.ino.bin\",\"bin_size\":0,"
             "\"bin_url\":\"" + bin_url + "\",\"html_url\":\"" + html_url + "\",\"notes\":[]}";
  log_printf(TAG, "Checked GitHub Release: %s (redirect)", tag.c_str());
  return true;
}

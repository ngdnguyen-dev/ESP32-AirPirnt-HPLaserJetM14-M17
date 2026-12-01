#include "ipp_probe.h"
#include "usb_ipp.h"
#include "urf_to_pwg.h"
#include "log_ring.h"

#include <WiFi.h>
#include <esp_mac.h>
#include <string.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "IPP";

static PrinterCaps s_caps;
static SemaphoreHandle_t s_caps_mtx = nullptr;
static AppConfig *s_cfg = nullptr;

static void recalc_toner_locked() {
  if (!s_cfg) {
    s_caps.toner_level = -1;
    s_caps.toner_remaining = -1;
    return;
  }
  uint32_t yield = s_cfg->toner_yield >= 100 ? s_cfg->toner_yield : 1000;
  uint32_t used = 0;
  bool calibrated = false;

  if (s_caps.page_count >= 0 && s_cfg->toner_base_page != 0xFFFFFFFFu) {
    // Primary: exact hardware lifetime page counter
    uint32_t cur = (uint32_t)s_caps.page_count;
    used = (cur > s_cfg->toner_base_page) ? (cur - s_cfg->toner_base_page) : 0;
    s_cfg->toner_used_fb = used;
    calibrated = true;
  } else if (s_cfg->toner_used_fb != 0xFFFFFFFFu) {
    // Fallback: ESP32 NVS counter (also auto-anchors base_page once HW page_count arrives!)
    used = s_cfg->toner_used_fb;
    if (s_caps.page_count >= 0 && s_cfg->toner_base_page == 0xFFFFFFFFu) {
      uint32_t cur = (uint32_t)s_caps.page_count;
      s_cfg->toner_base_page = (cur > used) ? (cur - used) : 0;
      config_save(s_cfg);
    }
    calibrated = true;
  }

  if (!calibrated) {
    s_caps.toner_level = -1;
    s_caps.toner_remaining = -1;
    return;
  }
  int32_t rem = (used < yield) ? (int32_t)(yield - used) : 0;
  int pct = (int)((rem * 100 + (int32_t)(yield / 2)) / (int32_t)yield);
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  s_caps.toner_remaining = rem;
  s_caps.toner_level = pct;
}

void ipp_caps_bind_config(AppConfig *cfg) {
  s_cfg = cfg;
  ipp_caps_recalc_toner();
}

void ipp_caps_recalc_toner() {
  if (!s_caps_mtx) return;
  if (xSemaphoreTake(s_caps_mtx, pdMS_TO_TICKS(200)) == pdTRUE) {
    recalc_toner_locked();
    xSemaphoreGive(s_caps_mtx);
  }
}

void ipp_toner_on_pages_printed(uint32_t pages) {
  if (!s_cfg || pages == 0) return;
  if (s_cfg->toner_used_fb != 0xFFFFFFFFu) {
    s_cfg->toner_used_fb += pages;
    config_save(s_cfg);
    ipp_caps_recalc_toner();
  }
}

static void make_deterministic_uuid(char *out, size_t cap) {
  uint8_t mac[6] = {};
  esp_efuse_mac_get_default(mac);
  snprintf(out, cap, "45535033-3253-4300-8000-%02x%02x%02x%02x%02x%02x",
           mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

static void extract_1284_field(const char *id, const char *key, char *out, size_t cap) {
  if (!id || !key || !out || cap == 0) return;
  size_t klen = strlen(key);
  const char *p = id;
  while (*p) {
    if (strncasecmp(p, key, klen) == 0 && p[klen] == ':') {
      p += klen + 1;
      size_t n = 0;
      while (p[n] && p[n] != ';' && n + 1 < cap) {
        out[n] = p[n];
        n++;
      }
      out[n] = '\0';
      return;
    }
    const char *semi = strchr(p, ';');
    if (!semi) break;
    p = semi + 1;
  }
}

void ipp_caps_init_defaults() {
  if (!s_caps_mtx) s_caps_mtx = xSemaphoreCreateMutex();
  if (xSemaphoreTake(s_caps_mtx, pdMS_TO_TICKS(200)) == pdTRUE) {
    memset(&s_caps, 0, sizeof(s_caps));
    strlcpy(s_caps.make_model, "HP LaserJet M15a", sizeof(s_caps.make_model));
    strlcpy(s_caps.usb_mfg, "HP", sizeof(s_caps.usb_mfg));
    strlcpy(s_caps.usb_mdl, "HP LaserJet M14-M17", sizeof(s_caps.usb_mdl));
    make_deterministic_uuid(s_caps.uuid, sizeof(s_caps.uuid));
    strlcpy(s_caps.urf, "V1.4,W8,CP1,RS300-600,DM1,PQ3-4-5,IS1,MT1", sizeof(s_caps.urf));
    strlcpy(s_caps.pdl, "application/octet-stream,image/pwg-raster,image/urf", sizeof(s_caps.pdl));
    s_caps.color = false;
    s_caps.duplex = false;
    s_caps.state = 3;
    strlcpy(s_caps.state_reasons, "none", sizeof(s_caps.state_reasons));
    s_caps.toner_level = -1;
    s_caps.page_count = -1;
    s_caps.toner_remaining = -1;
    s_caps.preferred_dpi = 600;
    xSemaphoreGive(s_caps_mtx);
  }
}

void ipp_caps_get(PrinterCaps *out) {
  if (!out) return;
  if (s_caps_mtx && xSemaphoreTake(s_caps_mtx, pdMS_TO_TICKS(200)) == pdTRUE) {
    *out = s_caps;
    xSemaphoreGive(s_caps_mtx);
  } else {
    memset(out, 0, sizeof(*out));
  }
}

static int32_t parse_pjl_pagecount(const char *rep) {
  if (!rep || !rep[0]) return -1;
  const char *p = strstr(rep, "PAGECOUNT");
  if (p) p += 9;
  else p = rep;
  while (*p && (*p < '0' || *p > '9')) p++;
  if (!*p) return -1;
  long val = strtol(p, nullptr, 10);
  return val >= 0 ? (int32_t)val : -1;
}

int32_t ipp_refresh_pagecount() {
  if (!usb_ipp_has_ipp_channels()) return -1;
  // Non-blocking / brief acquire so we never interfere with an active print job
  int ch = usb_ipp_acquire(250);
  if (ch < 0) return -1;

  char rep[96] = "";
  int r = usb_ipp_pjl_query(ch, "@PJL INFO PAGECOUNT", rep, sizeof(rep), 1200);
  usb_ipp_release(ch);

  int32_t pc = (r > 0) ? parse_pjl_pagecount(rep) : -1;
  if (pc >= 0 && s_caps_mtx && xSemaphoreTake(s_caps_mtx, pdMS_TO_TICKS(200)) == pdTRUE) {
    s_caps.page_count = pc;
    recalc_toner_locked();
    int lvl = s_caps.toner_level;
    int32_t rem = s_caps.toner_remaining;
    xSemaphoreGive(s_caps_mtx);
    log_printf(TAG, "Hardware PAGECOUNT=%ld (toner=%d%%, rem=%ld pages)", (long)pc, lvl, (long)rem);
  }
  return pc;
}

bool ipp_probe_printer() {
  if (!usb_ipp_has_ipp_channels()) {
    log_printf(TAG, "Skip probe: USB printer IF 0 not ready");
    return false;
  }

  UsbPrinterInfo *uinfo = (UsbPrinterInfo *)malloc(sizeof(UsbPrinterInfo));
  PrinterCaps *caps = (PrinterCaps *)malloc(sizeof(PrinterCaps));
  if (!uinfo || !caps) {
    free(uinfo);
    free(caps);
    return false;
  }

  usb_ipp_get_info(uinfo);
  ipp_caps_get(caps);

  if (uinfo->manufacturer[0]) strlcpy(caps->usb_mfg, uinfo->manufacturer, sizeof(caps->usb_mfg));
  if (uinfo->product[0]) {
    strlcpy(caps->usb_mdl, uinfo->product, sizeof(caps->usb_mdl));
    strlcpy(caps->make_model, uinfo->product, sizeof(caps->make_model));
  }
  if (uinfo->ieee1284_id[0]) {
    char mfg[48] = "", mdl[64] = "", des[96] = "";
    extract_1284_field(uinfo->ieee1284_id, "MFG", mfg, sizeof(mfg));
    extract_1284_field(uinfo->ieee1284_id, "MDL", mdl, sizeof(mdl));
    extract_1284_field(uinfo->ieee1284_id, "DES", des, sizeof(des));
    if (mfg[0]) strlcpy(caps->usb_mfg, mfg, sizeof(caps->usb_mfg));
    if (mdl[0]) strlcpy(caps->usb_mdl, mdl, sizeof(caps->usb_mdl));
    if (des[0]) strlcpy(caps->make_model, des, sizeof(caps->make_model));
    else if (mdl[0]) strlcpy(caps->make_model, mdl, sizeof(caps->make_model));
  }

  // Query live hardware port status over EP0 (no Bulk IN!)
  uint8_t ps = 0x18;
  bool got_ps = usb_ipp_get_port_status(&ps);
  if (got_ps) {
    if (ps & 0x20) {
      caps->state = 5;
      strlcpy(caps->state_reasons, "media-empty", sizeof(caps->state_reasons));
    } else if (!(ps & 0x08)) {
      caps->state = 5;
      strlcpy(caps->state_reasons, "other-error", sizeof(caps->state_reasons));
    } else {
      caps->state = 3;
      strlcpy(caps->state_reasons, "none", sizeof(caps->state_reasons));
    }
  } else {
    caps->state = 3;
    strlcpy(caps->state_reasons, "none", sizeof(caps->state_reasons));
  }

  strlcpy(caps->urf, "V1.4,W8,CP1,RS300-600,DM1,PQ3-4-5,IS1,MT1", sizeof(caps->urf));
  strlcpy(caps->pdl, "application/octet-stream,image/pwg-raster,image/urf", sizeof(caps->pdl));
  caps->color = false;
  caps->duplex = false;
  caps->preferred_dpi = 600;
  caps->probed = true;

  char log_model[96];
  char log_reasons[128];
  strlcpy(log_model, caps->make_model, sizeof(log_model));
  strlcpy(log_reasons, caps->state_reasons, sizeof(log_reasons));

  if (xSemaphoreTake(s_caps_mtx, pdMS_TO_TICKS(200)) == pdTRUE) {
    caps->page_count = s_caps.page_count;
    s_caps = *caps;
    recalc_toner_locked();
    xSemaphoreGive(s_caps_mtx);
  }

  free(uinfo);
  free(caps);

  // Safely read 28-byte hardware lifetime PAGECOUNT (<64B, zero BBLEER)
  ipp_refresh_pagecount();

  log_printf(TAG, "Printer ready: \"%s\" (IF0 PWG_RASTER 300/600dpi sgray_8, port=0x%02X, state=%s)",
             log_model, ps, log_reasons);
  return true;
}

bool ipp_soft_reset_printer(SoftResetResult *out) {
  SoftResetResult res = {};
  if (!usb_ipp_has_ipp_channels()) {
    log_printf(TAG, "Soft reset skipped: USB printer not connected");
    if (out) *out = res;
    return false;
  }

  res.connected = true;
  log_printf(TAG, "Running soft recovery: USB SOFT_RESET + @PJL EOJ + @PJL RESET...");

  // 1) USB Printer Class EP0 SOFT_RESET (clears USB printer buffers & soft fault latch)
  res.usb_reset_ok = usb_ipp_soft_reset();
  vTaskDelay(pdMS_TO_TICKS(80));

  // 2) Send @PJL EOJ + @PJL RESET over IF 0 Bulk OUT (1-way, zero Bulk IN)
  int ch = usb_ipp_acquire(3000);
  if (ch >= 0) {
    static const char PJL_RESET_SEQ[] = "\x1b%-12345X@PJL EOJ\r\n@PJL RESET\r\n\x1b%-12345X";
    const size_t seq_len = sizeof(PJL_RESET_SEQ) - 1;
    int w = usb_ipp_write(ch, (const uint8_t *)PJL_RESET_SEQ, seq_len, 3000);
    res.pjl_reset_ok = (w == (int)seq_len);
    usb_ipp_release(ch);
  }

  // 3) Let printer settle and re-probe live port status + hardware pagecount
  vTaskDelay(pdMS_TO_TICKS(250));
  ipp_probe_printer();

  uint8_t ps = 0x18;
  bool got_ps = usb_ipp_get_port_status(&ps);
  res.port_status = got_ps ? ps : 0x00;
  res.ready = usb_ipp_has_ipp_channels() && got_ps && ((ps & 0x20) == 0) && ((ps & 0x08) != 0);

  if (s_caps_mtx && xSemaphoreTake(s_caps_mtx, pdMS_TO_TICKS(200)) == pdTRUE) {
    strlcpy(res.state_reasons, s_caps.state_reasons, sizeof(res.state_reasons));
    xSemaphoreGive(s_caps_mtx);
  }

  log_printf(TAG, "Soft recovery done: usb=%d pjl=%d port=0x%02X ready=%d reasons=%s",
             res.usb_reset_ok ? 1 : 0, res.pjl_reset_ok ? 1 : 0,
             res.port_status, res.ready ? 1 : 0, res.state_reasons);

  if (out) *out = res;
  return res.usb_reset_ok || res.pjl_reset_ok;
}

// Low-toner crisp A4 600 dpi PWG_RASTER test page sent 1-way over USB IF 0!
bool ipp_send_test_page(String &err_msg) {
  if (!usb_ipp_has_ipp_channels()) {
    err_msg = "USB printer not connected";
    return false;
  }

  const uint32_t dpi = 600;
  const uint32_t width = 4961;  // A4 210mm @ 600 dpi
  const uint32_t height = 7016; // A4 297mm @ 600 dpi

  int ch = usb_ipp_acquire(15000);
  if (ch < 0) {
    err_msg = "Printer is busy";
    return false;
  }

  uint8_t *row = (uint8_t *)malloc(width);
  uint8_t *enc = (uint8_t *)malloc(width + 256);
  uint8_t *out = (uint8_t *)malloc(4096);
  if (!row || !enc || !out) {
    free(row); free(enc); free(out);
    usb_ipp_release(ch);
    err_msg = "Out of RAM while building test page";
    return false;
  }

  size_t out_pos = 0;
  uint32_t total_sent = 0;
  bool ok = true;

  auto flush_out = [&]() -> bool {
    if (!ok) return false;
    if (out_pos == 0) return true;
    int w = usb_ipp_write(ch, out, out_pos, 30000);
    if (w != (int)out_pos) {
      ok = false;
      return false;
    }
    total_sent += (uint32_t)out_pos;
    out_pos = 0;
    return true;
  };

  auto emit = [&](const uint8_t *data, size_t len) -> bool {
    while (len > 0 && ok) {
      size_t sp = 4096 - out_pos;
      if (sp == 0 && !flush_out()) return false;
      sp = 4096 - out_pos;
      size_t take = len < sp ? len : sp;
      memcpy(out + out_pos, data, take);
      out_pos += take;
      data += take;
      len -= take;
    }
    return ok;
  };

  auto emit_rows = [&](uint32_t count) -> bool {
    size_t elen = pwg_encode_gray8_row(row, width, enc);
    while (count > 0 && ok) {
      uint32_t rep = count > 256 ? 256 : count;
      uint8_t rb = (uint8_t)(rep - 1);
      emit(&rb, 1);
      emit(enc, elen);
      count -= rep;
    }
    return ok;
  };

  log_printf(TAG, "Sending PWG_RASTER A4 600dpi test page on IF 0...");
  uint32_t t0 = millis();

  const char *pjl_start = "\x1b%-12345X@PJL JOB\r\n@PJL ENTER LANGUAGE=PWG_RASTER\r\nRaS2";
  emit((const uint8_t *)pjl_start, strlen(pjl_start));

  uint8_t pwg_hdr[1796];
  pwg_build_sgray8_header(pwg_hdr, width, height, dpi, 1, 4);
  emit(pwg_hdr, sizeof(pwg_hdr));

  const uint32_t margin = 360; // 15.2 mm
  const uint32_t border = 10;  // thin crisp 0.42 mm line (low toner)
  uint32_t y = 0;

  // 1. Top white margin
  memset(row, 0xFF, width);
  emit_rows(margin); y += margin;

  // 2. Top border line
  memset(row, 0xFF, width);
  memset(row + margin, 0x00, width - 2 * margin);
  emit_rows(border); y += border;

  // 3. Framed gap
  memset(row, 0xFF, width);
  memset(row + margin, 0x00, border);
  memset(row + width - margin - border, 0x00, border);
  emit_rows(200); y += 200;

  // 4. Compact low-toner 4-step grayscale bar (0%, 25%, 50%, 75% black)
  memset(row, 0xFF, width);
  memset(row + margin, 0x00, border);
  memset(row + width - margin - border, 0x00, border);
  const uint32_t bar_x = margin + 200;
  const uint32_t bar_w = width - 2 * bar_x;
  const uint8_t shades[4] = { 0x00, 0x55, 0xAA, 0xDD };
  for (uint32_t x = 0; x < bar_w; x++) {
    row[bar_x + x] = shades[(x * 4) / bar_w];
  }
  emit_rows(48); y += 48;

  // 5. Crisp tick ruler underneath
  memset(row, 0xFF, width);
  memset(row + margin, 0x00, border);
  memset(row + width - margin - border, 0x00, border);
  for (uint32_t x = bar_x; x < bar_x + bar_w; x++) {
    if (((x - bar_x) % 236) < 6) row[x] = 0x00; // 10mm ticks @ 600dpi
  }
  emit_rows(40); y += 40;

  // 6. Clean framed body
  uint32_t rem_body = height - margin - border - y;
  memset(row, 0xFF, width);
  memset(row + margin, 0x00, border);
  memset(row + width - margin - border, 0x00, border);
  emit_rows(rem_body); y += rem_body;

  // 7. Bottom border
  memset(row, 0xFF, width);
  memset(row + margin, 0x00, width - 2 * margin);
  emit_rows(border); y += border;

  // 8. Bottom margin
  memset(row, 0xFF, width);
  if (y < height) emit_rows(height - y);

  const char *pjl_eoj = "\x1b%-12345X@PJL EOJ\r\n\x1b%-12345X";
  emit((const uint8_t *)pjl_eoj, strlen(pjl_eoj));
  flush_out();

  free(row);
  free(enc);
  free(out);
  usb_ipp_release(ch);

  if (ok) {
    log_printf(TAG, "Test page sent cleanly (%u B in %u ms)", total_sent, millis() - t0);
    err_msg = "Test page (A4 600 dpi) sent to printer!";
  } else {
    log_printf(TAG, "Test page USB write failed");
    err_msg = "USB write failed while sending test page";
  }
  return ok;
}

#pragma once

#include <Arduino.h>
#include <stdint.h>
#include "config_store.h"

struct PrinterCaps {
  bool probed;
  char make_model[96];
  char usb_mfg[48];
  char usb_mdl[64];
  char uuid[64];
  char urf[128];
  char pdl[256];
  bool color;
  bool duplex;
  int state;             // 3=idle, 4=processing, 5=stopped, 0=unknown
  char state_reasons[128];
  int toner_level;       // 0..100 or -1 if not calibrated yet
  int32_t page_count;    // Hardware lifetime @PJL INFO PAGECOUNT (-1 if unread)
  int32_t toner_remaining; // Estimated remaining pages (-1 if uncalibrated)
  int preferred_dpi;     // 600 or 300
};

void ipp_caps_init_defaults();
void ipp_caps_get(PrinterCaps *out);

// Bind AppConfig so toner calculation stays in sync with NVS calibration.
void ipp_caps_bind_config(AppConfig *cfg);

// Recompute toner_level & toner_remaining from current page_count + AppConfig.
void ipp_caps_recalc_toner();

// Notify toner tracker that `pages` were just printed through ESP32 (updates fallback NVS counter).
void ipp_toner_on_pages_printed(uint32_t pages);

// Query safe 28-byte @PJL INFO PAGECOUNT over IF 0 and update caps.
// Returns hardware pagecount (>=0) or -1 if unavailable/busy.
int32_t ipp_refresh_pagecount();

// Read USB descriptors, EP0 port status, and safe 28-byte PAGECOUNT.
bool ipp_probe_printer();

struct SoftResetResult {
  bool connected;
  bool usb_reset_ok;
  bool pjl_reset_ok;
  bool ready;
  uint8_t port_status;
  char state_reasons[128];
};

// Full USB + PJL soft recovery: EP0 SOFT_RESET + @PJL EOJ + @PJL RESET + re-probe status.
bool ipp_soft_reset_printer(SoftResetResult *out);

// Stream a crisp low-toner A4 600 dpi PWG_RASTER test page on IF 0.
bool ipp_send_test_page(String &err_msg);

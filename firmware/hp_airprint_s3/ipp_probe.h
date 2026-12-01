#pragma once

#include <Arduino.h>
#include <stdint.h>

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
  int toner_level;       // 0..100 or -1 if unknown
  int preferred_dpi;     // 600 or 300
};

void ipp_caps_init_defaults();
void ipp_caps_get(PrinterCaps *out);

// Query Get-Printer-Attributes over IPP-over-USB and update PrinterCaps.
bool ipp_probe_printer();

// Stream a crisp A4 monochrome URF test page via IPP Print-Job over USB.
bool ipp_send_test_page(String &err_msg);

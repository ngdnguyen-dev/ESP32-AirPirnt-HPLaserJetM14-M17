#include "rgb_led.h"
#include "log_ring.h"

#include <Arduino.h>
#include <string.h>
#include <strings.h>

static const char *TAG = "RGB";

static uint8_t s_mode = RGB_STATUS;
static uint8_t s_bri = 25;
static uint8_t s_r = 0;
static uint8_t s_g = 140;
static uint8_t s_b = 255;
static uint8_t s_pin = 48;

static uint32_t s_col_ready = RGB_DEF_READY;
static uint32_t s_col_print = RGB_DEF_PRINT;
static uint32_t s_col_nousb = RGB_DEF_NOUSB;
static uint32_t s_col_ap    = RGB_DEF_AP;
static uint32_t s_col_wifi  = RGB_DEF_WIFI;
static uint32_t s_col_error = RGB_DEF_ERROR;

static uint8_t s_last_r = 255;
static uint8_t s_last_g = 255;
static uint8_t s_last_b = 255;
static bool s_force_write = true;
static uint32_t s_last_tick_ms = 0;
static volatile uint32_t s_identify_until_ms = 0;
static volatile uint32_t s_preview_until_ms = 0;
static uint8_t s_prev_r = 0, s_prev_g = 0, s_prev_b = 0;

static inline void unpack_rgb(uint32_t c, uint8_t &r, uint8_t &g, uint8_t &b) {
  r = (uint8_t)((c >> 16) & 0xFFu);
  g = (uint8_t)((c >> 8) & 0xFFu);
  b = (uint8_t)(c & 0xFFu);
}

static void write_raw(uint8_t pin, uint8_t r, uint8_t g, uint8_t b) {
  if (!s_force_write && r == s_last_r && g == s_last_g && b == s_last_b) {
    return;
  }
  s_last_r = r;
  s_last_g = g;
  s_last_b = b;
  s_force_write = false;
  rgbLedWrite(pin, r, g, b);
}

static uint8_t scale_chan(uint8_t val, uint8_t bri_pct) {
  if (val == 0 || bri_pct == 0) return 0;
  uint32_t v = ((uint32_t)val * (uint32_t)bri_pct + 50u) / 100u;
  if (v == 0) v = 1;
  if (v > 255u) v = 255u;
  return (uint8_t)v;
}

static uint8_t tri_wave(uint32_t now_ms, uint32_t period_ms) {
  uint32_t phase = now_ms % period_ms;
  uint32_t half = period_ms / 2u;
  if (phase < half) return (uint8_t)((phase * 255u) / half);
  return (uint8_t)(((period_ms - phase) * 255u) / half);
}

static void hue_to_rgb(uint16_t h, uint8_t &r, uint8_t &g, uint8_t &b) {
  h %= 360u;
  uint16_t region = h / 60u;
  uint8_t rem = (uint8_t)(((h % 60u) * 255u) / 60u);
  switch (region) {
    case 0: r = 255; g = rem; b = 0; break;
    case 1: r = (uint8_t)(255 - rem); g = 255; b = 0; break;
    case 2: r = 0; g = 255; b = rem; break;
    case 3: r = 0; g = (uint8_t)(255 - rem); b = 255; break;
    case 4: r = rem; g = 0; b = 255; break;
    default: r = 255; g = 0; b = (uint8_t)(255 - rem); break;
  }
}

void rgb_led_init(const AppConfig *cfg) {
  rgb_led_apply_config(cfg);
  log_printf(TAG, "RGB LED initialized on GPIO %u (mode=%s, bri=%u%%)",
             s_pin, rgb_mode_to_str(s_mode), s_bri);
}

void rgb_led_apply_config(const AppConfig *cfg) {
  if (!cfg) return;
  uint8_t new_pin = (cfg->rgb_pin > 0 && cfg->rgb_pin <= 48) ? cfg->rgb_pin : 48;
  if (new_pin != s_pin) {
    rgbLedWrite(s_pin, 0, 0, 0);
    s_pin = new_pin;
  }
  s_mode = cfg->rgb_mode <= RGB_BREATHE ? cfg->rgb_mode : RGB_STATUS;
  s_bri = cfg->rgb_brightness <= 100 ? cfg->rgb_brightness : 100;
  s_r = cfg->rgb_r;
  s_g = cfg->rgb_g;
  s_b = cfg->rgb_b;
  s_col_ready = cfg->rgb_col_ready;
  s_col_print = cfg->rgb_col_print;
  s_col_nousb = cfg->rgb_col_nousb;
  s_col_ap    = cfg->rgb_col_ap;
  s_col_wifi  = cfg->rgb_col_wifi;
  s_col_error = cfg->rgb_col_error;
  s_force_write = true;
}

void rgb_led_identify(uint32_t duration_ms) {
  s_identify_until_ms = millis() + duration_ms;
  s_force_write = true;
}

void rgb_led_preview(uint8_t r, uint8_t g, uint8_t b, uint32_t duration_ms) {
  s_prev_r = r;
  s_prev_g = g;
  s_prev_b = b;
  s_preview_until_ms = millis() + duration_ms;
  s_force_write = true;
  uint8_t pbri = s_bri > 0 ? s_bri : 25;
  write_raw(s_pin, scale_chan(r, pbri), scale_chan(g, pbri), scale_chan(b, pbri));
}

void rgb_led_loop(bool ap_mode, bool wifi_ok, bool usb_ok, bool printing, bool error_state) {
  uint32_t now = millis();
  if (!s_force_write && (now - s_last_tick_ms) < 33) {
    return;
  }
  s_last_tick_ms = now;

  // Priority 1: Identify-Printer flash overrides any mode
  uint32_t id_until = s_identify_until_ms;
  if (id_until != 0 && (int32_t)(id_until - now) > 0) {
    bool on = ((now / 120u) & 1u) == 0;
    uint8_t v = on ? scale_chan(255, s_bri > 35 ? s_bri : 45) : 0;
    write_raw(s_pin, v, v, v);
    return;
  }
  if (id_until != 0) {
    s_identify_until_ms = 0;
    s_force_write = true;
  }

  // Priority 2: Temporary live color preview while user edits a status color
  uint32_t prev_until = s_preview_until_ms;
  if (prev_until != 0 && (int32_t)(prev_until - now) > 0) {
    uint8_t pbri = s_bri > 0 ? s_bri : 25;
    write_raw(s_pin, scale_chan(s_prev_r, pbri), scale_chan(s_prev_g, pbri), scale_chan(s_prev_b, pbri));
    return;
  }
  if (prev_until != 0) {
    s_preview_until_ms = 0;
    s_force_write = true;
  }

  uint8_t r = 0, g = 0, b = 0;
  uint8_t bri = s_bri;

  if (s_mode == RGB_OFF || bri == 0) {
    write_raw(s_pin, 0, 0, 0);
    return;
  } else if (s_mode == RGB_SOLID) {
    r = s_r; g = s_g; b = s_b;
  } else if (s_mode == RGB_BREATHE) {
    uint8_t w = tri_wave(now, 2600);
    uint16_t f = 30u + ((uint16_t)w * 225u) / 255u;
    r = (uint8_t)(((uint16_t)s_r * f) / 255u);
    g = (uint8_t)(((uint16_t)s_g * f) / 255u);
    b = (uint8_t)(((uint16_t)s_b * f) / 255u);
  } else if (s_mode == RGB_RAINBOW) {
    uint16_t hue = (uint16_t)((now / 18u) % 360u);
    hue_to_rgb(hue, r, g, b);
  } else {
    // RGB_STATUS: customizable per-state colors + distinct animation per condition
    // Error (e.g. mid-job paper-out on HP M15a) takes priority over printing so user notices immediately!
    uint8_t br = 0, bg = 0, bb = 0;
    if (error_state) {
      unpack_rgb(s_col_error, br, bg, bb);
      bool on = ((now / 350u) & 1u) == 0;
      r = on ? br : 0;
      g = on ? bg : 0;
      b = on ? bb : 0;
    } else if (printing) {
      unpack_rgb(s_col_print, br, bg, bb);
      uint8_t w = tri_wave(now, 700);
      uint16_t f = 60u + ((uint16_t)w * 195u) / 255u;
      r = (uint8_t)(((uint16_t)br * f) / 255u);
      g = (uint8_t)(((uint16_t)bg * f) / 255u);
      b = (uint8_t)(((uint16_t)bb * f) / 255u);
    } else if (ap_mode) {
      unpack_rgb(s_col_ap, br, bg, bb);
      uint8_t w = tri_wave(now, 2400);
      uint16_t f = 35u + ((uint16_t)w * 220u) / 255u;
      r = (uint8_t)(((uint16_t)br * f) / 255u);
      g = (uint8_t)(((uint16_t)bg * f) / 255u);
      b = (uint8_t)(((uint16_t)bb * f) / 255u);
    } else if (!wifi_ok) {
      unpack_rgb(s_col_wifi, br, bg, bb);
      bool on = ((now / 450u) & 1u) == 0;
      r = on ? br : 0;
      g = on ? bg : 0;
      b = on ? bb : 0;
    } else if (!usb_ok) {
      unpack_rgb(s_col_nousb, br, bg, bb);
      uint8_t w = tri_wave(now, 3000);
      uint16_t f = 50u + ((uint16_t)w * 205u) / 255u;
      r = (uint8_t)(((uint16_t)br * f) / 255u);
      g = (uint8_t)(((uint16_t)bg * f) / 255u);
      b = (uint8_t)(((uint16_t)bb * f) / 255u);
    } else {
      unpack_rgb(s_col_ready, r, g, b);
    }
  }

  write_raw(s_pin, scale_chan(r, bri), scale_chan(g, bri), scale_chan(b, bri));
}

const char *rgb_mode_to_str(uint8_t mode) {
  switch (mode) {
    case RGB_OFF: return "off";
    case RGB_SOLID: return "solid";
    case RGB_RAINBOW: return "rainbow";
    case RGB_BREATHE: return "breathe";
    default: return "status";
  }
}

uint8_t rgb_mode_from_str(const char *s) {
  if (!s) return RGB_STATUS;
  if (strcasecmp(s, "off") == 0) return RGB_OFF;
  if (strcasecmp(s, "solid") == 0) return RGB_SOLID;
  if (strcasecmp(s, "rainbow") == 0) return RGB_RAINBOW;
  if (strcasecmp(s, "breathe") == 0) return RGB_BREATHE;
  return RGB_STATUS;
}

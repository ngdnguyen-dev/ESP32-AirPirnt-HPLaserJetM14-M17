#pragma once

#include <Arduino.h>
#include <stdint.h>
#include <stddef.h>

// Read callback returning >0 bytes read, 0 on clean EOF, <0 on error.
typedef int (*RasterReadFn)(void *ctx, uint8_t *buf, size_t max_len);

// Optional progress callback invoked per page/chunk.
typedef void (*RasterProgressFn)(void *ctx, uint32_t pages_done, uint32_t usb_bytes_sent);

struct RasterConvertResult {
  bool ok;
  bool canceled;
  uint32_t pages;
  uint32_t input_bytes;
  uint32_t usb_bytes;
  uint32_t crc32;
  char error[96];
};

// Stream an incoming document (image/urf "UNIRAST\0", image/pwg-raster "RaS2",
// or raw PJL) and write HP M15a-compatible PJL + PWG_RASTER (sgray_8) to USB IF 0.
// Caller must have acquired `usb_ch` via usb_ipp_acquire() unless `dry_run` is true.
RasterConvertResult raster_stream_to_usb(
    int usb_ch,
    RasterReadFn read_fn,
    void *read_ctx,
    volatile bool *cancel_flag,
    RasterProgressFn progress_fn,
    void *progress_ctx,
    bool dry_run = false);

// Helper to build a PWG 5102.4 1796-byte sgray_8 page header.
void pwg_build_sgray8_header(uint8_t hdr[1796],
                             uint32_t width,
                             uint32_t height,
                             uint32_t dpi,
                             uint32_t total_pages,
                             uint32_t quality);

// Helper to encode one 8-bit grayscale row using PWG 5102.4 PackBits (never emits 0x80).
// `out` must have capacity >= width + (width / 128) + 8. Returns encoded byte count.
size_t pwg_encode_gray8_row(const uint8_t *row, uint32_t width, uint8_t *out);

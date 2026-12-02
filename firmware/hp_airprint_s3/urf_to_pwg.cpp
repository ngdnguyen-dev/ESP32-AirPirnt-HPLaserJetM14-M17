#include "urf_to_pwg.h"
#include "usb_ipp.h"
#include "log_ring.h"

#include <Arduino.h>
#include <string.h>
#include <stdlib.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/semphr.h>

static const char *TAG = "RASTER";

static constexpr uint32_t MAX_RASTER_WIDTH = 6400;   // > 10.6" at 600 dpi
static constexpr uint32_t MAX_RASTER_HEIGHT = 16000; // > 26" at 600 dpi
static constexpr uint32_t USB_WRITE_TIMEOUT_MS = 30000;

static inline void put_be32(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)(v >> 24);
  p[1] = (uint8_t)(v >> 16);
  p[2] = (uint8_t)(v >> 8);
  p[3] = (uint8_t)(v & 0xFF);
}

static inline uint32_t get_be32(const uint8_t *p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
         ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static inline uint8_t rgb_to_sgray(uint8_t r, uint8_t g, uint8_t b) {
  uint32_t y = (77u * r + 150u * g + 29u * b + 128u) >> 8;
  return (uint8_t)(y > 255u ? 255u : y);
}

void pwg_build_sgray8_header(uint8_t hdr[1796],
                             uint32_t width,
                             uint32_t height,
                             uint32_t dpi,
                             uint32_t total_pages,
                             uint32_t quality) {
  memset(hdr, 0, 1796);
  if (dpi == 0) dpi = 600;
  if (quality < 3 || quality > 5) quality = 4;

  // MediaClass = "PwgRaster"
  memcpy(hdr, "PwgRaster", 9);

  // HWResolution (offset 276)
  put_be32(hdr + 276, dpi);
  put_be32(hdr + 280, dpi);

  // NumCopies (offset 340) = 1 (CP1: client repeats pages for multi-copy)
  put_be32(hdr + 340, 1);

  // PageSize in points (offset 352)
  uint32_t pt_w = (width * 72u + dpi / 2u) / dpi;
  uint32_t pt_h = (height * 72u + dpi / 2u) / dpi;
  put_be32(hdr + 352, pt_w);
  put_be32(hdr + 356, pt_h);

  // Dimensions & color space
  put_be32(hdr + 372, width);   // cupsWidth
  put_be32(hdr + 376, height);  // cupsHeight
  put_be32(hdr + 384, 8);       // cupsBitsPerColor
  put_be32(hdr + 388, 8);       // cupsBitsPerPixel
  put_be32(hdr + 392, width);   // cupsBytesPerLine
  put_be32(hdr + 396, 0);       // cupsColorOrder = CUPS_ORDER_CHUNKED
  put_be32(hdr + 400, 18);      // cupsColorSpace = CUPS_CSPACE_SW (sgray)
  put_be32(hdr + 420, 1);       // cupsNumColors

  // PWG Raster integer extensions (offset 452)
  put_be32(hdr + 452, total_pages); // cupsInteger[0] = TotalPageCount
  put_be32(hdr + 456, 1);           // cupsInteger[1] = CrossFeedTransform (+1)
  put_be32(hdr + 460, 1);           // cupsInteger[2] = FeedTransform (+1)
  put_be32(hdr + 480, 0x00FFFFFFu); // cupsInteger[7] = AlternatePrimary (white)
  put_be32(hdr + 484, quality);     // cupsInteger[8] = PrintQuality

  // cupsPageSizeName (offset 1732)
  const char *media_name = "iso_a4_210x297mm";
  if (pt_w >= 602 && pt_w <= 622 && pt_h >= 782 && pt_h <= 802) {
    media_name = "na_letter_8.5x11in";
  } else if (pt_w >= 410 && pt_w <= 430 && pt_h >= 585 && pt_h <= 605) {
    media_name = "iso_a5_148x210mm";
  } else if (pt_w >= 288 && pt_w <= 308 && pt_h >= 410 && pt_h <= 430) {
    media_name = "iso_a6_105x148mm";
  } else if (pt_w >= 506 && pt_w <= 526 && pt_h >= 718 && pt_h <= 738) {
    media_name = "jis_b5_182x257mm";
  } else if (pt_w >= 449 && pt_w <= 469 && pt_h >= 639 && pt_h <= 659) {
    media_name = "iso_c5_162x229mm";
  } else if (pt_w >= 302 && pt_w <= 322 && pt_h >= 614 && pt_h <= 634) {
    media_name = "iso_dl_110x220mm";
  } else if (pt_w >= 287 && pt_w <= 307 && pt_h >= 674 && pt_h <= 694) {
    media_name = "na_number-10_4.125x9.5in";
  } else if (pt_w >= 512 && pt_w <= 532 && pt_h >= 746 && pt_h <= 766) {
    media_name = "na_executive_7.25x10.5in";
  } else if (pt_w >= 602 && pt_w <= 622 && pt_h >= 998 && pt_h <= 1018) {
    media_name = "na_legal_8.5x14in";
  }
  strncpy((char *)(hdr + 1732), media_name, 63);
}

size_t pwg_encode_gray8_row(const uint8_t *row, uint32_t width, uint8_t *out) {
  size_t op = 0;
  uint32_t i = 0;
  while (i < width) {
    uint8_t v = row[i];
    uint32_t j = i + 1;
    while (j < width && row[j] == v && (j - i) < 128) {
      j++;
    }
    uint32_t run = j - i;
    if (run >= 2) {
      out[op++] = (uint8_t)(run - 1);
      out[op++] = v;
      i = j;
    } else {
      uint32_t start = i;
      i++;
      while (i < width && (i - start) < 128) {
        if (i + 2 < width && row[i] == row[i + 1] && row[i] == row[i + 2]) {
          break;
        }
        i++;
      }
      uint32_t lit = i - start;
      if (lit == 1) {
        out[op++] = 0; // repeat 1 time
        out[op++] = row[start];
      } else {
        out[op++] = (uint8_t)(257u - lit); // 129..255 (never 128!)
        memcpy(out + op, row + start, lit);
        op += lit;
      }
    }
  }
  return op;
}

// Buffered reader over RasterReadFn for fast byte/packet parsing
struct StreamReader {
  RasterReadFn fn;
  void *ctx;
  uint8_t *buf;
  size_t cap;
  size_t pos;
  size_t len;
  uint32_t total_read;
  bool eof;
  bool err;

  bool fill() {
    if (eof || err) return false;
    int r = fn(ctx, buf, cap);
    if (r < 0) {
      err = true;
      return false;
    }
    if (r == 0) {
      eof = true;
      return false;
    }
    pos = 0;
    len = (size_t)r;
    total_read += (uint32_t)r;
    return true;
  }

  inline int read_byte() {
    if (pos < len) return buf[pos++];
    if (!fill()) return -1;
    return buf[pos++];
  }

  // Returns exact bytes read (may be < n only on EOF or error)
  size_t read_exact(uint8_t *dst, size_t n) {
    size_t got = 0;
    while (got < n) {
      if (pos < len) {
        size_t avail = len - pos;
        size_t take = (n - got) < avail ? (n - got) : avail;
        memcpy(dst + got, buf + pos, take);
        pos += take;
        got += take;
      } else {
        if (!fill()) break;
      }
    }
    return got;
  }
};

// Fast 16-entry nibble IEEE CRC32 (for deterministic Dry-Run & real print telemetry)
static uint32_t crc32_update(uint32_t crc, const uint8_t *data, size_t len) {
  static constexpr uint32_t kTbl[16] = {
    0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu,
    0x76DC4190u, 0x6B6B51F4u, 0x4DB26158u, 0x5005713Cu,
    0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu,
    0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu
  };
  crc = ~crc;
  for (size_t i = 0; i < len; i++) {
    uint8_t b = data[i];
    crc = kTbl[(crc ^ b) & 0x0Fu] ^ (crc >> 4);
    crc = kTbl[(crc ^ (b >> 4)) & 0x0Fu] ^ (crc >> 4);
  }
  return ~crc;
}

// 2 MB Lock-free SPSC PSRAM Ring Buffer + Async Ping-Pong USB TX task
// Decouples Wi-Fi TCP RX (iPhone AirPrint 600 DPI bursts) from double-buffered 2x8KB USB 12 Mbps TX
// so both run 100% in parallel, while reacting to Cancel-Job within <=250ms and paper-out via EP0.
static constexpr size_t PSRAM_RING_CAP = 2u * 1024u * 1024u; // 2 MB (power of 2)
static constexpr size_t PSRAM_RING_MASK = PSRAM_RING_CAP - 1u;

struct PsramUsbRing {
  uint8_t *buf;
  volatile uint32_t head;
  volatile uint32_t tail;
  volatile bool producer_done;
  volatile bool aborted;
  volatile bool consumer_err;
  volatile bool consumer_canceled;
  volatile bool consumer_exited;
  volatile bool *cancel_flag;
  bool dry_run;
  int usb_ch;
  uint32_t total_written;
  uint32_t crc32;
  SemaphoreHandle_t data_sem;
  SemaphoreHandle_t space_sem;
  SemaphoreHandle_t done_sem;

  static void tx_task(void *arg) {
    PsramUsbRing *r = (PsramUsbRing *)arg;
    if (!r->dry_run && !usb_ipp_stream_begin(r->usb_ch)) {
      r->consumer_err = true;
      r->consumer_exited = true;
      xSemaphoreGive(r->space_sem);
      xSemaphoreGive(r->done_sem);
      vTaskDelete(nullptr);
      return;
    }

    while (true) {
      if (r->aborted || (r->cancel_flag && *r->cancel_flag)) {
        r->consumer_canceled = true;
        if (!r->dry_run) usb_ipp_stream_abort(r->usb_ch);
        break;
      }

      uint32_t avail = r->head - r->tail;
      if (avail == 0) {
        if (r->producer_done) break;
        xSemaphoreTake(r->data_sem, pdMS_TO_TICKS(20));
        continue;
      }
      // Coalesce small chunks up to 8 KB unless producer is done
      if (avail < 8192u && !r->producer_done) {
        xSemaphoreTake(r->data_sem, pdMS_TO_TICKS(15));
        avail = r->head - r->tail;
        if (avail == 0) continue;
      }

      uint32_t t_idx = r->tail & PSRAM_RING_MASK;
      uint32_t contig = (uint32_t)(PSRAM_RING_CAP - t_idx);
      uint32_t chunk = avail;
      if (chunk > 8192u) chunk = 8192u;
      if (chunk > contig) chunk = contig;

      __sync_synchronize();
      const uint8_t *ptr = r->buf + t_idx;
      r->crc32 = crc32_update(r->crc32, ptr, chunk);

      if (!r->dry_run) {
        UsbStreamStatus st = usb_ipp_stream_write(r->usb_ch, ptr, chunk, r->cancel_flag);
        if (st == USB_STREAM_CANCELED) {
          r->consumer_canceled = true;
          xSemaphoreGive(r->space_sem);
          break;
        }
        if (st != USB_STREAM_OK) {
          r->consumer_err = true;
          xSemaphoreGive(r->space_sem);
          break;
        }
      } else {
        taskYIELD();
      }

      __sync_synchronize();
      r->tail += chunk;
      r->total_written += chunk;
      xSemaphoreGive(r->space_sem);
    }

    // Drain any final in-flight ping-pong DMA transfer on clean completion
    if (!r->dry_run && !r->consumer_err && !r->consumer_canceled && !r->aborted) {
      UsbStreamStatus fs = usb_ipp_stream_flush(r->usb_ch, r->cancel_flag);
      if (fs == USB_STREAM_CANCELED) r->consumer_canceled = true;
      else if (fs != USB_STREAM_OK) r->consumer_err = true;
    }

    r->consumer_exited = true;
    xSemaphoreGive(r->space_sem);
    xSemaphoreGive(r->done_sem);
    vTaskDelete(nullptr);
  }

  static PsramUsbRing *start(int ch, volatile bool *cancel_flag, bool dry_run) {
    if (!psramFound() || ESP.getFreePsram() < (PSRAM_RING_CAP + 512u * 1024u)) {
      return nullptr;
    }
    PsramUsbRing *r = (PsramUsbRing *)calloc(1, sizeof(PsramUsbRing));
    if (!r) return nullptr;
    r->buf = (uint8_t *)ps_malloc(PSRAM_RING_CAP);
    r->data_sem = xSemaphoreCreateBinary();
    r->space_sem = xSemaphoreCreateBinary();
    r->done_sem = xSemaphoreCreateBinary();
    r->usb_ch = ch;
    r->cancel_flag = cancel_flag;
    r->dry_run = dry_run;
    if (!r->buf || !r->data_sem || !r->space_sem || !r->done_sem) {
      if (r->data_sem) vSemaphoreDelete(r->data_sem);
      if (r->space_sem) vSemaphoreDelete(r->space_sem);
      if (r->done_sem) vSemaphoreDelete(r->done_sem);
      free(r->buf);
      free(r);
      return nullptr;
    }
    if (xTaskCreatePinnedToCore(tx_task, "usb_tx", 4096, r, 3, nullptr, 1) != pdPASS) {
      vSemaphoreDelete(r->data_sem);
      vSemaphoreDelete(r->space_sem);
      vSemaphoreDelete(r->done_sem);
      free(r->buf);
      free(r);
      return nullptr;
    }
    log_printf(TAG, "PSRAM async ring enabled (2 MB parallel Wi-Fi RX / %s)",
               dry_run ? "DRY-RUN sink" : "2x8KB ping-pong USB TX");
    return r;
  }

  bool write_all(const uint8_t *data, size_t n) {
    while (n > 0) {
      if (consumer_err || consumer_canceled || aborted || (cancel_flag && *cancel_flag)) {
        return false;
      }
      uint32_t used = head - tail;
      uint32_t free_sp = (uint32_t)PSRAM_RING_CAP - used;
      if (free_sp == 0) {
        xSemaphoreTake(space_sem, pdMS_TO_TICKS(50));
        continue;
      }
      uint32_t take = (n < free_sp) ? (uint32_t)n : free_sp;
      uint32_t h_idx = head & PSRAM_RING_MASK;
      uint32_t first = (uint32_t)(PSRAM_RING_CAP - h_idx);
      if (first > take) first = take;
      __sync_synchronize();
      memcpy(buf + h_idx, data, first);
      if (take > first) {
        memcpy(buf, data + first, take - first);
      }
      __sync_synchronize();
      head += take;
      if (used == 0 || (head - tail) >= 8192u) {
        xSemaphoreGive(data_sem);
      }
      data += take;
      n -= take;
    }
    return true;
  }

  bool finish_and_destroy(bool abort_now, uint32_t &usb_bytes_out, uint32_t &crc_out, bool &was_canceled) {
    if (abort_now) aborted = true;
    producer_done = true;
    xSemaphoreGive(data_sem);
    while (!consumer_exited) {
      xSemaphoreTake(done_sem, pdMS_TO_TICKS(200));
    }
    bool ok = !consumer_err && !consumer_canceled;
    was_canceled = consumer_canceled || aborted;
    usb_bytes_out = total_written;
    crc_out = crc32;
    vSemaphoreDelete(data_sem);
    vSemaphoreDelete(space_sem);
    vSemaphoreDelete(done_sem);
    free(buf);
    free(this);
    return ok;
  }
};

// Buffered 8KB writer to USB IF 0 Bulk OUT (or 2 MB PSRAM async ring when PSRAM is present)
struct UsbBufWriter {
  int ch;
  uint8_t *buf;
  size_t cap;
  size_t pos;
  uint32_t total_written;
  uint32_t crc32;
  bool failed;
  bool canceled;
  bool dry_run;
  volatile bool *cancel_flag;
  PsramUsbRing *ring;

  bool flush() {
    if (failed) return false;
    if (pos == 0) return true;
    if (ring) {
      if (!ring->write_all(buf, pos)) {
        failed = true;
        if (ring->consumer_canceled || (cancel_flag && *cancel_flag)) canceled = true;
        return false;
      }
    } else {
      crc32 = crc32_update(crc32, buf, pos);
      if (!dry_run) {
        UsbStreamStatus st = usb_ipp_stream_write(ch, buf, pos, cancel_flag);
        if (st != USB_STREAM_OK) {
          failed = true;
          if (st == USB_STREAM_CANCELED) canceled = true;
          return false;
        }
      }
    }
    total_written += (uint32_t)pos;
    pos = 0;
    return true;
  }

  bool write(const uint8_t *data, size_t n) {
    if (failed) return false;
    while (n > 0) {
      size_t space = cap - pos;
      if (space == 0) {
        if (!flush()) return false;
        space = cap;
      }
      size_t take = n < space ? n : space;
      memcpy(buf + pos, data, take);
      pos += take;
      data += take;
      n -= take;
    }
    return true;
  }

  inline bool write_byte(uint8_t b) {
    if (pos >= cap) {
      if (!flush()) return false;
    }
    buf[pos++] = b;
    return true;
  }

  bool write_str(const char *s) {
    return write((const uint8_t *)s, strlen(s));
  }
};

static bool emit_pjl_pwg_start(UsbBufWriter &w) {
  return w.write_str("\x1b%-12345X@PJL JOB\r\n@PJL ENTER LANGUAGE=PWG_RASTER\r\nRaS2");
}

static bool emit_pjl_eoj(UsbBufWriter &w) {
  if (!w.write_str("\x1b%-12345X@PJL EOJ\r\n\x1b%-12345X")) return false;
  return w.flush();
}

static inline bool emit_white_run_pwg(UsbBufWriter &wr, uint32_t count) {
  while (count > 0) {
    uint32_t run = count > 128u ? 128u : count;
    if (!wr.write_byte((uint8_t)(run - 1u)) || !wr.write_byte(0xFF)) return false;
    count -= run;
  }
  return true;
}

static bool pad_white_lines_pwg(UsbBufWriter &wr, uint32_t width, uint32_t lines) {
  while (lines > 0) {
    uint32_t rep = lines > 256u ? 256u : lines;
    if (!wr.write_byte((uint8_t)(rep - 1u))) return false;
    if (!emit_white_run_pwg(wr, width)) return false;
    lines -= rep;
  }
  return true;
}

// Convert Apple URF ("UNIRAST\0") stream -> PJL + PWG_RASTER (sgray_8)
// Fast-path for 8-bit grayscale (W8/K8) translates PackBits packets directly without
// full-row decode/re-encode (~30-50x faster CPU and zero row-buffer RAM!).
static bool convert_urf_stream(StreamReader &rd,
                               UsbBufWriter &wr,
                               uint8_t *pwg_hdr,
                               volatile bool *cancel_flag,
                               RasterProgressFn progress_fn,
                               void *progress_ctx,
                               RasterConvertResult &res) {
  uint8_t rest[8];
  if (rd.read_exact(rest, 8) != 8 || memcmp(rest, "AST\0", 4) != 0) {
    snprintf(res.error, sizeof(res.error), "Invalid URF file header");
    return false;
  }
  uint32_t declared_pages = get_be32(rest + 4);
  log_printf(TAG, "URF stream start (declared_pages=%u)", declared_pages);

  if (!emit_pjl_pwg_start(wr)) {
    snprintf(res.error, sizeof(res.error), "USB write failed at PJL start");
    return false;
  }

  uint8_t *gray_row = nullptr;
  uint8_t *enc_row = nullptr;
  uint32_t pages = 0;

  while (true) {
    if (cancel_flag && *cancel_flag) {
      snprintf(res.error, sizeof(res.error), "Job canceled");
      free(gray_row); free(enc_row);
      return false;
    }

    uint8_t uhdr[32];
    size_t got = rd.read_exact(uhdr, 32);
    if (got == 0 && rd.eof) {
      break; // Clean end of URF document!
    }
    if (got != 32) {
      if (pages > 0 && rd.eof) break;
      snprintf(res.error, sizeof(res.error), "Truncated URF page header (%u B)", (unsigned)got);
      emit_pjl_eoj(wr);
      free(gray_row); free(enc_row);
      return false;
    }

    uint8_t bpp = uhdr[0];
    uint8_t cspace = uhdr[1];
    uint8_t quality = uhdr[3];
    uint32_t width = get_be32(uhdr + 12);
    uint32_t height = get_be32(uhdr + 16);
    uint32_t dpi = get_be32(uhdr + 20);

    if (width == 0 || width > MAX_RASTER_WIDTH || height == 0 || height > MAX_RASTER_HEIGHT) {
      snprintf(res.error, sizeof(res.error), "Unsupported URF size %ux%u", width, height);
      emit_pjl_eoj(wr);
      free(gray_row); free(enc_row);
      return false;
    }
    if (bpp != 8 && bpp != 24 && bpp != 32) {
      snprintf(res.error, sizeof(res.error), "Unsupported URF bpp=%u", bpp);
      emit_pjl_eoj(wr);
      free(gray_row); free(enc_row);
      return false;
    }
    uint32_t bpp_bytes = bpp / 8u;
    bool invert_k = (bpp == 8 && cspace == 4); // DeviceBlack K8

    log_printf(TAG, "URF Page #%u: %ux%u @ %u dpi (bpp=%u cs=%u%s)",
               pages + 1, width, height, dpi, bpp, cspace, bpp == 8 ? " FAST-W8" : "");

    pwg_build_sgray8_header(pwg_hdr, width, height, dpi, declared_pages, quality);
    if (!wr.write(pwg_hdr, 1796)) {
      snprintf(res.error, sizeof(res.error), "USB write failed at PWG header");
      free(gray_row); free(enc_row);
      return false;
    }

    uint32_t y = 0;
    uint32_t yield_ctr = 0;

    if (bpp == 8) {
      // ULTRA-FAST DIRECT PACKET TRANSLATION (URF W8/K8 -> PWG sgray_8)
      uint8_t lit[128];
      while (y < height) {
        if ((++yield_ctr & 0x3Fu) == 0) taskYIELD();

        if (cancel_flag && *cancel_flag) {
          snprintf(res.error, sizeof(res.error), "Job canceled");
          free(gray_row); free(enc_row);
          return false;
        }

        int rep_i = rd.read_byte();
        if (rep_i < 0) {
          log_printf(TAG, "Warn: URF EOF at line %u/%u, padding white", y, height);
          pad_white_lines_pwg(wr, width, height - y);
          break;
        }

        uint32_t line_count = (uint32_t)rep_i + 1u;
        if (y + line_count > height) line_count = height - y;
        if (!wr.write_byte((uint8_t)(line_count - 1u))) {
          snprintf(res.error, sizeof(res.error), "USB write error at line %u", y);
          free(gray_row); free(enc_row);
          return false;
        }

        uint32_t x = 0;
        while (x < width) {
          int code = rd.read_byte();
          if (code < 0 || code == 128) {
            if (!emit_white_run_pwg(wr, width - x)) {
              snprintf(res.error, sizeof(res.error), "USB write error at line %u", y);
              free(gray_row); free(enc_row);
              return false;
            }
            x = width;
          } else if (code < 128) {
            int px = rd.read_byte();
            if (px < 0) {
              if (!emit_white_run_pwg(wr, width - x)) {
                snprintf(res.error, sizeof(res.error), "USB write error at line %u", y);
                free(gray_row); free(enc_row);
                return false;
              }
              x = width;
              break;
            }
            uint32_t n = (uint32_t)code + 1u;
            uint32_t take = (x + n > width) ? (width - x) : n;
            uint8_t g = invert_k ? (uint8_t)(255u - (uint8_t)px) : (uint8_t)px;
            if (!wr.write_byte((uint8_t)(take - 1u)) || !wr.write_byte(g)) {
              snprintf(res.error, sizeof(res.error), "USB write error at line %u", y);
              free(gray_row); free(enc_row);
              return false;
            }
            x += take;
          } else {
            uint32_t n = 257u - (uint32_t)code; // 2..128
            size_t rgot = rd.read_exact(lit, n);
            uint32_t take = (x + n > width) ? (width - x) : n;
            if (rgot < take) memset(lit + rgot, invert_k ? 0x00 : 0xFF, take - rgot);
            if (invert_k) {
              for (uint32_t k = 0; k < take; k++) lit[k] = (uint8_t)(255u - lit[k]);
            }
            bool wok = (take == 1u)
                ? (wr.write_byte(0u) && wr.write_byte(lit[0]))
                : (wr.write_byte((uint8_t)(257u - take)) && wr.write(lit, take));
            if (!wok) {
              snprintf(res.error, sizeof(res.error), "USB write error at line %u", y);
              free(gray_row); free(enc_row);
              return false;
            }
            x += take;
          }
        }
        y += line_count;
      }
    } else {
      // Fallback path for 24-bit RGB / 32-bit CMYK URF (lazy-allocate row buffers)
      if (!gray_row) gray_row = (uint8_t *)malloc(MAX_RASTER_WIDTH);
      if (!enc_row) enc_row = (uint8_t *)malloc(MAX_RASTER_WIDTH + MAX_RASTER_WIDTH / 64 + 64);
      if (!gray_row || !enc_row) {
        free(gray_row); free(enc_row);
        snprintf(res.error, sizeof(res.error), "Out of RAM for RGB/CMYK URF row buffers");
        emit_pjl_eoj(wr);
        return false;
      }

      uint8_t px_chunk[128 * 4];
      while (y < height) {
        if ((++yield_ctr & 0x1Fu) == 0) taskYIELD();

        if (cancel_flag && *cancel_flag) {
          snprintf(res.error, sizeof(res.error), "Job canceled");
          free(gray_row); free(enc_row);
          return false;
        }

        int rep_i = rd.read_byte();
        if (rep_i < 0) {
          log_printf(TAG, "Warn: URF EOF at line %u/%u, padding white", y, height);
          pad_white_lines_pwg(wr, width, height - y);
          break;
        }

        uint32_t line_count = (uint32_t)rep_i + 1u;
        if (y + line_count > height) line_count = height - y;

        uint32_t x = 0;
        while (x < width) {
          int code = rd.read_byte();
          if (code < 0 || code == 128) {
            memset(gray_row + x, 0xFF, width - x);
            x = width;
          } else if (code < 128) {
            uint32_t n = (uint32_t)code + 1u;
            uint8_t px[4] = {255, 255, 255, 0};
            if (rd.read_exact(px, bpp_bytes) != bpp_bytes) {
              memset(gray_row + x, 0xFF, width - x);
              x = width;
              break;
            }
            uint8_t g;
            if (bpp == 24) {
              g = rgb_to_sgray(px[0], px[1], px[2]);
            } else if (cspace == 6) {
              uint32_t r = (255u - px[0]) * (255u - px[3]) / 255u;
              uint32_t gr = (255u - px[1]) * (255u - px[3]) / 255u;
              uint32_t b = (255u - px[2]) * (255u - px[3]) / 255u;
              g = rgb_to_sgray((uint8_t)r, (uint8_t)gr, (uint8_t)b);
            } else {
              g = rgb_to_sgray(px[0], px[1], px[2]);
            }
            uint32_t fill = (x + n > width) ? (width - x) : n;
            memset(gray_row + x, g, fill);
            x += fill;
          } else {
            uint32_t n = 257u - (uint32_t)code;
            size_t need = (size_t)n * bpp_bytes;
            size_t rgot = rd.read_exact(px_chunk, need);
            for (uint32_t k = 0; k < n && x < width; k++) {
              size_t off = (size_t)k * bpp_bytes;
              if (off + bpp_bytes > rgot) {
                memset(gray_row + x, 0xFF, width - x);
                x = width;
                break;
              }
              const uint8_t *px = px_chunk + off;
              uint8_t g;
              if (bpp == 24) {
                g = rgb_to_sgray(px[0], px[1], px[2]);
              } else if (cspace == 6) {
                uint32_t r = (255u - px[0]) * (255u - px[3]) / 255u;
                uint32_t gr = (255u - px[1]) * (255u - px[3]) / 255u;
                uint32_t b = (255u - px[2]) * (255u - px[3]) / 255u;
                g = rgb_to_sgray((uint8_t)r, (uint8_t)gr, (uint8_t)b);
              } else {
                g = rgb_to_sgray(px[0], px[1], px[2]);
              }
              gray_row[x++] = g;
            }
          }
        }

        size_t elen = pwg_encode_gray8_row(gray_row, width, enc_row);
        if (!wr.write_byte((uint8_t)(line_count - 1u)) || !wr.write(enc_row, elen)) {
          snprintf(res.error, sizeof(res.error), "USB write error at line %u", y);
          free(gray_row); free(enc_row);
          return false;
        }
        y += line_count;
      }
    }

    pages++;
    wr.flush();
    if (progress_fn) progress_fn(progress_ctx, pages, wr.total_written);
    if (declared_pages > 0 && pages >= declared_pages) {
      break;
    }
  }

  free(gray_row);
  free(enc_row);

  if (!emit_pjl_eoj(wr)) {
    snprintf(res.error, sizeof(res.error), "USB write failed at PJL EOJ");
    return false;
  }

  res.pages = pages;
  res.ok = (pages > 0);
  if (!res.ok) snprintf(res.error, sizeof(res.error), "Empty URF document (0 pages)");
  return res.ok;
}

// Convert/normalize incoming PWG Raster ("RaS2") -> PJL + PWG_RASTER (sgray_8)
// Fast-path for 8-bit grayscale streams PackBits directly (~30x faster, zero row-buffer RAM).
static bool convert_pwg_stream(StreamReader &rd,
                               UsbBufWriter &wr,
                               uint8_t *in_hdr,
                               uint8_t *out_hdr,
                               volatile bool *cancel_flag,
                               RasterProgressFn progress_fn,
                               void *progress_ctx,
                               RasterConvertResult &res) {
  log_printf(TAG, "PWG_RASTER stream start");

  if (!emit_pjl_pwg_start(wr)) {
    snprintf(res.error, sizeof(res.error), "USB write failed at PJL start");
    return false;
  }

  uint8_t *gray_row = nullptr;
  uint8_t *enc_row = nullptr;
  uint32_t pages = 0;

  while (true) {
    if (cancel_flag && *cancel_flag) {
      snprintf(res.error, sizeof(res.error), "Job canceled");
      free(gray_row); free(enc_row);
      return false;
    }

    size_t got = rd.read_exact(in_hdr, 1796);
    if (got == 0 && rd.eof) break;
    if (got != 1796) {
      if (pages > 0 && rd.eof) break;
      snprintf(res.error, sizeof(res.error), "Truncated PWG header (%u B)", (unsigned)got);
      emit_pjl_eoj(wr);
      free(gray_row); free(enc_row);
      return false;
    }

    uint32_t dpi = get_be32(in_hdr + 276);
    uint32_t width = get_be32(in_hdr + 372);
    uint32_t height = get_be32(in_hdr + 376);
    uint32_t bpc = get_be32(in_hdr + 384);
    uint32_t bpp = get_be32(in_hdr + 388);
    uint32_t bpl = get_be32(in_hdr + 392);
    uint32_t cspace = get_be32(in_hdr + 400);
    uint32_t total_pages = get_be32(in_hdr + 452);
    uint32_t quality = get_be32(in_hdr + 484);

    if (width == 0 || width > MAX_RASTER_WIDTH || height == 0 || height > MAX_RASTER_HEIGHT) {
      snprintf(res.error, sizeof(res.error), "Unsupported PWG size %ux%u", width, height);
      emit_pjl_eoj(wr);
      free(gray_row); free(enc_row);
      return false;
    }
    if (bpp != 1 && bpp != 8 && bpp != 24) {
      snprintf(res.error, sizeof(res.error), "Unsupported PWG bpp=%u cs=%u", bpp, cspace);
      emit_pjl_eoj(wr);
      free(gray_row); free(enc_row);
      return false;
    }

    log_printf(TAG, "PWG Page #%u: %ux%u @ %u dpi (bpp=%u bpc=%u cs=%u%s)",
               pages + 1, width, height, dpi, bpp, bpc, cspace, bpp == 8 ? " FAST-G8" : "");

    pwg_build_sgray8_header(out_hdr, width, height, dpi, total_pages, quality);
    if (!wr.write(out_hdr, 1796)) {
      snprintf(res.error, sizeof(res.error), "USB write failed at PWG header");
      free(gray_row); free(enc_row);
      return false;
    }

    bool invert_k = (cspace == 3); // CUPS_CSPACE_K (0=white, max=black)
    uint32_t y = 0;
    uint32_t yield_ctr = 0;

    if (bpp == 8) {
      uint8_t lit[128];
      while (y < height) {
        if ((++yield_ctr & 0x3Fu) == 0) taskYIELD();

        if (cancel_flag && *cancel_flag) {
          snprintf(res.error, sizeof(res.error), "Job canceled");
          free(gray_row); free(enc_row);
          return false;
        }

        int rep_i = rd.read_byte();
        if (rep_i < 0) {
          pad_white_lines_pwg(wr, width, height - y);
          break;
        }
        uint32_t line_count = (uint32_t)rep_i + 1u;
        if (y + line_count > height) line_count = height - y;
        if (!wr.write_byte((uint8_t)(line_count - 1u))) {
          snprintf(res.error, sizeof(res.error), "USB write error at PWG line %u", y);
          free(gray_row); free(enc_row);
          return false;
        }

        uint32_t x = 0;
        while (x < width) {
          int code = rd.read_byte();
          if (code < 0 || code == 128) {
            if (!emit_white_run_pwg(wr, width - x)) {
              snprintf(res.error, sizeof(res.error), "USB write error at PWG line %u", y);
              free(gray_row); free(enc_row);
              return false;
            }
            x = width;
          } else if (code < 128) {
            int px = rd.read_byte();
            if (px < 0) {
              if (!emit_white_run_pwg(wr, width - x)) {
                snprintf(res.error, sizeof(res.error), "USB write error at PWG line %u", y);
                free(gray_row); free(enc_row);
                return false;
              }
              x = width;
              break;
            }
            uint32_t n = (uint32_t)code + 1u;
            uint32_t take = (x + n > width) ? (width - x) : n;
            uint8_t g = invert_k ? (uint8_t)(255u - (uint8_t)px) : (uint8_t)px;
            if (!wr.write_byte((uint8_t)(take - 1u)) || !wr.write_byte(g)) {
              snprintf(res.error, sizeof(res.error), "USB write error at PWG line %u", y);
              free(gray_row); free(enc_row);
              return false;
            }
            x += take;
          } else {
            uint32_t n = 257u - (uint32_t)code;
            size_t rgot = rd.read_exact(lit, n);
            uint32_t take = (x + n > width) ? (width - x) : n;
            if (rgot < take) memset(lit + rgot, invert_k ? 0x00 : 0xFF, take - rgot);
            if (invert_k) {
              for (uint32_t k = 0; k < take; k++) lit[k] = (uint8_t)(255u - lit[k]);
            }
            bool wok = (take == 1u)
                ? (wr.write_byte(0u) && wr.write_byte(lit[0]))
                : (wr.write_byte((uint8_t)(257u - take)) && wr.write(lit, take));
            if (!wok) {
              snprintf(res.error, sizeof(res.error), "USB write error at PWG line %u", y);
              free(gray_row); free(enc_row);
              return false;
            }
            x += take;
          }
        }
        y += line_count;
      }
    } else {
      if (!gray_row) gray_row = (uint8_t *)malloc(MAX_RASTER_WIDTH);
      if (!enc_row) enc_row = (uint8_t *)malloc(MAX_RASTER_WIDTH + MAX_RASTER_WIDTH / 64 + 64);
      if (!gray_row || !enc_row) {
        free(gray_row); free(enc_row);
        snprintf(res.error, sizeof(res.error), "Out of RAM for PWG row buffers");
        emit_pjl_eoj(wr);
        return false;
      }

      uint32_t unit_bytes = (bpp == 24) ? 3u : 1u;
      uint32_t units_per_line = (bpp == 1) ? (bpl ? bpl : ((width + 7u) / 8u)) : width;
      uint8_t px_chunk[128 * 3];

      while (y < height) {
        if ((++yield_ctr & 0x1Fu) == 0) taskYIELD();

        if (cancel_flag && *cancel_flag) {
          snprintf(res.error, sizeof(res.error), "Job canceled");
          free(gray_row); free(enc_row);
          return false;
        }

        int rep_i = rd.read_byte();
        if (rep_i < 0) {
          pad_white_lines_pwg(wr, width, height - y);
          break;
        }

        uint32_t line_count = (uint32_t)rep_i + 1u;
        if (y + line_count > height) line_count = height - y;

        uint32_t u = 0;
        uint32_t x = 0;
        while (u < units_per_line) {
          int code = rd.read_byte();
          if (code < 0) {
            if (x < width) memset(gray_row + x, 0xFF, width - x);
            break;
          }
          if (code < 128) {
            uint32_t n = (uint32_t)code + 1u;
            uint8_t px[3] = {255, 255, 255};
            if (rd.read_exact(px, unit_bytes) != unit_bytes) {
              if (x < width) memset(gray_row + x, 0xFF, width - x);
              break;
            }
            if (bpp == 1) {
              for (uint32_t k = 0; k < n && u < units_per_line; k++, u++) {
                uint8_t b = px[0];
                for (int bit = 7; bit >= 0 && x < width; bit--) {
                  bool on = ((b >> bit) & 1) != 0;
                  gray_row[x++] = invert_k ? (on ? 0x00 : 0xFF) : (on ? 0xFF : 0x00);
                }
              }
            } else {
              uint8_t g = rgb_to_sgray(px[0], px[1], px[2]);
              uint32_t fill = (x + n > width) ? (width - x) : n;
              memset(gray_row + x, g, fill);
              x += fill;
              u += n;
            }
          } else {
            uint32_t n = 257u - (uint32_t)code;
            size_t need = (size_t)n * unit_bytes;
            size_t rgot = rd.read_exact(px_chunk, need);
            for (uint32_t k = 0; k < n; k++) {
              size_t off = (size_t)k * unit_bytes;
              if (off + unit_bytes > rgot) {
                if (x < width) memset(gray_row + x, 0xFF, width - x);
                u = units_per_line;
                break;
              }
              if (u < units_per_line) {
                u++;
                if (bpp == 1) {
                  uint8_t b = px_chunk[off];
                  for (int bit = 7; bit >= 0 && x < width; bit--) {
                    bool on = ((b >> bit) & 1) != 0;
                    gray_row[x++] = invert_k ? (on ? 0x00 : 0xFF) : (on ? 0xFF : 0x00);
                  }
                } else if (x < width) {
                  const uint8_t *px = px_chunk + off;
                  gray_row[x++] = rgb_to_sgray(px[0], px[1], px[2]);
                }
              }
            }
          }
        }
        if (x < width) memset(gray_row + x, 0xFF, width - x);

        size_t elen = pwg_encode_gray8_row(gray_row, width, enc_row);
        if (!wr.write_byte((uint8_t)(line_count - 1u)) || !wr.write(enc_row, elen)) {
          snprintf(res.error, sizeof(res.error), "USB write error at PWG line %u", y);
          free(gray_row); free(enc_row);
          return false;
        }
        y += line_count;
      }
    }

    pages++;
    wr.flush();
    if (progress_fn) progress_fn(progress_ctx, pages, wr.total_written);
  }

  free(gray_row);
  free(enc_row);

  if (!emit_pjl_eoj(wr)) {
    snprintf(res.error, sizeof(res.error), "USB write failed at PJL EOJ");
    return false;
  }

  res.pages = pages;
  res.ok = (pages > 0);
  if (!res.ok) snprintf(res.error, sizeof(res.error), "Empty PWG document (0 pages)");
  return res.ok;
}

RasterConvertResult raster_stream_to_usb(
    int usb_ch,
    RasterReadFn read_fn,
    void *read_ctx,
    volatile bool *cancel_flag,
    RasterProgressFn progress_fn,
    void *progress_ctx,
    bool dry_run) {
  RasterConvertResult res = {};

  // Use 64 KB PSRAM RX buffer on N16R8/N8R8 boards for faster iPhone 600-DPI bursts
  bool use_psram = psramFound() && ESP.getFreePsram() >= 131072u;
  size_t in_cap = use_psram ? 65536u : 4096u;
  uint8_t *in_buf = (uint8_t *)(use_psram ? ps_malloc(in_cap) : malloc(in_cap));
  uint8_t *out_buf = (uint8_t *)malloc(8192);
  uint8_t *hdr_a = (uint8_t *)malloc(1796);
  uint8_t *hdr_b = nullptr;

  if (!in_buf || !out_buf || !hdr_a) {
    free(in_buf); free(out_buf); free(hdr_a);
    snprintf(res.error, sizeof(res.error), "Out of RAM allocating raster buffers");
    return res;
  }

  PsramUsbRing *ring = PsramUsbRing::start(usb_ch, cancel_flag, dry_run);
  if (!ring && !dry_run) {
    usb_ipp_stream_begin(usb_ch);
  }

  StreamReader rd = { read_fn, read_ctx, in_buf, in_cap, 0, 0, 0, false, false };
  UsbBufWriter wr = { usb_ch, out_buf, 8192, 0, 0, 0, false, false, dry_run, cancel_flag, ring };

  uint8_t magic[4] = {};
  size_t mgot = rd.read_exact(magic, 4);
  if (mgot < 4) {
    snprintf(res.error, sizeof(res.error), "Empty document body (%u B)", (unsigned)mgot);
  } else if (memcmp(magic, "UNIR", 4) == 0) {
    convert_urf_stream(rd, wr, hdr_a, cancel_flag, progress_fn, progress_ctx, res);
  } else if (memcmp(magic, "RaS2", 4) == 0) {
    hdr_b = (uint8_t *)malloc(1796);
    if (!hdr_b) {
      snprintf(res.error, sizeof(res.error), "Out of RAM allocating PWG out header");
    } else {
      convert_pwg_stream(rd, wr, hdr_a, hdr_b, cancel_flag, progress_fn, progress_ctx, res);
    }
  } else if (magic[0] == 0x1B && magic[1] == '%' && magic[2] == '-') {
    // Raw PJL passthrough
    log_printf(TAG, "Raw PJL passthrough stream");
    bool ok = wr.write(magic, 4);
    while (ok) {
      if (cancel_flag && *cancel_flag) {
        ok = false;
        snprintf(res.error, sizeof(res.error), "Job canceled");
        break;
      }
      if (rd.pos < rd.len) {
        ok = wr.write(rd.buf + rd.pos, rd.len - rd.pos);
        rd.pos = rd.len;
      } else {
        if (!rd.fill()) break;
      }
      taskYIELD();
    }
    if (ok && wr.flush()) {
      res.ok = true;
      res.pages = 1;
    } else if (!res.error[0]) {
      snprintf(res.error, sizeof(res.error), "USB write failed during raw passthrough");
    }
  } else {
    snprintf(res.error, sizeof(res.error),
             "Unsupported format magic %02X %02X %02X %02X",
             magic[0], magic[1], magic[2], magic[3]);
    log_printf(TAG, "%s", res.error);
  }

  bool is_canceled = (cancel_flag && *cancel_flag) || wr.canceled;
  res.input_bytes = rd.total_read;

  if (ring) {
    if (!is_canceled) wr.flush();
    uint32_t drained_bytes = 0;
    uint32_t crc_out = 0;
    bool ring_canceled = false;
    bool usb_ok = ring->finish_and_destroy(is_canceled, drained_bytes, crc_out, ring_canceled);
    res.usb_bytes = drained_bytes;
    res.crc32 = crc_out;
    if (ring_canceled) is_canceled = true;
    if (!usb_ok && res.ok && !is_canceled) {
      res.ok = false;
      snprintf(res.error, sizeof(res.error), "USB write failed while draining PSRAM ring");
    }
  } else {
    if (!is_canceled) wr.flush();
    if (!dry_run) {
      if (is_canceled) {
        usb_ipp_stream_abort(usb_ch);
      } else {
        UsbStreamStatus fs = usb_ipp_stream_flush(usb_ch, cancel_flag);
        if (fs == USB_STREAM_CANCELED) is_canceled = true;
        else if (fs != USB_STREAM_OK && res.ok) {
          res.ok = false;
          snprintf(res.error, sizeof(res.error), "USB flush failed");
        }
      }
    }
    res.usb_bytes = wr.total_written;
    res.crc32 = wr.crc32;
  }

  res.canceled = is_canceled;
  if (is_canceled) {
    res.ok = false;
    if (!res.error[0]) snprintf(res.error, sizeof(res.error), "Job canceled");
    // HP M15a safe cancel recovery: flush internal printer USB buffer & terminate mid-page cleanly
    // so HP M15a never stays stuck blinking waiting for remaining scanlines!
    if (!dry_run && usb_ch >= 0 && usb_ipp_has_ipp_channels()) {
      log_printf(TAG, "Job canceled -> HP M15a safe recovery (USB SOFT_RESET + @PJL EOJ/RESET)");
      usb_ipp_soft_reset();
      vTaskDelay(pdMS_TO_TICKS(60));
      static const char PJL_ABORT[] = "\x1b%-12345X@PJL EOJ\r\n@PJL RESET\r\n\x1b%-12345X";
      usb_ipp_write(usb_ch, (const uint8_t *)PJL_ABORT, sizeof(PJL_ABORT) - 1, 2000);
    }
  }

  free(in_buf);
  free(out_buf);
  free(hdr_a);
  free(hdr_b);
  return res;
}

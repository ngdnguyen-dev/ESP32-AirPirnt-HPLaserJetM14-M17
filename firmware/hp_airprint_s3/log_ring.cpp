#include "log_ring.h"
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static constexpr size_t LOG_RING_SIZE = 12288;

static char s_ring[LOG_RING_SIZE];
static size_t s_head = 0;
static size_t s_used = 0;
static SemaphoreHandle_t s_log_mtx = nullptr;

void log_ring_init() {
  if (!s_log_mtx) {
    s_log_mtx = xSemaphoreCreateMutex();
  }
}

static void ring_append(const char *data, size_t len) {
  for (size_t i = 0; i < len; i++) {
    s_ring[s_head] = data[i];
    s_head = (s_head + 1) % LOG_RING_SIZE;
    if (s_used < LOG_RING_SIZE) {
      s_used++;
    }
  }
}

void log_printf(const char *tag, const char *fmt, ...) {
  char msg[384];
  va_list ap;
  va_start(ap, fmt);
  int mlen = vsnprintf(msg, sizeof(msg), fmt, ap);
  va_end(ap);
  if (mlen < 0) return;

  char line[440];
  unsigned long ms = millis();
  time_t now_t = time(nullptr);
  int llen;
  if (now_t >= 1700000000L) {
    struct tm tm_now;
    localtime_r(&now_t, &tm_now);
    llen = snprintf(line, sizeof(line), "[%02d:%02d:%02d][%s] %s\n",
                    tm_now.tm_hour, tm_now.tm_min, tm_now.tm_sec,
                    tag ? tag : "SYS", msg);
  } else {
    llen = snprintf(line, sizeof(line), "[%lu.%03lu][%s] %s\n",
                    ms / 1000UL, ms % 1000UL, tag ? tag : "SYS", msg);
  }
  if (llen <= 0) return;
  if ((size_t)llen >= sizeof(line)) llen = sizeof(line) - 1;

  Serial.write((const uint8_t *)line, llen);

  if (s_log_mtx && xSemaphoreTake(s_log_mtx, pdMS_TO_TICKS(50)) == pdTRUE) {
    ring_append(line, (size_t)llen);
    xSemaphoreGive(s_log_mtx);
  }
}

String log_ring_dump() {
  String out;
  if (!s_log_mtx) return out;
  if (xSemaphoreTake(s_log_mtx, pdMS_TO_TICKS(200)) == pdTRUE) {
    out.reserve(s_used + 1);
    size_t start = (s_head + LOG_RING_SIZE - s_used) % LOG_RING_SIZE;
    for (size_t i = 0; i < s_used; i++) {
      out += s_ring[(start + i) % LOG_RING_SIZE];
    }
    xSemaphoreGive(s_log_mtx);
  }
  return out;
}

void log_ring_clear() {
  if (s_log_mtx && xSemaphoreTake(s_log_mtx, pdMS_TO_TICKS(200)) == pdTRUE) {
    s_head = 0;
    s_used = 0;
    xSemaphoreGive(s_log_mtx);
  }
}

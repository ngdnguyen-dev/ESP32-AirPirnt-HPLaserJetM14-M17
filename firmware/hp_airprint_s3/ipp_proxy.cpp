#include "ipp_proxy.h"
#include "usb_ipp.h"
#include "ipp_probe.h"
#include "urf_to_pwg.h"
#include "config_store.h"
#include "rgb_led.h"
#include "log_ring.h"

#include <WiFi.h>
#include <time.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <errno.h>
#include <lwip/sockets.h>
#include <lwip/netdb.h>
#include <sys/select.h>
#include <arpa/inet.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/semphr.h>

static const char *TAG = "AIRPRINT";

// Event-driven select() multiplexer keeps up to 8 concurrent iOS/macOS/Android
// keep-alive connections inside ONE task (leaving >=6 lwIP sockets free for
// Web UI, mDNS, and GitHub OTA within CONFIG_LWIP_MAX_SOCKETS=16) and hands off
// streaming Print-Job/Send-Document sockets to a dedicated print worker task.
static constexpr int MAX_CLIENTS = 8;
static constexpr int MAX_PRINT_WORKERS = 2;
static constexpr size_t IPP_RESP_BUF_SIZE = 16384;
static constexpr size_t PRINT_RESP_BUF_SIZE = 1024;
static constexpr size_t SRV_STACK_SIZE = 8192;
static constexpr size_t PRINT_STACK_SIZE = 8192;
static constexpr uint32_t CLIENT_IDLE_TIMEOUT_MS = 3000;
static constexpr uint32_t PENDING_JOB_TIMEOUT_S = 60;

// Internal richer job record
struct IppJobRecord {
  uint32_t id;
  char name[64];
  char user[32];
  char state_str[16];     // "pending", "processing", "completed", "aborted", "canceled"
  int ipp_state;          // 3=pending, 5=processing, 7=canceled, 8=aborted, 9=completed
  char reason[48];
  uint32_t bytes;
  uint32_t pages;
  uint32_t created_s;
  uint32_t processing_s;
  uint32_t completed_s;
  uint32_t created_epoch;
  uint32_t completed_epoch;
  volatile bool cancel_req;
};

static uint16_t s_port = 631;
static char s_printer_name[64] = "HP LaserJet M15a";
static volatile bool s_dry_run = false;
static SemaphoreHandle_t s_stats_mtx = nullptr;
static SemaphoreHandle_t s_print_sem = nullptr;
static uint8_t *s_shared_resp = nullptr;
static ProxyStats s_stats = {};
static IppJobRecord s_jobs[PROXY_MAX_JOBS];
static size_t s_job_count = 0;
static uint32_t s_next_job_id = 1;

static uint32_t uptime_s() {
  return (uint32_t)(millis() / 1000UL);
}

static uint32_t current_epoch_s() {
  time_t t = time(nullptr);
  return (t >= 1700000000L) ? (uint32_t)t : 0u;
}

void ipp_proxy_set_dry_run(bool on) {
  s_dry_run = on;
  log_printf(TAG, "Dry-run mode (no paper/toner sink): %s", on ? "ENABLED" : "DISABLED");
}

bool ipp_proxy_get_dry_run() {
  return s_dry_run;
}

static String current_ip_str() {
  if (WiFi.status() == WL_CONNECTED) return WiFi.localIP().toString();
  return WiFi.softAPIP().toString();
}

static uint32_t job_create(const char *name, const char *user, bool start_processing) {
  uint32_t id = 0;
  if (s_stats_mtx && xSemaphoreTake(s_stats_mtx, pdMS_TO_TICKS(200)) == pdTRUE) {
    id = s_next_job_id++;
    if (s_job_count < PROXY_MAX_JOBS) {
      for (size_t i = s_job_count; i > 0; i--) s_jobs[i] = s_jobs[i - 1];
      s_job_count++;
    } else {
      for (size_t i = PROXY_MAX_JOBS - 1; i > 0; i--) s_jobs[i] = s_jobs[i - 1];
    }
    IppJobRecord &j = s_jobs[0];
    memset(&j, 0, sizeof(j));
    j.id = id;
    strlcpy(j.name, (name && name[0]) ? name : "AirPrint Job", sizeof(j.name));
    strlcpy(j.user, (user && user[0]) ? user : "AirPrint", sizeof(j.user));
    j.created_s = uptime_s();
    j.created_epoch = current_epoch_s();
    if (start_processing) {
      j.processing_s = j.created_s;
      strlcpy(j.state_str, "processing", sizeof(j.state_str));
      j.ipp_state = 5;
      strlcpy(j.reason, "job-printing", sizeof(j.reason));
      s_stats.active_job_id = id;
    } else {
      strlcpy(j.state_str, "pending", sizeof(j.state_str));
      j.ipp_state = 3;
      strlcpy(j.reason, "job-incoming", sizeof(j.reason));
    }
    xSemaphoreGive(s_stats_mtx);
  }
  return id;
}

static IppJobRecord *find_job_locked(uint32_t id) {
  for (size_t i = 0; i < s_job_count; i++) {
    if (s_jobs[i].id == id) return &s_jobs[i];
  }
  return nullptr;
}

static void job_set_processing(uint32_t id) {
  if (!s_stats_mtx || xSemaphoreTake(s_stats_mtx, pdMS_TO_TICKS(200)) != pdTRUE) return;
  if (IppJobRecord *j = find_job_locked(id)) {
    strlcpy(j->state_str, "processing", sizeof(j->state_str));
    j->ipp_state = 5;
    strlcpy(j->reason, "job-printing", sizeof(j->reason));
    if (j->processing_s == 0) j->processing_s = uptime_s();
    s_stats.active_job_id = id;
  }
  xSemaphoreGive(s_stats_mtx);
}

static void expire_stale_pending_jobs() {
  if (!s_stats_mtx || xSemaphoreTake(s_stats_mtx, pdMS_TO_TICKS(20)) != pdTRUE) return;
  uint32_t now_s = uptime_s();
  uint32_t expired_ids[PROXY_MAX_JOBS];
  size_t expired_cnt = 0;
  for (size_t i = 0; i < s_job_count; i++) {
    if (s_jobs[i].ipp_state == 3 && (now_s - s_jobs[i].created_s) >= PENDING_JOB_TIMEOUT_S) {
      s_jobs[i].ipp_state = 8;
      strlcpy(s_jobs[i].state_str, "aborted", sizeof(s_jobs[i].state_str));
      strlcpy(s_jobs[i].reason, "aborted-by-system", sizeof(s_jobs[i].reason));
      s_jobs[i].completed_s = now_s;
      if (expired_cnt < PROXY_MAX_JOBS) expired_ids[expired_cnt++] = s_jobs[i].id;
    }
  }
  xSemaphoreGive(s_stats_mtx);
  for (size_t i = 0; i < expired_cnt; i++) {
    log_printf(TAG, "Job #%u expired (pending > %us without Send-Document)",
               expired_ids[i], (unsigned)PENDING_JOB_TIMEOUT_S);
  }
}

static void job_update_progress(uint32_t id, uint32_t pages, uint32_t bytes) {
  if (!s_stats_mtx || xSemaphoreTake(s_stats_mtx, pdMS_TO_TICKS(100)) != pdTRUE) return;
  if (IppJobRecord *j = find_job_locked(id)) {
    j->pages = pages;
    j->bytes = bytes;
  }
  xSemaphoreGive(s_stats_mtx);
}

static void job_finish(uint32_t id, int ipp_state, const char *state_str,
                       const char *reason, uint32_t pages, uint32_t bytes, bool dry_run = false) {
  if (!s_stats_mtx || xSemaphoreTake(s_stats_mtx, pdMS_TO_TICKS(200)) != pdTRUE) return;
  if (IppJobRecord *j = find_job_locked(id)) {
    j->ipp_state = ipp_state;
    strlcpy(j->state_str, state_str, sizeof(j->state_str));
    strlcpy(j->reason, reason ? reason : "none", sizeof(j->reason));
    j->pages = pages;
    j->bytes = bytes;
    j->completed_s = uptime_s();
    j->completed_epoch = current_epoch_s();
  }
  if (s_stats.active_job_id == id) s_stats.active_job_id = 0;
  if (!dry_run) s_stats.bytes_sent_to_printer += bytes;
  xSemaphoreGive(s_stats_mtx);
  if (!dry_run && ipp_state == 9 && pages > 0) {
    ipp_toner_on_pages_printed(pages);
  }
}

static bool job_request_cancel(uint32_t id) {
  bool found = false;
  if (s_stats_mtx && xSemaphoreTake(s_stats_mtx, pdMS_TO_TICKS(200)) == pdTRUE) {
    if (IppJobRecord *j = find_job_locked(id)) {
      found = true;
      j->cancel_req = true;
      if (j->ipp_state == 3) {
        j->ipp_state = 7;
        strlcpy(j->state_str, "canceled", sizeof(j->state_str));
        strlcpy(j->reason, "job-canceled-by-user", sizeof(j->reason));
        j->completed_s = uptime_s();
      }
    }
    xSemaphoreGive(s_stats_mtx);
  }
  return found;
}

static volatile bool *job_get_cancel_ptr(uint32_t id) {
  volatile bool *ptr = nullptr;
  if (s_stats_mtx && xSemaphoreTake(s_stats_mtx, pdMS_TO_TICKS(200)) == pdTRUE) {
    if (IppJobRecord *j = find_job_locked(id)) ptr = &j->cancel_req;
    xSemaphoreGive(s_stats_mtx);
  }
  return ptr;
}

void ipp_proxy_record_job(const char *name, const char *user, bool ok, uint32_t bytes, uint32_t pages) {
  uint32_t id = job_create(name, user, true);
  if (s_stats_mtx && xSemaphoreTake(s_stats_mtx, pdMS_TO_TICKS(200)) == pdTRUE) {
    s_stats.print_requests++;
    xSemaphoreGive(s_stats_mtx);
  }
  job_finish(id, ok ? 9 : 8, ok ? "completed" : "aborted",
             ok ? "job-completed-successfully" : "aborted-by-system", pages, bytes);
}

void ipp_proxy_get_stats(ProxyStats *out) {
  if (!out) return;
  if (s_stats_mtx && xSemaphoreTake(s_stats_mtx, pdMS_TO_TICKS(100)) == pdTRUE) {
    *out = s_stats;
    xSemaphoreGive(s_stats_mtx);
  } else {
    memset(out, 0, sizeof(*out));
  }
}

size_t ipp_proxy_get_jobs(ProxyJob *out, size_t max_jobs) {
  if (!out || max_jobs == 0) return 0;
  size_t n = 0;
  if (s_stats_mtx && xSemaphoreTake(s_stats_mtx, pdMS_TO_TICKS(100)) == pdTRUE) {
    n = s_job_count < max_jobs ? s_job_count : max_jobs;
    for (size_t i = 0; i < n; i++) {
      out[i].id = s_jobs[i].id;
      strlcpy(out[i].name, s_jobs[i].name, sizeof(out[i].name));
      strlcpy(out[i].user, s_jobs[i].user, sizeof(out[i].user));
      strlcpy(out[i].state, s_jobs[i].state_str, sizeof(out[i].state));
      strlcpy(out[i].reason, s_jobs[i].reason, sizeof(out[i].reason));
      out[i].bytes = s_jobs[i].bytes;
      out[i].pages = s_jobs[i].pages;
      out[i].time = s_jobs[i].created_epoch;
    }
    xSemaphoreGive(s_stats_mtx);
  }
  return n;
}

// =========================================================================
// Socket + HTTP/1.1 Reader (supports Content-Length & Transfer-Encoding: chunked)
// =========================================================================

static bool sock_write_all(int fd, const uint8_t *data, size_t len) {
  // Send in 1460-byte TCP MSS pieces to avoid lwIP single-large-send failures
  size_t off = 0;
  while (off < len) {
    size_t piece = len - off;
    if (piece > 1460) piece = 1460;
    int w = send(fd, data + off, piece, 0);
    if (w <= 0) {
      if (w < 0 && errno == EINTR) continue;
      return false;
    }
    off += (size_t)w;
  }
  return true;
}

struct SockReader {
  int fd;
  uint8_t buf[512];
  size_t pos;
  size_t len;

  void init(int s) { fd = s; pos = 0; len = 0; }

  int fill() {
    pos = 0;
    len = 0;
    while (true) {
      int r = recv(fd, buf, sizeof(buf), 0);
      if (r < 0 && errno == EINTR) continue;
      if (r <= 0) return r;
      len = (size_t)r;
      return r;
    }
  }

  int read_byte() {
    if (pos < len) return buf[pos++];
    int r = fill();
    if (r <= 0) return -1;
    return buf[pos++];
  }

  int read_raw(uint8_t *dst, size_t n) {
    if (pos < len) {
      size_t avail = len - pos;
      size_t take = n < avail ? n : avail;
      memcpy(dst, buf + pos, take);
      pos += take;
      return (int)take;
    }
    while (true) {
      int r = recv(fd, dst, n, 0);
      if (r < 0 && errno == EINTR) continue;
      return r;
    }
  }

  // Returns line length (>=0) without trailing \r\n, or -1 on EOF/error.
  int read_line(char *out, size_t cap) {
    size_t p = 0;
    while (p + 1 < cap) {
      int c = read_byte();
      if (c < 0) return -1;
      if (c == '\n') {
        if (p > 0 && out[p - 1] == '\r') p--;
        out[p] = '\0';
        return (int)p;
      }
      out[p++] = (char)c;
    }
    out[p] = '\0';
    return (int)p;
  }
};

struct HttpBodyReader {
  SockReader *sr;
  bool chunked;
  bool done;
  bool err;
  int64_t remaining; // for Content-Length OR current chunk remaining

  void init(SockReader *s, bool is_chunked, int64_t content_length) {
    sr = s;
    chunked = is_chunked;
    done = false;
    err = false;
    if (chunked) {
      remaining = 0;
    } else {
      remaining = content_length < 0 ? 0 : content_length;
      if (remaining == 0) done = true;
    }
  }

  int read(uint8_t *dst, size_t max_len) {
    if (done) return 0;
    if (err) return -1;

    if (!chunked) {
      if (remaining <= 0) {
        done = true;
        return 0;
      }
      size_t want = (int64_t)max_len > remaining ? (size_t)remaining : max_len;
      int r = sr->read_raw(dst, want);
      if (r <= 0) {
        err = true;
        return -1;
      }
      remaining -= r;
      if (remaining <= 0) done = true;
      return r;
    }

    // Chunked transfer decoding
    while (remaining == 0) {
      char line[64];
      int ll = sr->read_line(line, sizeof(line));
      if (ll < 0) {
        err = true;
        return -1;
      }
      char *semi = strchr(line, ';');
      if (semi) *semi = '\0';
      char *endp = nullptr;
      unsigned long csz = strtoul(line, &endp, 16);
      if (endp == line) {
        err = true;
        return -1;
      }
      if (csz == 0) {
        // Consume optional trailers until blank line
        while (true) {
          int tl = sr->read_line(line, sizeof(line));
          if (tl <= 0) break;
        }
        done = true;
        return 0;
      }
      remaining = (int64_t)csz;
    }

    size_t want = (int64_t)max_len > remaining ? (size_t)remaining : max_len;
    int r = sr->read_raw(dst, want);
    if (r <= 0) {
      err = true;
      return -1;
    }
    remaining -= r;
    if (remaining == 0) {
      // Consume trailing CRLF after chunk payload
      char crlf[4];
      sr->read_line(crlf, sizeof(crlf));
    }
    return r;
  }

  bool read_exact(uint8_t *dst, size_t n) {
    size_t got = 0;
    while (got < n) {
      int r = read(dst + got, n - got);
      if (r <= 0) return false;
      got += (size_t)r;
    }
    return true;
  }

  void drain(size_t max_drain = 65536) {
    uint8_t tmp[512];
    size_t drained = 0;
    while (!done && !err && drained < max_drain) {
      int r = read(tmp, sizeof(tmp));
      if (r <= 0) break;
      drained += (size_t)r;
    }
  }
};

static int body_read_cb(void *ctx, uint8_t *buf, size_t max_len) {
  return ((HttpBodyReader *)ctx)->read(buf, max_len);
}

// =========================================================================
// IPP 2.0 Request Parser & Response Encoder
// =========================================================================

static constexpr size_t MAX_REQ_ATTRS = 64;

struct IppRequest {
  uint8_t ver_maj;
  uint8_t ver_min;
  uint16_t op_id;
  uint32_t req_id;
  uint32_t job_id;
  char job_name[64];
  char user_name[32];
  char doc_format[64];
  char which_jobs[24];
  bool last_document;
  bool want_all_attrs;
  size_t req_attr_count;
  uint64_t req_matched_mask;
  char req_attrs[MAX_REQ_ATTRS][48];
};

static bool req_wants_attr(IppRequest &req, const char *name) {
  if (req.want_all_attrs || req.req_attr_count == 0) return true;
  for (size_t i = 0; i < req.req_attr_count; i++) {
    if (strcmp(req.req_attrs[i], name) == 0) {
      if (i < 64) req.req_matched_mask |= (1ULL << i);
      return true;
    }
  }
  return false;
}

static bool parse_ipp_request(HttpBodyReader &br, IppRequest &req) {
  memset(&req, 0, sizeof(req));
  req.last_document = true;
  strlcpy(req.which_jobs, "not-completed", sizeof(req.which_jobs));

  uint8_t hdr[8];
  if (!br.read_exact(hdr, 8)) return false;
  req.ver_maj = hdr[0];
  req.ver_min = hdr[1];
  req.op_id = ((uint16_t)hdr[2] << 8) | hdr[3];
  req.req_id = ((uint32_t)hdr[4] << 24) | ((uint32_t)hdr[5] << 16) |
               ((uint32_t)hdr[6] << 8) | hdr[7];

  char cur_name[64] = "";
  uint8_t val_buf[256];

  while (true) {
    uint8_t tag = 0;
    if (!br.read_exact(&tag, 1)) return false;
    if (tag == 0x03) {
      // End of attributes — document stream (if any) starts at the very next byte!
      return true;
    }
    if (tag < 0x10) {
      cur_name[0] = '\0';
      continue;
    }

    uint8_t lb[2];
    if (!br.read_exact(lb, 2)) return false;
    uint16_t nlen = ((uint16_t)lb[0] << 8) | lb[1];
    if (nlen > 0) {
      size_t keep = nlen < sizeof(cur_name) - 1 ? nlen : sizeof(cur_name) - 1;
      if (keep > 0 && !br.read_exact((uint8_t *)cur_name, keep)) return false;
      cur_name[keep] = '\0';
      size_t skip = nlen - keep;
      while (skip > 0) {
        size_t chunk = skip < sizeof(val_buf) ? skip : sizeof(val_buf);
        if (!br.read_exact(val_buf, chunk)) return false;
        skip -= chunk;
      }
    }

    if (!br.read_exact(lb, 2)) return false;
    uint16_t vlen = ((uint16_t)lb[0] << 8) | lb[1];
    size_t vkeep = vlen < sizeof(val_buf) - 1 ? vlen : sizeof(val_buf) - 1;
    if (vkeep > 0 && !br.read_exact(val_buf, vkeep)) return false;
    val_buf[vkeep] = '\0';
    size_t vskip = vlen - vkeep;
    while (vskip > 0) {
      uint8_t trash[64];
      size_t chunk = vskip < sizeof(trash) ? vskip : sizeof(trash);
      if (!br.read_exact(trash, chunk)) return false;
      vskip -= chunk;
    }

    if (strcmp(cur_name, "job-name") == 0 && vkeep > 0) {
      strlcpy(req.job_name, (const char *)val_buf, sizeof(req.job_name));
    } else if (strcmp(cur_name, "requesting-user-name") == 0 && vkeep > 0) {
      strlcpy(req.user_name, (const char *)val_buf, sizeof(req.user_name));
    } else if (strcmp(cur_name, "document-format") == 0 && vkeep > 0) {
      strlcpy(req.doc_format, (const char *)val_buf, sizeof(req.doc_format));
    } else if (strcmp(cur_name, "which-jobs") == 0 && vkeep > 0) {
      strlcpy(req.which_jobs, (const char *)val_buf, sizeof(req.which_jobs));
    } else if (strcmp(cur_name, "job-id") == 0 && tag == 0x21 && vlen == 4) {
      req.job_id = ((uint32_t)val_buf[0] << 24) | ((uint32_t)val_buf[1] << 16) |
                   ((uint32_t)val_buf[2] << 8) | val_buf[3];
    } else if (strcmp(cur_name, "job-uri") == 0 && req.job_id == 0 && vkeep > 0) {
      const char *slash = strrchr((const char *)val_buf, '/');
      if (slash && slash[1]) req.job_id = (uint32_t)strtoul(slash + 1, nullptr, 10);
    } else if (strcmp(cur_name, "last-document") == 0 && tag == 0x22 && vlen == 1) {
      req.last_document = (val_buf[0] != 0);
    } else if (strcmp(cur_name, "requested-attributes") == 0 && vkeep > 0) {
      const char *a = (const char *)val_buf;
      if (strcmp(a, "all") == 0 || strcmp(a, "printer-description") == 0 || strcmp(a, "job-template") == 0) {
        req.want_all_attrs = true;
      } else if (req.req_attr_count < MAX_REQ_ATTRS) {
        strlcpy(req.req_attrs[req.req_attr_count++], a, sizeof(req.req_attrs[0]));
      } else {
        req.want_all_attrs = true;
      }
    }
  }
}

struct IppResp {
  uint8_t *buf;
  size_t cap;
  size_t len;

  void init(uint8_t *storage, size_t capacity) {
    buf = storage;
    cap = capacity;
    len = 0;
  }

  inline void u8(uint8_t v) { if (len < cap) buf[len++] = v; }
  inline void u16(uint16_t v) { u8((uint8_t)(v >> 8)); u8((uint8_t)(v & 0xFF)); }
  inline void u32(uint32_t v) {
    u8((uint8_t)(v >> 24)); u8((uint8_t)(v >> 16));
    u8((uint8_t)(v >> 8)); u8((uint8_t)(v & 0xFF));
  }
  inline void bytes(const void *p, size_t n) {
    if (len + n <= cap) {
      memcpy(buf + len, p, n);
      len += n;
    }
  }

  void begin(uint8_t maj, uint8_t min, uint16_t status, uint32_t req_id, const char *status_msg = nullptr) {
    len = 0;
    u8(maj ? maj : 2);
    u8(maj ? min : 0);
    u16(status);
    u32(req_id);
    u8(0x01); // operation-attributes-tag
    str(0x47, "attributes-charset", "utf-8");
    str(0x48, "attributes-natural-language", "en");
    if (status_msg && status_msg[0]) {
      str(0x41, "status-message", status_msg);
    }
  }

  void group(uint8_t tag) { u8(tag); }

  void attr_head(uint8_t tag, const char *name, uint16_t vlen) {
    u8(tag);
    uint16_t nlen = name ? (uint16_t)strlen(name) : 0;
    u16(nlen);
    if (nlen) bytes(name, nlen);
    u16(vlen);
  }

  void str(uint8_t tag, const char *name, const char *val) {
    uint16_t vlen = val ? (uint16_t)strlen(val) : 0;
    attr_head(tag, name, vlen);
    if (vlen) bytes(val, vlen);
  }

  void i32(uint8_t tag, const char *name, int32_t val) {
    attr_head(tag, name, 4);
    u32((uint32_t)val);
  }

  void boolean(const char *name, bool val) {
    attr_head(0x22, name, 1);
    u8(val ? 1 : 0);
  }

  void range(const char *name, int32_t lo, int32_t hi) {
    attr_head(0x33, name, 8);
    u32((uint32_t)lo);
    u32((uint32_t)hi);
  }

  void resolution(const char *name, uint32_t xdpi, uint32_t ydpi) {
    attr_head(0x32, name, 9);
    u32(xdpi);
    u32(ydpi);
    u8(3); // dots per inch
  }

  void beg_col(const char *name) { attr_head(0x34, name, 0); }
  void end_col() { attr_head(0x37, nullptr, 0); }

  void mem_name(const char *mname) { str(0x4A, nullptr, mname); }
  void mem_i32(uint8_t tag, const char *mname, int32_t val) {
    mem_name(mname);
    i32(tag, nullptr, val);
  }
  void mem_str(uint8_t tag, const char *mname, const char *val) {
    mem_name(mname);
    str(tag, nullptr, val);
  }
  void mem_beg_col(const char *mname) {
    mem_name(mname);
    beg_col(nullptr);
  }

  void unknown(const char *name) {
    attr_head(0x12, name, 0);
  }

  void novalue(const char *name) {
    attr_head(0x13, name, 0);
  }

  // RFC 8010 DateTime (tag 0x31, 11 bytes, UTC+7 Vietnam local time)
  void datetime(const char *name, time_t epoch) {
    if (epoch < 1700000000L) {
      novalue(name);
      return;
    }
    struct tm tm_v;
    localtime_r(&epoch, &tm_v);
    attr_head(0x31, name, 11);
    u16((uint16_t)(tm_v.tm_year + 1900));
    u8((uint8_t)(tm_v.tm_mon + 1));
    u8((uint8_t)tm_v.tm_mday);
    u8((uint8_t)tm_v.tm_hour);
    u8((uint8_t)tm_v.tm_min);
    u8((uint8_t)tm_v.tm_sec);
    u8(0);    // deciseconds
    u8('+');  // UTC offset direction
    u8(7);    // UTC+7 hours
    u8(0);    // minutes
  }

  void add_media_size(const char *attr_name, int32_t x_100mm, int32_t y_100mm) {
    beg_col(attr_name);
    mem_i32(0x21, "x-dimension", x_100mm);
    mem_i32(0x21, "y-dimension", y_100mm);
    end_col();
  }

  void add_media_col(const char *attr_name, const char *pwg_name, int32_t x_100mm, int32_t y_100mm) {
    beg_col(attr_name);
    mem_str(0x44, "media-key", pwg_name);
    mem_beg_col("media-size");
    mem_i32(0x21, "x-dimension", x_100mm);
    mem_i32(0x21, "y-dimension", y_100mm);
    end_col();
    mem_str(0x44, "media-size-name", pwg_name);
    mem_i32(0x21, "media-top-margin", 423);
    mem_i32(0x21, "media-bottom-margin", 423);
    mem_i32(0x21, "media-left-margin", 423);
    mem_i32(0x21, "media-right-margin", 423);
    mem_str(0x44, "media-type", "stationery");
    mem_str(0x44, "media-source", "auto");
    end_col();
  }

  void end() { u8(0x03); }
};

struct PaperEntry {
  const char *pwg;
  int32_t w;
  int32_t h;
};

static constexpr PaperEntry kPapers[] = {
  { "iso_a4_210x297mm",          21000, 29700 },
  { "iso_a5_148x210mm",          14800, 21000 },
  { "iso_a6_105x148mm",          10500, 14800 },
  { "jis_b5_182x257mm",          18200, 25700 },
  { "na_letter_8.5x11in",        21590, 27940 },
  { "na_legal_8.5x14in",         21590, 35560 },
  { "na_executive_7.25x10.5in",  18415, 26670 },
  { "iso_c5_162x229mm",          16200, 22900 },
  { "iso_dl_110x220mm",          11000, 22000 },
  { "na_number-10_4.125x9.5in",  10478, 24130 },
};

static void emit_job_attrs(IppResp &r, const IppJobRecord &j, const String &base_uri) {
  char juri[96];
  snprintf(juri, sizeof(juri), "%s/%u", base_uri.c_str(), j.id);
  int32_t koctets = (int32_t)((j.bytes + 1023u) / 1024u);
  r.group(0x02); // job-attributes-tag
  r.i32(0x21, "job-id", (int32_t)j.id);
  r.str(0x45, "job-uri", juri);
  r.str(0x42, "job-name", j.name);
  r.str(0x42, "job-originating-user-name", j.user);
  r.i32(0x23, "job-state", j.ipp_state);
  r.str(0x44, "job-state-reasons", j.reason[0] ? j.reason : "none");
  r.i32(0x21, "job-impressions-completed", (int32_t)j.pages);
  r.i32(0x21, "job-k-octets", koctets);
  r.i32(0x21, "job-k-octets-processed", koctets);
  r.i32(0x21, "time-at-creation", (int32_t)(j.created_s ? j.created_s : 1));
  if (j.created_epoch >= 1700000000u) {
    r.datetime("date-time-at-creation", (time_t)j.created_epoch);
  }
  if (j.processing_s > 0) {
    r.i32(0x21, "time-at-processing", (int32_t)j.processing_s);
  }
  if (j.completed_s > 0) {
    r.i32(0x21, "time-at-completed", (int32_t)j.completed_s);
    if (j.completed_epoch >= 1700000000u) {
      r.datetime("date-time-at-completed", (time_t)j.completed_epoch);
    }
  }
  r.i32(0x21, "job-printer-up-time", (int32_t)(uptime_s() + 1));
  r.str(0x45, "job-printer-uri", base_uri.c_str());
}

static void build_get_printer_attributes(IppResp &r, IppRequest &req, const String &base_uri, const String &web_host) {
  UsbPrinterInfo *u = (UsbPrinterInfo *)calloc(1, sizeof(UsbPrinterInfo));
  PrinterCaps *c = (PrinterCaps *)calloc(1, sizeof(PrinterCaps));
  if (!u || !c) {
    free(u);
    free(c);
    r.begin(req.ver_maj, req.ver_min, 0x0500, req.req_id, "Out of memory");
    r.end();
    return;
  }
  usb_ipp_get_info(u);
  ipp_caps_get(c);
  ProxyStats ps;
  ipp_proxy_get_stats(&ps);

  // Refresh USB port status over EP0 when idle (fast, zero Bulk IN)
  uint8_t port_st = u->port_status;
  if (u->has_raw_printer && ps.active_job_id == 0) {
    usb_ipp_get_port_status(&port_st);
  }

  bool dry_run = s_dry_run;
  int pstate = 3; // idle
  const char *reason = "none";
  const char *state_msg = dry_run ? "Ready (Dry-Run)" : "Ready";
  if (!u->has_raw_printer && !dry_run) {
    pstate = 5;
    reason = "offline-report";
    state_msg = "Printer not connected";
  } else if (u->has_raw_printer && (port_st & 0x20)) {
    // Surface mid-job paper-out live to iPhone/macOS AirPrint while waiting for paper reload!
    pstate = ps.active_job_id != 0 ? 4 : 5;
    reason = "media-empty-error";
    state_msg = "Out of paper";
  } else if (u->has_raw_printer && !(port_st & 0x08)) {
    pstate = ps.active_job_id != 0 ? 4 : 5;
    reason = "other-error";
    state_msg = "Printer error";
  } else if (ps.active_job_id != 0) {
    pstate = 4; // processing
    reason = "none";
    state_msg = dry_run ? "Printing (Dry-Run)" : "Printing";
  } else if (c->toner_level >= 0 && c->toner_level <= 10) {
    reason = "toner-low-warning";
    state_msg = "Toner low";
  }

  String more_info = "http://" + web_host + "/";
  String icon_uri = "http://" + web_host + "/icon.png";
  String urn_uuid = String("urn:uuid:") + (c->uuid[0] ? c->uuid : "45535033-3253-4300-8000-000000000001");

  const char *pname = s_printer_name[0] ? s_printer_name : "HP LaserJet M15a";
  const char *model = c->make_model[0] ? c->make_model : "HP LaserJet M15a";

  r.begin(req.ver_maj, req.ver_min, 0x0000, req.req_id);
  r.group(0x04); // printer-attributes-tag

#define W(attr_name) req_wants_attr(req, (attr_name))

  if (W("printer-uri-supported")) r.str(0x45, "printer-uri-supported", base_uri.c_str());
  if (W("uri-security-supported")) r.str(0x44, "uri-security-supported", "none");
  if (W("uri-authentication-supported")) r.str(0x44, "uri-authentication-supported", "none");
  if (W("printer-name")) r.str(0x42, "printer-name", pname);
  if (W("printer-info")) r.str(0x41, "printer-info", pname);
  if (W("printer-location")) r.str(0x41, "printer-location", "");
  if (W("printer-geo-location")) r.unknown("printer-geo-location");
  if (W("printer-organization")) r.str(0x41, "printer-organization", "");
  if (W("printer-organizational-unit")) r.str(0x41, "printer-organizational-unit", "");
  if (W("printer-make-and-model")) r.str(0x41, "printer-make-and-model", model);
  if (W("printer-dns-sd-name")) r.str(0x42, "printer-dns-sd-name", pname);
  if (W("printer-uuid")) r.str(0x45, "printer-uuid", urn_uuid.c_str());
  if (W("printer-more-info")) r.str(0x45, "printer-more-info", more_info.c_str());
  if (W("printer-icons")) r.str(0x45, "printer-icons", icon_uri.c_str());
  if (W("printer-supply-info-uri")) r.str(0x45, "printer-supply-info-uri", more_info.c_str());
  if (W("printer-firmware-name")) r.str(0x42, "printer-firmware-name", "hp_airprint_s3");
  if (W("printer-firmware-string-version")) r.str(0x41, "printer-firmware-string-version", FW_VERSION);
  if (W("printer-kind")) r.str(0x44, "printer-kind", "document");
  if (W("printer-get-attributes-supported")) r.str(0x44, "printer-get-attributes-supported", "document-format");
  if (u->ieee1284_id[0] && W("printer-device-id")) {
    r.str(0x41, "printer-device-id", u->ieee1284_id);
  }

  if (W("printer-state")) r.i32(0x23, "printer-state", pstate);
  if (W("printer-state-reasons")) r.str(0x44, "printer-state-reasons", reason);
  if (W("printer-state-message")) r.str(0x41, "printer-state-message", state_msg);
  if (W("printer-state-change-time")) r.i32(0x21, "printer-state-change-time", 1);
  if (W("printer-state-change-date-time")) r.novalue("printer-state-change-date-time");
  if (W("printer-config-change-time")) r.i32(0x21, "printer-config-change-time", 1);
  if (W("printer-config-change-date-time")) r.novalue("printer-config-change-date-time");
  if (W("printer-current-time")) r.datetime("printer-current-time", time(nullptr));
  if (W("printer-is-accepting-jobs")) r.boolean("printer-is-accepting-jobs", u->has_raw_printer || dry_run);
  if (W("queued-job-count")) r.i32(0x21, "queued-job-count", ps.active_job_id ? 1 : 0);
  if (W("printer-up-time")) r.i32(0x21, "printer-up-time", (int32_t)(uptime_s() + 1));
  if (W("pages-per-minute")) r.i32(0x21, "pages-per-minute", 18);

  if (W("ipp-versions-supported")) {
    r.str(0x44, "ipp-versions-supported", "1.1");
    r.str(0x44, nullptr, "2.0");
  }
  if (W("ipp-features-supported")) {
    r.str(0x44, "ipp-features-supported", "airprint-1.4");
    r.str(0x44, nullptr, "ipp-everywhere");
  }

  if (W("operations-supported")) {
    r.i32(0x23, "operations-supported", 0x0002); // Print-Job
    r.i32(0x23, nullptr, 0x0004);                // Validate-Job
    r.i32(0x23, nullptr, 0x0005);                // Create-Job
    r.i32(0x23, nullptr, 0x0006);                // Send-Document
    r.i32(0x23, nullptr, 0x0008);                // Cancel-Job
    r.i32(0x23, nullptr, 0x0009);                // Get-Job-Attributes
    r.i32(0x23, nullptr, 0x000A);                // Get-Jobs
    r.i32(0x23, nullptr, 0x000B);                // Get-Printer-Attributes
    r.i32(0x23, nullptr, 0x0027);                // Cancel-My-Jobs
    r.i32(0x23, nullptr, 0x003B);                // Close-Job
    r.i32(0x23, nullptr, 0x003C);                // Identify-Printer
  }

  if (W("charset-configured")) r.str(0x47, "charset-configured", "utf-8");
  if (W("charset-supported")) {
    r.str(0x47, "charset-supported", "us-ascii");
    r.str(0x47, nullptr, "utf-8");
  }
  if (W("natural-language-configured")) r.str(0x48, "natural-language-configured", "en");
  if (W("generated-natural-language-supported")) r.str(0x48, "generated-natural-language-supported", "en");

  if (W("document-format-default")) r.str(0x49, "document-format-default", "application/octet-stream");
  if (W("document-format-supported")) {
    r.str(0x49, "document-format-supported", "application/octet-stream");
    r.str(0x49, nullptr, "image/pwg-raster");
    r.str(0x49, nullptr, "image/urf");
  }

  if (W("compression-supported")) r.str(0x44, "compression-supported", "none");
  if (W("pdl-override-supported")) r.str(0x44, "pdl-override-supported", "attempted");
  if (W("overrides-supported")) r.str(0x44, "overrides-supported", "document-number");
  if (W("job-ids-supported")) r.boolean("job-ids-supported", true);
  if (W("multiple-document-jobs-supported")) r.boolean("multiple-document-jobs-supported", false);
  if (W("multiple-document-handling-supported")) {
    r.str(0x44, "multiple-document-handling-supported", "separate-documents-uncollated-copies");
  }
  if (W("multiple-operation-time-out")) r.i32(0x21, "multiple-operation-time-out", 60);
  if (W("multiple-operation-time-out-action")) r.str(0x44, "multiple-operation-time-out-action", "abort-job");
  if (W("page-ranges-supported")) r.boolean("page-ranges-supported", false);
  if (W("preferred-attributes-supported")) r.boolean("preferred-attributes-supported", false);
  if (W("which-jobs-supported")) {
    r.str(0x44, "which-jobs-supported", "completed");
    r.str(0x44, nullptr, "not-completed");
    r.str(0x44, nullptr, "all");
  }

  if (W("job-creation-attributes-supported")) {
    r.str(0x44, "job-creation-attributes-supported", "copies");
    r.str(0x44, nullptr, "document-format");
    r.str(0x44, nullptr, "finishings");
    r.str(0x44, nullptr, "ipp-attribute-fidelity");
    r.str(0x44, nullptr, "job-name");
    r.str(0x44, nullptr, "media");
    r.str(0x44, nullptr, "media-col");
    r.str(0x44, nullptr, "orientation-requested");
    r.str(0x44, nullptr, "output-bin");
    r.str(0x44, nullptr, "print-color-mode");
    r.str(0x44, nullptr, "print-content-optimize");
    r.str(0x44, nullptr, "print-quality");
    r.str(0x44, nullptr, "print-rendering-intent");
    r.str(0x44, nullptr, "printer-resolution");
    r.str(0x44, nullptr, "sides");
  }

  if (W("color-supported")) r.boolean("color-supported", false);
  if (W("print-color-mode-default")) r.str(0x44, "print-color-mode-default", "monochrome");
  if (W("print-color-mode-supported")) r.str(0x44, "print-color-mode-supported", "monochrome");
  if (W("output-mode-default")) r.str(0x44, "output-mode-default", "monochrome");
  if (W("output-mode-supported")) r.str(0x44, "output-mode-supported", "monochrome");

  if (W("sides-default")) r.str(0x44, "sides-default", "one-sided");
  if (W("sides-supported")) r.str(0x44, "sides-supported", "one-sided");

  if (W("copies-default")) r.i32(0x21, "copies-default", 1);
  if (W("copies-supported")) r.range("copies-supported", 1, 1); // Matches URF CP1 (client repeats pages)

  if (W("finishings-default")) r.i32(0x23, "finishings-default", 3);
  if (W("finishings-supported")) r.i32(0x23, "finishings-supported", 3);
  if (W("output-bin-default")) r.str(0x44, "output-bin-default", "face-up");
  if (W("output-bin-supported")) r.str(0x44, "output-bin-supported", "face-up");
  if (W("print-content-optimize-default")) r.str(0x44, "print-content-optimize-default", "auto");
  if (W("print-content-optimize-supported")) r.str(0x44, "print-content-optimize-supported", "auto");
  if (W("print-rendering-intent-default")) r.str(0x44, "print-rendering-intent-default", "auto");
  if (W("print-rendering-intent-supported")) r.str(0x44, "print-rendering-intent-supported", "auto");

  if (W("print-quality-default")) r.i32(0x23, "print-quality-default", 4);
  if (W("print-quality-supported")) {
    r.i32(0x23, "print-quality-supported", 3);
    r.i32(0x23, nullptr, 4);
    r.i32(0x23, nullptr, 5);
  }

  if (W("orientation-requested-default")) r.i32(0x23, "orientation-requested-default", 3);
  if (W("orientation-requested-supported")) {
    r.i32(0x23, "orientation-requested-supported", 3);
    r.i32(0x23, nullptr, 4);
  }

  if (W("printer-resolution-default")) r.resolution("printer-resolution-default", 600, 600);
  if (W("printer-resolution-supported")) {
    r.resolution("printer-resolution-supported", 600, 600);
  }

  // Apple AirPrint URF capabilities (strictly locked to 600 DPI; matches mDNS URF & Color=F / Copies=F)
  if (W("urf-supported")) {
    r.str(0x44, "urf-supported", "V1.4");
    r.str(0x44, nullptr, "W8");
    r.str(0x44, nullptr, "CP1");
    r.str(0x44, nullptr, "RS600");
    r.str(0x44, nullptr, "DM1");
    r.str(0x44, nullptr, "PQ3-4-5");
    r.str(0x44, nullptr, "IS1");
    r.str(0x44, nullptr, "MT1");
  }

  // PWG Raster capabilities (Android Default Print Service / Mopria / Windows / Linux -> locked 600 DPI)
  if (W("pwg-raster-document-resolution-supported")) {
    r.resolution("pwg-raster-document-resolution-supported", 600, 600);
  }
  if (W("pwg-raster-document-type-supported")) r.str(0x44, "pwg-raster-document-type-supported", "sgray_8");
  if (W("pwg-raster-document-sheet-back")) r.str(0x44, "pwg-raster-document-sheet-back", "normal");

  // Media sizes & margins (423 = 4.23 mm = 12 pt = 1/6 inch)
  const size_t npapers = sizeof(kPapers) / sizeof(kPapers[0]);
  if (W("media-default")) r.str(0x44, "media-default", kPapers[0].pwg);
  if (W("media-ready")) {
    for (size_t i = 0; i < npapers; i++) {
      r.str(0x44, i == 0 ? "media-ready" : nullptr, kPapers[i].pwg);
    }
  }
  if (W("media-supported")) {
    for (size_t i = 0; i < npapers; i++) {
      r.str(0x44, i == 0 ? "media-supported" : nullptr, kPapers[i].pwg);
    }
  }
  if (W("media-size-supported")) {
    for (size_t i = 0; i < npapers; i++) {
      r.add_media_size(i == 0 ? "media-size-supported" : nullptr, kPapers[i].w, kPapers[i].h);
    }
  }
  if (W("media-type-supported")) r.str(0x44, "media-type-supported", "stationery");
  if (W("media-source-supported")) r.str(0x44, "media-source-supported", "auto");
  if (W("media-top-margin-supported")) r.i32(0x21, "media-top-margin-supported", 423);
  if (W("media-bottom-margin-supported")) r.i32(0x21, "media-bottom-margin-supported", 423);
  if (W("media-left-margin-supported")) r.i32(0x21, "media-left-margin-supported", 423);
  if (W("media-right-margin-supported")) r.i32(0x21, "media-right-margin-supported", 423);

  if (W("media-col-supported")) {
    r.str(0x44, "media-col-supported", "media-bottom-margin");
    r.str(0x44, nullptr, "media-key");
    r.str(0x44, nullptr, "media-left-margin");
    r.str(0x44, nullptr, "media-right-margin");
    r.str(0x44, nullptr, "media-size");
    r.str(0x44, nullptr, "media-size-name");
    r.str(0x44, nullptr, "media-source");
    r.str(0x44, nullptr, "media-top-margin");
    r.str(0x44, nullptr, "media-type");
  }

  if (W("media-col-default")) {
    r.add_media_col("media-col-default", kPapers[0].pwg, kPapers[0].w, kPapers[0].h);
  }
  if (W("media-col-ready")) {
    for (size_t i = 0; i < npapers; i++) {
      r.add_media_col(i == 0 ? "media-col-ready" : nullptr, kPapers[i].pwg, kPapers[i].w, kPapers[i].h);
    }
  }
  if (W("media-col-database")) {
    for (size_t i = 0; i < npapers; i++) {
      r.add_media_col(i == 0 ? "media-col-database" : nullptr, kPapers[i].pwg, kPapers[i].w, kPapers[i].h);
    }
  }

  if (W("printer-input-tray")) {
    r.str(0x30, "printer-input-tray",
          "type=sheetFeedAutoNonRemovableTray;mediafeed=0;mediaxfeed=0;maxcapacity=150;level=-2;status=0;name=AUTO;");
  }
  if (W("printer-output-tray")) {
    r.str(0x30, "printer-output-tray",
          "type=unRemovableBin;maxcapacity=100;remaining=-2;status=0;stackingorder=firstToLast;pagedelivery=faceDown;name=AUTO;");
  }

  if (W("identify-actions-default")) r.str(0x44, "identify-actions-default", "flash");
  if (W("identify-actions-supported")) r.str(0x44, "identify-actions-supported", "flash");

  // Expose live hardware-pagecount-tracked toner level to AirPrint / macOS / Windows!
  if (c->toner_level >= 0) {
    if (W("printer-supply")) {
      char sup[160];
      snprintf(sup, sizeof(sup),
               "index=1;class=supplyThatIsConsumed;type=toner;unit=percent;maxcapacity=100;level=%d;colorantname=black;",
               c->toner_level);
      r.str(0x30, "printer-supply", sup);
    }
    if (W("printer-supply-description")) r.str(0x41, "printer-supply-description", "Black Toner (CF248A)");
    if (W("marker-names")) r.str(0x42, "marker-names", "Black Toner (CF248A)");
    if (W("marker-colors")) r.str(0x42, "marker-colors", "#000000");
    if (W("marker-types")) r.str(0x44, "marker-types", "toner");
    if (W("marker-high-levels")) r.i32(0x21, "marker-high-levels", 100);
    if (W("marker-low-levels")) r.i32(0x21, "marker-low-levels", 10);
    if (W("marker-levels")) r.i32(0x21, "marker-levels", c->toner_level);
  } else {
    if (W("printer-supply")) r.novalue("printer-supply");
    if (W("printer-supply-description")) r.novalue("printer-supply-description");
  }

#undef W

  r.end();
  free(u);
  free(c);
}

struct PrintProgressCtx {
  uint32_t job_id;
};

static void on_print_progress(void *ctx, uint32_t pages_done, uint32_t usb_bytes) {
  PrintProgressCtx *p = (PrintProgressCtx *)ctx;
  job_update_progress(p->job_id, pages_done, usb_bytes);
}

static bool send_http_ipp_response(int fd, const IppResp &resp, bool keep_alive) {
  char hdr[360];
  int hlen = snprintf(hdr, sizeof(hdr),
                      "HTTP/1.1 200 OK\r\n"
                      "Content-Type: application/ipp\r\n"
                      "Content-Length: %u\r\n"
                      "Access-Control-Allow-Origin: *\r\n"
                      "Connection: %s\r\n%s\r\n",
                      (unsigned)resp.len,
                      keep_alive ? "keep-alive" : "close",
                      keep_alive ? "Keep-Alive: timeout=3, max=32\r\n" : "");
  if (!sock_write_all(fd, (const uint8_t *)hdr, (size_t)hlen)) return false;
  return sock_write_all(fd, resp.buf, resp.len);
}

struct ScopedFree {
  void *p;
  ~ScopedFree() { free(p); }
};

static IppRequest *s_shared_req = nullptr;
static SockReader *s_shared_sr = nullptr;

static void format_gpa_summary(const IppRequest &req, char *out, size_t cap) {
  if (req.want_all_attrs || req.req_attr_count == 0) {
    strlcpy(out, "all", cap);
    return;
  }
  int n = snprintf(out, cap, "%u [", (unsigned)req.req_attr_count);
  size_t show = req.req_attr_count < 2 ? req.req_attr_count : 2;
  for (size_t i = 0; i < show && n > 0 && (size_t)n < cap; i++) {
    n += snprintf(out + n, cap - (size_t)n, "%s%s", i ? "," : "", req.req_attrs[i]);
  }
  if (req.req_attr_count > show && n > 0 && (size_t)n < cap) {
    n += snprintf(out + n, cap - (size_t)n, ",...");
  }
  if (n > 0 && (size_t)n < cap) n += snprintf(out + n, cap - (size_t)n, "]");

  // Report any requested attributes our server did not emit (gold for iOS AirPrint debugging)
  size_t miss_cnt = 0;
  for (size_t i = 0; i < req.req_attr_count && i < 64; i++) {
    if ((req.req_matched_mask & (1ULL << i)) == 0) {
      if (miss_cnt == 0 && n > 0 && (size_t)n < cap) {
        n += snprintf(out + n, cap - (size_t)n, " miss=[");
      }
      if (miss_cnt < 4 && n > 0 && (size_t)n < cap) {
        n += snprintf(out + n, cap - (size_t)n, "%s%s", miss_cnt ? "," : "", req.req_attrs[i]);
      }
      miss_cnt++;
    }
  }
  if (miss_cnt > 0 && n > 0 && (size_t)n < cap) {
    if (miss_cnt > 4) {
      n += snprintf(out + n, cap - (size_t)n, ",+%u", (unsigned)(miss_cnt - 4));
    }
    snprintf(out + n, cap - (size_t)n, "]");
  }
}

struct PrintJobTaskArgs {
  int fd;
  char peer_ip[20];
  char base_uri[96];
  uint8_t ver_maj;
  uint8_t ver_min;
  uint16_t op_id;
  uint32_t req_id;
  uint32_t job_id;
  char job_name[64];
  char user_name[32];
  char doc_format[64];
  bool last_document;
  // Exact HTTP body & SockReader state handoff (zero byte loss after IPP tag 0x03!)
  bool chunked;
  bool br_done;
  bool br_err;
  int64_t remaining;
  size_t prebuf_len;
  uint8_t prebuf[512];
};

static void print_worker_task(void *arg) {
  PrintJobTaskArgs *a = (PrintJobTaskArgs *)arg;
  int fd = a->fd;

  struct timeval ptv = { 60, 0 };
  struct timeval stv = { 10, 0 };
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &ptv, sizeof(ptv));
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &stv, sizeof(stv));

  SockReader *sr = (SockReader *)malloc(sizeof(SockReader));
  uint8_t *resp_buf = (uint8_t *)malloc(PRINT_RESP_BUF_SIZE);

  if (sr && resp_buf) {
    sr->init(fd);
    if (a->prebuf_len > 0 && a->prebuf_len <= sizeof(sr->buf)) {
      memcpy(sr->buf, a->prebuf, a->prebuf_len);
      sr->len = a->prebuf_len;
      sr->pos = 0;
    }

    HttpBodyReader br;
    br.sr = sr;
    br.chunked = a->chunked;
    br.done = a->br_done;
    br.err = a->br_err;
    br.remaining = a->remaining;

    uint16_t status_code = 0x0000;
    char status_msg[64] = "";
    bool has_job_copy = false;
    IppJobRecord copy = {};
    String base_uri(a->base_uri);

    bool dry_run = s_dry_run;
    if (!dry_run && !usb_ipp_has_ipp_channels()) {
      br.drain(16384);
      status_code = 0x0506;
      strlcpy(status_msg, "USB printer not connected", sizeof(status_msg));
    } else {
      uint32_t jid = (a->op_id == 0x0006 && a->job_id > 0) ? a->job_id : 0;
      if (jid == 0) {
        jid = job_create(a->job_name, a->user_name, true);
      } else {
        job_set_processing(jid);
      }

      if (s_stats_mtx && xSemaphoreTake(s_stats_mtx, pdMS_TO_TICKS(50)) == pdTRUE) {
        s_stats.print_requests++;
        xSemaphoreGive(s_stats_mtx);
      }

      log_printf(TAG, "%s #%u%s from %s fmt=\"%s\" name=\"%s\" (%s, heap=%u)",
                 a->op_id == 0x0002 ? "Print-Job" : "Send-Document",
                 jid, dry_run ? " [DRY-RUN]" : "", a->peer_ip, a->doc_format,
                 a->job_name[0] ? a->job_name : "AirPrint Job",
                 a->user_name[0] ? a->user_name : "AirPrint",
                 (unsigned)ESP.getFreeHeap());

      int ch = dry_run ? -1 : usb_ipp_acquire(30000);
      if (!dry_run && ch < 0) {
        br.drain(16384);
        job_finish(jid, 8, "aborted", "printer-busy", 0, 0, false);
        status_code = 0x0507;
        strlcpy(status_msg, "Printer busy", sizeof(status_msg));
      } else {
        volatile bool *cancel_ptr = job_get_cancel_ptr(jid);
        PrintProgressCtx pctx = { jid };
        uint32_t t0 = millis();

        RasterConvertResult cr = raster_stream_to_usb(
            ch, body_read_cb, &br, cancel_ptr, on_print_progress, &pctx, dry_run);

        if (!dry_run && ch >= 0) usb_ipp_release(ch);

        if (!br.done && !br.err && !cr.canceled) br.drain(65536);

        uint32_t dt = millis() - t0;
        UBaseType_t stk_free = uxTaskGetStackHighWaterMark(nullptr);
        if (cr.ok) {
          uint32_t kbps = dt > 0 ? (uint32_t)((uint64_t)cr.usb_bytes * 1000ULL / ((uint64_t)dt * 1024ULL)) : 0;
          log_printf(TAG, "Job #%u DONE%s: %u page(s), %u B in -> %u B PWG in %u ms (%u KB/s, crc=%08X, min_heap=%u, stk=%u)",
                     jid, dry_run ? " [DRY-RUN]" : "", cr.pages, cr.input_bytes, cr.usb_bytes, dt, kbps,
                     cr.crc32, (unsigned)ESP.getMinFreeHeap(), (unsigned)stk_free);
          job_finish(jid, 9, "completed", "job-completed-successfully", cr.pages, cr.usb_bytes, dry_run);
          status_code = 0x0000;
        } else if (a->op_id == 0x0006 && cr.input_bytes == 0 && a->last_document) {
          log_printf(TAG, "Send-Document #%u (chunked empty close) from %s", jid, a->peer_ip);
          job_finish(jid, 9, "completed", "job-completed-successfully", 0, 0, dry_run);
          status_code = 0x0000;
        } else {
          bool canceled = cr.canceled || (cancel_ptr && *cancel_ptr);
          log_printf(TAG, "Job #%u %s%s: %s (%u B in, %u B PWG, %u ms, stk=%u)",
                     jid, canceled ? "CANCELED" : "FAILED", dry_run ? " [DRY-RUN]" : "",
                     cr.error, cr.input_bytes, cr.usb_bytes, dt, (unsigned)stk_free);
          if (!canceled && s_stats_mtx && xSemaphoreTake(s_stats_mtx, pdMS_TO_TICKS(50)) == pdTRUE) {
            s_stats.errors++;
            xSemaphoreGive(s_stats_mtx);
          }
          job_finish(jid, canceled ? 7 : 8,
                     canceled ? "canceled" : "aborted",
                     canceled ? "job-canceled-by-user" : "aborted-by-system",
                     cr.pages, cr.usb_bytes, dry_run);
          status_code = canceled ? 0x0000 : 0x0504;
          strlcpy(status_msg, cr.error, sizeof(status_msg));
        }

        if (s_stats_mtx && xSemaphoreTake(s_stats_mtx, pdMS_TO_TICKS(100)) == pdTRUE) {
          if (IppJobRecord *j = find_job_locked(jid)) {
            copy = *j;
            has_job_copy = true;
          }
          xSemaphoreGive(s_stats_mtx);
        }
      }
    }

    IppResp resp;
    resp.init(resp_buf, PRINT_RESP_BUF_SIZE);
    resp.begin(a->ver_maj, a->ver_min, status_code, a->req_id, status_msg[0] ? status_msg : nullptr);
    if (has_job_copy) emit_job_attrs(resp, copy, base_uri);
    resp.end();
    send_http_ipp_response(fd, resp, false);
  }

  free(sr);
  free(resp_buf);
  free(a);

  shutdown(fd, SHUT_RDWR);
  close(fd);

  if (s_stats_mtx && xSemaphoreTake(s_stats_mtx, pdMS_TO_TICKS(50)) == pdTRUE) {
    if (s_stats.active_connections > 0) s_stats.active_connections--;
    xSemaphoreGive(s_stats_mtx);
  }
  xSemaphoreGive(s_print_sem);
  vTaskDelete(nullptr);
}

struct ClientSlot {
  int fd;
  uint32_t last_active_ms;
  char peer_ip[20];
};

enum ReqAction {
  REQ_KEEP = 0,
  REQ_CLOSE = 1,
  REQ_DETACHED = 2
};

// Handles a single HTTP/IPP request on an already-readable socket inside ipp_srv_task.
// Fast metadata/status ops complete in 1-5 ms without blocking; streaming Print-Job /
// Send-Document ops are handed off to print_worker_task and return REQ_DETACHED.
static ReqAction handle_single_request(ClientSlot &slot, bool sr_already_init) {
  int fd = slot.fd;
  SockReader *sr = s_shared_sr;
  if (!sr_already_init) sr->init(fd);

  char req_line[256];
  int rl = sr->read_line(req_line, sizeof(req_line));
  if (rl <= 0) return REQ_CLOSE;

  char method[16] = "";
  char path[128] = "";
  char proto[16] = "";
  sscanf(req_line, "%15s %127s %15s", method, path, proto);

  bool is_chunked = false;
  bool expect_100 = false;
  int64_t content_length = -1;
  bool keep_alive = (strcasecmp(proto, "HTTP/1.0") != 0);
  char host_hdr[96] = "";
  char ua_hdr[80] = "";

  char hline[256];
  while (true) {
    int hl = sr->read_line(hline, sizeof(hline));
    if (hl < 0) return REQ_CLOSE;
    if (hl == 0) break;
    char *colon = strchr(hline, ':');
    if (!colon) continue;
    *colon = '\0';
    char *val = colon + 1;
    while (*val == ' ' || *val == '\t') val++;
    if (strcasecmp(hline, "Content-Length") == 0) {
      content_length = strtoll(val, nullptr, 10);
    } else if (strcasecmp(hline, "Transfer-Encoding") == 0) {
      if (strcasestr(val, "chunked")) is_chunked = true;
    } else if (strcasecmp(hline, "Expect") == 0) {
      if (strcasestr(val, "100-continue")) expect_100 = true;
    } else if (strcasecmp(hline, "Connection") == 0) {
      if (strcasestr(val, "close")) keep_alive = false;
      else if (strcasestr(val, "keep-alive")) keep_alive = true;
    } else if (strcasecmp(hline, "Host") == 0) {
      strlcpy(host_hdr, val, sizeof(host_hdr));
    } else if (strcasecmp(hline, "User-Agent") == 0) {
      strlcpy(ua_hdr, val, sizeof(ua_hdr));
    }
  }

  if (s_stats_mtx && xSemaphoreTake(s_stats_mtx, pdMS_TO_TICKS(50)) == pdTRUE) {
    s_stats.total_requests++;
    xSemaphoreGive(s_stats_mtx);
  }

  // CORS preflight (used by Svelte Web UI on port 80 calling port 631)
  if (strcasecmp(method, "OPTIONS") == 0) {
    const char *cors =
        "HTTP/1.1 204 No Content\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Access-Control-Allow-Methods: POST, GET, OPTIONS\r\n"
        "Access-Control-Allow-Headers: Content-Type\r\n"
        "Access-Control-Max-Age: 86400\r\n"
        "Content-Length: 0\r\n"
        "Connection: keep-alive\r\n\r\n";
    return sock_write_all(fd, (const uint8_t *)cors, strlen(cors)) ? REQ_KEEP : REQ_CLOSE;
  }

  if (strcasecmp(method, "GET") == 0) {
    if (strcmp(path, "/icon.png") == 0) {
      String loc = "http://" + current_ip_str() + "/icon.png";
      char r302[256];
      int n = snprintf(r302, sizeof(r302),
                       "HTTP/1.1 302 Found\r\nLocation: %s\r\nContent-Length: 0\r\nConnection: close\r\n\r\n",
                       loc.c_str());
      sock_write_all(fd, (const uint8_t *)r302, (size_t)n);
      return REQ_CLOSE;
    }
    const char *msg = "HP LaserJet M15a AirPrint IPP Server\n";
    char resp_txt[256];
    int n = snprintf(resp_txt, sizeof(resp_txt),
                     "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\n"
                     "Access-Control-Allow-Origin: *\r\n"
                     "Content-Length: %u\r\nConnection: close\r\n\r\n%s",
                     (unsigned)strlen(msg), msg);
    sock_write_all(fd, (const uint8_t *)resp_txt, (size_t)n);
    return REQ_CLOSE;
  }

  if (strcasecmp(method, "POST") != 0) {
    const char *m405 = "HTTP/1.1 405 Method Not Allowed\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
    sock_write_all(fd, (const uint8_t *)m405, strlen(m405));
    return REQ_CLOSE;
  }

  if (expect_100) {
    const char *c100 = "HTTP/1.1 100 Continue\r\n\r\n";
    if (!sock_write_all(fd, (const uint8_t *)c100, strlen(c100))) return REQ_CLOSE;
  }

  HttpBodyReader br;
  br.init(sr, is_chunked, content_length);

  IppRequest *req = s_shared_req;
  if (!parse_ipp_request(br, *req)) {
    log_printf(TAG, "Failed parsing IPP request on %s from %s (UA=%s)", path, slot.peer_ip, ua_hdr);
    if (s_stats_mtx && xSemaphoreTake(s_stats_mtx, pdMS_TO_TICKS(50)) == pdTRUE) {
      s_stats.errors++;
      xSemaphoreGive(s_stats_mtx);
    }
    return REQ_CLOSE;
  }

  String ip_str = current_ip_str();
  String ipp_host = host_hdr[0] ? String(host_hdr) : (ip_str + ":" + String(s_port));
  String web_host = ip_str;
  if (host_hdr[0]) {
    String hh(host_hdr);
    int colon = hh.indexOf(':');
    web_host = (colon > 0) ? hh.substring(0, colon) : hh;
  }
  String base_uri = "ipp://" + ipp_host + "/ipp/print";

  IppResp resp;
  resp.init(s_shared_resp, IPP_RESP_BUF_SIZE);

  if (req->op_id == 0x000B) {
    // Get-Printer-Attributes
    br.drain();
    build_get_printer_attributes(resp, *req, base_uri, web_host);
    bool sent = send_http_ipp_response(fd, resp, keep_alive);
    static uint32_t s_last_gpa_ms = 0;
    static size_t s_last_gpa_cnt = 9999;
    static size_t s_last_gpa_len = 0;
    uint32_t now = millis();
    if (req->req_attr_count != s_last_gpa_cnt || resp.len != s_last_gpa_len || (now - s_last_gpa_ms >= 3000)) {
      s_last_gpa_ms = now;
      s_last_gpa_cnt = req->req_attr_count;
      s_last_gpa_len = resp.len;
      char sum[160];
      format_gpa_summary(*req, sum, sizeof(sum));
      log_printf(TAG, "Get-Printer-Attributes from %s req=%s -> %u B (UA=\"%s\")",
                 slot.peer_ip, sum, (unsigned)resp.len, ua_hdr[0] ? ua_hdr : "-");
    }
    if (resp.len >= IPP_RESP_BUF_SIZE - 8) {
      log_printf(TAG, "WARN: IPP response buffer near limit (%u/%u B)!",
                 (unsigned)resp.len, (unsigned)IPP_RESP_BUF_SIZE);
    }
    return (sent && keep_alive) ? REQ_KEEP : REQ_CLOSE;
  }

  if (req->op_id == 0x0004) {
    // Validate-Job
    br.drain();
    log_printf(TAG, "Validate-Job from %s fmt=\"%s\" user=\"%s\" (UA=\"%s\")",
               slot.peer_ip, req->doc_format, req->user_name, ua_hdr);
    resp.begin(req->ver_maj, req->ver_min, 0x0000, req->req_id);
    resp.end();
    return (send_http_ipp_response(fd, resp, keep_alive) && keep_alive) ? REQ_KEEP : REQ_CLOSE;
  }

  if (req->op_id == 0x0005) {
    // Create-Job (used by iPhone/iPad/macOS AirPrint before Send-Document)
    br.drain();
    if (!usb_ipp_has_ipp_channels() && !s_dry_run) {
      resp.begin(req->ver_maj, req->ver_min, 0x0506, req->req_id, "Printer not connected");
      resp.end();
    } else {
      uint32_t jid = job_create(req->job_name, req->user_name, false);
      log_printf(TAG, "Create-Job #%u from %s \"%s\" (%s, UA=\"%s\")", jid, slot.peer_ip,
                 req->job_name[0] ? req->job_name : "AirPrint Job",
                 req->user_name[0] ? req->user_name : "AirPrint", ua_hdr);
      IppJobRecord copy = {};
      if (s_stats_mtx && xSemaphoreTake(s_stats_mtx, pdMS_TO_TICKS(100)) == pdTRUE) {
        if (IppJobRecord *j = find_job_locked(jid)) copy = *j;
        xSemaphoreGive(s_stats_mtx);
      }
      resp.begin(req->ver_maj, req->ver_min, 0x0000, req->req_id);
      emit_job_attrs(resp, copy, base_uri);
      resp.end();
    }
    return (send_http_ipp_response(fd, resp, keep_alive) && keep_alive) ? REQ_KEEP : REQ_CLOSE;
  }

  if (req->op_id == 0x0002 || req->op_id == 0x0006) {
    // Empty Send-Document close-out (Content-Length ended right at tag 0x03)
    if (req->op_id == 0x0006 && br.done) {
      uint32_t jid = req->job_id;
      log_printf(TAG, "Send-Document #%u (empty close) from %s", jid, slot.peer_ip);
      IppJobRecord copy = {};
      bool found = false;
      if (s_stats_mtx && xSemaphoreTake(s_stats_mtx, pdMS_TO_TICKS(100)) == pdTRUE) {
        if (IppJobRecord *j = find_job_locked(jid)) {
          if (j->ipp_state == 3) {
            j->ipp_state = 9;
            strlcpy(j->state_str, "completed", sizeof(j->state_str));
            strlcpy(j->reason, "job-completed-successfully", sizeof(j->reason));
            j->completed_s = uptime_s();
          }
          copy = *j;
          found = true;
        }
        xSemaphoreGive(s_stats_mtx);
      }
      resp.begin(req->ver_maj, req->ver_min, 0x0000, req->req_id);
      if (found) emit_job_attrs(resp, copy, base_uri);
      resp.end();
      return (send_http_ipp_response(fd, resp, keep_alive) && keep_alive) ? REQ_KEEP : REQ_CLOSE;
    }

    // Hand off streaming Print-Job / Send-Document to dedicated print worker task
    // so ipp_srv_task immediately resumes serving all other iOS/macOS sockets!
    if (xSemaphoreTake(s_print_sem, 0) != pdTRUE) {
      log_printf(TAG, "Print queue busy, rejecting %s from %s",
                 req->op_id == 0x0002 ? "Print-Job" : "Send-Document", slot.peer_ip);
      br.drain(16384);
      resp.begin(req->ver_maj, req->ver_min, 0x0507, req->req_id, "Printer busy");
      resp.end();
      send_http_ipp_response(fd, resp, false);
      return REQ_CLOSE;
    }

    PrintJobTaskArgs *pargs = (PrintJobTaskArgs *)calloc(1, sizeof(PrintJobTaskArgs));
    if (!pargs) {
      xSemaphoreGive(s_print_sem);
      log_printf(TAG, "OOM allocating PrintJobTaskArgs (heap=%u)", (unsigned)ESP.getFreeHeap());
      resp.begin(req->ver_maj, req->ver_min, 0x0500, req->req_id, "Out of memory");
      resp.end();
      send_http_ipp_response(fd, resp, false);
      return REQ_CLOSE;
    }

    pargs->fd = fd;
    strlcpy(pargs->peer_ip, slot.peer_ip, sizeof(pargs->peer_ip));
    strlcpy(pargs->base_uri, base_uri.c_str(), sizeof(pargs->base_uri));
    pargs->ver_maj = req->ver_maj;
    pargs->ver_min = req->ver_min;
    pargs->op_id = req->op_id;
    pargs->req_id = req->req_id;
    pargs->job_id = req->job_id;
    strlcpy(pargs->job_name, req->job_name, sizeof(pargs->job_name));
    strlcpy(pargs->user_name, req->user_name, sizeof(pargs->user_name));
    strlcpy(pargs->doc_format, req->doc_format, sizeof(pargs->doc_format));
    pargs->last_document = req->last_document;
    pargs->chunked = br.chunked;
    pargs->br_done = br.done;
    pargs->br_err = br.err;
    pargs->remaining = br.remaining;
    if (sr->pos < sr->len) {
      size_t avail = sr->len - sr->pos;
      if (avail > sizeof(pargs->prebuf)) avail = sizeof(pargs->prebuf);
      memcpy(pargs->prebuf, sr->buf + sr->pos, avail);
      pargs->prebuf_len = avail;
    }

    if (xTaskCreatePinnedToCore(print_worker_task, "ipp_prn", PRINT_STACK_SIZE,
                                pargs, 2, nullptr, 1) != pdPASS) {
      log_printf(TAG, "Failed creating print worker task (heap=%u)", (unsigned)ESP.getFreeHeap());
      free(pargs);
      xSemaphoreGive(s_print_sem);
      resp.begin(req->ver_maj, req->ver_min, 0x0500, req->req_id, "Out of memory");
      resp.end();
      send_http_ipp_response(fd, resp, false);
      return REQ_CLOSE;
    }

    // Ownership of `fd` and its active_connections count now belongs to print_worker_task!
    return REQ_DETACHED;
  }

  if (req->op_id == 0x0009) {
    // Get-Job-Attributes
    br.drain();
    IppJobRecord copy = {};
    bool found = false;
    if (s_stats_mtx && xSemaphoreTake(s_stats_mtx, pdMS_TO_TICKS(100)) == pdTRUE) {
      if (IppJobRecord *j = find_job_locked(req->job_id)) {
        copy = *j;
        found = true;
      }
      xSemaphoreGive(s_stats_mtx);
    }
    if (found) {
      resp.begin(req->ver_maj, req->ver_min, 0x0000, req->req_id);
      emit_job_attrs(resp, copy, base_uri);
    } else {
      resp.begin(req->ver_maj, req->ver_min, 0x0406, req->req_id, "Job not found");
    }
    resp.end();
    return (send_http_ipp_response(fd, resp, keep_alive) && keep_alive) ? REQ_KEEP : REQ_CLOSE;
  }

  if (req->op_id == 0x000A) {
    // Get-Jobs
    br.drain();
    bool want_completed = (strcmp(req->which_jobs, "completed") == 0);
    bool want_all = (strcmp(req->which_jobs, "all") == 0);
    IppJobRecord *snap = (IppJobRecord *)malloc(sizeof(IppJobRecord) * PROXY_MAX_JOBS);
    ScopedFree snap_guard{snap};
    size_t n = 0;
    if (snap && s_stats_mtx && xSemaphoreTake(s_stats_mtx, pdMS_TO_TICKS(100)) == pdTRUE) {
      n = s_job_count;
      memcpy(snap, s_jobs, n * sizeof(IppJobRecord));
      xSemaphoreGive(s_stats_mtx);
    }
    resp.begin(req->ver_maj, req->ver_min, 0x0000, req->req_id);
    for (size_t i = 0; i < n; i++) {
      bool is_done = (snap[i].ipp_state >= 7);
      if (want_all || (want_completed && is_done) || (!want_completed && !is_done)) {
        emit_job_attrs(resp, snap[i], base_uri);
      }
    }
    resp.end();
    return (send_http_ipp_response(fd, resp, keep_alive) && keep_alive) ? REQ_KEEP : REQ_CLOSE;
  }

  if (req->op_id == 0x0008 || req->op_id == 0x0027) {
    // Cancel-Job (0x0008) or Cancel-My-Jobs (0x0027)
    br.drain();
    uint32_t target_id = req->job_id;
    if (req->op_id == 0x0027 && target_id == 0) {
      ProxyStats st_now;
      ipp_proxy_get_stats(&st_now);
      target_id = st_now.active_job_id;
    }
    bool ok = target_id > 0 ? job_request_cancel(target_id) : (req->op_id == 0x0027);
    log_printf(TAG, "%s #%u from %s -> %s",
               req->op_id == 0x0008 ? "Cancel-Job" : "Cancel-My-Jobs",
               target_id, slot.peer_ip, ok ? "OK" : "not found");
    resp.begin(req->ver_maj, req->ver_min, ok ? 0x0000 : 0x0406, req->req_id);
    resp.end();
    return (send_http_ipp_response(fd, resp, keep_alive) && keep_alive) ? REQ_KEEP : REQ_CLOSE;
  }

  if (req->op_id == 0x003B) {
    // Close-Job (0x003B — sent by iOS/macOS AirPrint after Create-Job)
    br.drain();
    bool found = false;
    if (s_stats_mtx && xSemaphoreTake(s_stats_mtx, pdMS_TO_TICKS(100)) == pdTRUE) {
      if (IppJobRecord *j = find_job_locked(req->job_id)) {
        found = true;
        if (j->ipp_state == 3) {
          j->ipp_state = 9;
          strlcpy(j->state_str, "completed", sizeof(j->state_str));
          strlcpy(j->reason, "job-completed-successfully", sizeof(j->reason));
          j->completed_s = uptime_s();
        }
      }
      xSemaphoreGive(s_stats_mtx);
    }
    log_printf(TAG, "Close-Job #%u from %s -> %s", req->job_id, slot.peer_ip, found ? "OK" : "not found");
    resp.begin(req->ver_maj, req->ver_min, found ? 0x0000 : 0x0406, req->req_id);
    resp.end();
    return (send_http_ipp_response(fd, resp, keep_alive) && keep_alive) ? REQ_KEEP : REQ_CLOSE;
  }

  if (req->op_id == 0x003C) {
    // Identify-Printer -> flash onboard RGB LED!
    br.drain();
    log_printf(TAG, "Identify-Printer requested -> flashing RGB LED");
    rgb_led_identify(2600);
    resp.begin(req->ver_maj, req->ver_min, 0x0000, req->req_id);
    resp.end();
    return (send_http_ipp_response(fd, resp, keep_alive) && keep_alive) ? REQ_KEEP : REQ_CLOSE;
  }

  br.drain();
  log_printf(TAG, "Unsupported IPP op 0x%04X from %s", req->op_id, slot.peer_ip);
  resp.begin(req->ver_maj, req->ver_min, 0x0501, req->req_id, "Operation not supported");
  resp.end();
  return (send_http_ipp_response(fd, resp, keep_alive) && keep_alive) ? REQ_KEEP : REQ_CLOSE;
}

static void close_client_slot(ClientSlot &slot) {
  if (slot.fd < 0) return;
  shutdown(slot.fd, SHUT_RDWR);
  close(slot.fd);
  slot.fd = -1;
  if (s_stats_mtx && xSemaphoreTake(s_stats_mtx, pdMS_TO_TICKS(50)) == pdTRUE) {
    if (s_stats.active_connections > 0) s_stats.active_connections--;
    xSemaphoreGive(s_stats_mtx);
  }
}

static void ipp_srv_task(void *arg) {
  (void)arg;
  int srv = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (srv < 0) {
    log_printf(TAG, "Failed to create listen socket");
    vTaskDelete(nullptr);
    return;
  }

  int yes = 1;
  setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

  struct sockaddr_in addr = {};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(s_port);
  addr.sin_addr.s_addr = htonl(INADDR_ANY);

  if (bind(srv, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(srv, 10) < 0) {
    log_printf(TAG, "Failed bind/listen on port %u (errno=%d)", s_port, errno);
    close(srv);
    vTaskDelete(nullptr);
    return;
  }

  ClientSlot slots[MAX_CLIENTS];
  for (int i = 0; i < MAX_CLIENTS; i++) {
    slots[i].fd = -1;
    slots[i].last_active_ms = 0;
    slots[i].peer_ip[0] = '\0';
  }

  log_printf(TAG, "AirPrint IPP 2.0 select() server listening on port %u (%d slots + %d print workers)",
             s_port, MAX_CLIENTS, MAX_PRINT_WORKERS);

  uint32_t last_expire_ms = millis();
  while (true) {
    uint32_t now = millis();
    if ((now - last_expire_ms) >= 2000u) {
      last_expire_ms = now;
      expire_stale_pending_jobs();
    }
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(srv, &rfds);
    int max_fd = srv;

    for (int i = 0; i < MAX_CLIENTS; i++) {
      if (slots[i].fd >= 0) {
        if ((now - slots[i].last_active_ms) >= CLIENT_IDLE_TIMEOUT_MS) {
          close_client_slot(slots[i]);
          continue;
        }
        FD_SET(slots[i].fd, &rfds);
        if (slots[i].fd > max_fd) max_fd = slots[i].fd;
      }
    }

    struct timeval tv = { 0, 250000 }; // 250 ms tick to reap idle sockets promptly
    int ready = select(max_fd + 1, &rfds, nullptr, nullptr, &tv);
    if (ready <= 0) {
      if (ready < 0 && errno != EINTR) {
        // Recover cleanly if any fd became invalid
        for (int i = 0; i < MAX_CLIENTS; i++) {
          if (slots[i].fd >= 0) close_client_slot(slots[i]);
        }
        vTaskDelay(pdMS_TO_TICKS(20));
      }
      continue;
    }

    // 1) Accept new incoming TCP connection (evict oldest idle slot if full — never reject!)
    if (FD_ISSET(srv, &rfds)) {
      struct sockaddr_in cli = {};
      socklen_t clen = sizeof(cli);
      int cfd = accept(srv, (struct sockaddr *)&cli, &clen);
      if (cfd >= 0) {
        int one = 1;
        setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        struct timeval rtv = { 5, 0 };
        struct timeval stv = { 4, 0 };
        setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &rtv, sizeof(rtv));
        setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &stv, sizeof(stv));

        int idx = -1;
        for (int i = 0; i < MAX_CLIENTS; i++) {
          if (slots[i].fd < 0) { idx = i; break; }
        }
        if (idx < 0) {
          // LRU eviction: close the oldest idle keep-alive socket to make room immediately
          idx = 0;
          uint32_t oldest = slots[0].last_active_ms;
          for (int i = 1; i < MAX_CLIENTS; i++) {
            if ((int32_t)(slots[i].last_active_ms - oldest) < 0) {
              oldest = slots[i].last_active_ms;
              idx = i;
            }
          }
          close_client_slot(slots[idx]);
        }

        slots[idx].fd = cfd;
        slots[idx].last_active_ms = millis();
        inet_ntop(AF_INET, &cli.sin_addr, slots[idx].peer_ip, sizeof(slots[idx].peer_ip));
        if (s_stats_mtx && xSemaphoreTake(s_stats_mtx, pdMS_TO_TICKS(50)) == pdTRUE) {
          s_stats.active_connections++;
          xSemaphoreGive(s_stats_mtx);
        }
      }
    }

    // 2) Service all readable client slots
    for (int i = 0; i < MAX_CLIENTS; i++) {
      if (slots[i].fd < 0 || !FD_ISSET(slots[i].fd, &rfds)) continue;

      ReqAction act = handle_single_request(slots[i], false);
      int pipe_guard = 0;
      while (act == REQ_KEEP && s_shared_sr->pos < s_shared_sr->len && pipe_guard++ < 4) {
        act = handle_single_request(slots[i], true);
      }

      if (act == REQ_KEEP) {
        slots[i].last_active_ms = millis();
      } else if (act == REQ_DETACHED) {
        slots[i].fd = -1; // Owned by print_worker_task now
      } else {
        close_client_slot(slots[i]);
      }
    }
  }
}

void ipp_proxy_set_printer_name(const char *printer_name) {
  if (printer_name && printer_name[0]) {
    strlcpy(s_printer_name, printer_name, sizeof(s_printer_name));
  }
}

bool ipp_proxy_start(uint16_t port, const char *printer_name) {
  s_port = port;
  ipp_proxy_set_printer_name(printer_name);
  if (!s_stats_mtx) s_stats_mtx = xSemaphoreCreateMutex();
  if (!s_print_sem) s_print_sem = xSemaphoreCreateCounting(MAX_PRINT_WORKERS, MAX_PRINT_WORKERS);
  if (!s_shared_resp) s_shared_resp = (uint8_t *)malloc(IPP_RESP_BUF_SIZE);
  if (!s_shared_req) s_shared_req = (IppRequest *)malloc(sizeof(IppRequest));
  if (!s_shared_sr) s_shared_sr = (SockReader *)malloc(sizeof(SockReader));
  if (!s_shared_resp || !s_shared_req || !s_shared_sr) {
    log_printf(TAG, "Failed allocating IPP server buffers (heap=%u)", (unsigned)ESP.getFreeHeap());
    return false;
  }
  memset(&s_stats, 0, sizeof(s_stats));
  memset(s_jobs, 0, sizeof(s_jobs));
  s_job_count = 0;

  return xTaskCreatePinnedToCore(ipp_srv_task, "ipp_srv", SRV_STACK_SIZE, nullptr, 2, nullptr, 1) == pdPASS;
}

#include "usb_ipp.h"
#include "log_ring.h"

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/queue.h"
#include "usb/usb_host.h"
#include "usb/usb_helpers.h"

static const char *TAG = "USB";

static constexpr uint8_t USB_SUBCLASS_PRINTER = 0x01;
static constexpr uint8_t USB_PROTO_UNIDIR = 0x01;
static constexpr uint8_t USB_PROTO_BIDIR = 0x02;

static constexpr uint8_t PRN_REQ_GET_DEVICE_ID = 0;
static constexpr uint8_t PRN_REQ_GET_PORT_STATUS = 1;
static constexpr uint8_t PRN_REQ_SOFT_RESET = 2;

static constexpr size_t OUT_NUM_XFERS = 2; // Ping-pong double-buffered 2x8 KB Bulk OUT DMA
static constexpr size_t OUT_BUF_SIZE = 8192;
static constexpr size_t IN_BUF_SIZE = 64; // Strict single Full-Speed packet (<64B replies only)
static constexpr size_t CTRL_BUF_SIZE = 1024;
static constexpr uint32_t STREAM_BUSY_TIMEOUT_MS = 45000;   // Normal fuser warm-up / page busy budget
static constexpr uint32_t STREAM_FAULT_TIMEOUT_MS = 180000; // Wait up to 3 min for paper reload

struct UsbPrintChannel;
struct OutSlotCtx {
  UsbPrintChannel *ch;
  uint8_t idx;
};

struct UsbPrintChannel {
  bool valid;
  uint8_t intf_num;
  uint8_t alt_setting;
  uint8_t ep_out;
  uint8_t ep_in;
  bool claimed;

  usb_transfer_t *out_xfer[OUT_NUM_XFERS];
  OutSlotCtx out_ctx[OUT_NUM_XFERS];
  QueueHandle_t out_free_q;
  SemaphoreHandle_t out_done_sem;
  volatile int out_inflight_cnt;
  volatile usb_transfer_status_t out_err_status;

  usb_transfer_t *in_xfer;
  SemaphoreHandle_t in_sem;
  volatile bool in_inflight;
  volatile usb_transfer_status_t in_status;
  volatile int in_actual;
};

static usb_host_client_handle_t s_client = nullptr;
static usb_device_handle_t s_dev = nullptr;
static usb_ipp_event_cb_t s_event_cb = nullptr;

static SemaphoreHandle_t s_info_mtx = nullptr;
static SemaphoreHandle_t s_ctrl_mtx = nullptr;
static SemaphoreHandle_t s_ctrl_sem = nullptr;
static usb_transfer_t *s_ctrl_xfer = nullptr;
static volatile bool s_ctrl_inflight = false;
static volatile usb_transfer_status_t s_ctrl_status = USB_TRANSFER_STATUS_ERROR;
static volatile int s_ctrl_actual = 0;

static QueueHandle_t s_chan_pool = nullptr;
static UsbPrintChannel s_chan;

static uint8_t s_devid_intf = 0;
static uint8_t s_devid_alt = 0;
static bool s_has_devid_intf = false;

static volatile bool s_connected = false;
static volatile bool s_gone = false;
static volatile uint8_t s_pending_addr = 0;
static UsbPrinterInfo s_info;

static void copy_usb_str(const usb_str_desc_t *desc, char *out, size_t out_cap) {
  if (!out || out_cap == 0) return;
  out[0] = '\0';
  if (!desc || desc->bLength < 2) return;
  size_t nchars = (desc->bLength - 2) / 2;
  size_t pos = 0;
  for (size_t i = 0; i < nchars && pos + 1 < out_cap; i++) {
    uint16_t ch = desc->wData[i];
    if (ch >= 0x20 && ch <= 0x7E) {
      out[pos++] = (char)ch;
    } else if (ch != 0) {
      out[pos++] = '?';
    }
  }
  out[pos] = '\0';
}

static void ctrl_cb(usb_transfer_t *xfer) {
  s_ctrl_status = xfer->status;
  s_ctrl_actual = xfer->actual_num_bytes;
  s_ctrl_inflight = false;
  if (s_ctrl_sem) xSemaphoreGive(s_ctrl_sem);
}

static void out_cb(usb_transfer_t *xfer) {
  OutSlotCtx *ctx = (OutSlotCtx *)xfer->context;
  if (!ctx || !ctx->ch) return;
  UsbPrintChannel *ch = ctx->ch;
  if (xfer->status != USB_TRANSFER_STATUS_COMPLETED &&
      ch->out_err_status == USB_TRANSFER_STATUS_COMPLETED) {
    ch->out_err_status = xfer->status;
  }
  __sync_synchronize();
  __sync_fetch_and_sub(&ch->out_inflight_cnt, 1);
  uint8_t slot = ctx->idx;
  if (ch->out_free_q) xQueueSend(ch->out_free_q, &slot, 0);
  if (ch->out_done_sem) xSemaphoreGive(ch->out_done_sem);
}

static void in_cb(usb_transfer_t *xfer) {
  UsbPrintChannel *ch = (UsbPrintChannel *)xfer->context;
  if (ch) {
    ch->in_status = xfer->status;
    ch->in_actual = xfer->actual_num_bytes;
    ch->in_inflight = false;
    xSemaphoreGive(ch->in_sem);
  }
}

static esp_err_t submit_ctrl(uint8_t bmRequestType, uint8_t bRequest,
                             uint16_t wValue, uint16_t wIndex,
                             uint16_t wLength, uint8_t *data_out,
                             size_t *actual_out, uint32_t timeout_ms) {
  if (!s_dev || s_gone || !s_ctrl_xfer) return ESP_ERR_INVALID_STATE;
  if (wLength > CTRL_BUF_SIZE) return ESP_ERR_INVALID_SIZE;
  if (xSemaphoreTake(s_ctrl_mtx, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) {
    return ESP_ERR_TIMEOUT;
  }

  xSemaphoreTake(s_ctrl_sem, 0);

  usb_setup_packet_t *setup = (usb_setup_packet_t *)s_ctrl_xfer->data_buffer;
  setup->bmRequestType = bmRequestType;
  setup->bRequest = bRequest;
  setup->wValue = wValue;
  setup->wIndex = wIndex;
  setup->wLength = wLength;

  bool dir_in = (bmRequestType & USB_BM_REQUEST_TYPE_DIR_IN) != 0;
  if (!dir_in && data_out && wLength > 0) {
    memcpy(s_ctrl_xfer->data_buffer + sizeof(usb_setup_packet_t), data_out, wLength);
  }

  s_ctrl_xfer->device_handle = s_dev;
  s_ctrl_xfer->bEndpointAddress = 0;
  s_ctrl_xfer->callback = ctrl_cb;
  s_ctrl_xfer->context = nullptr;
  s_ctrl_xfer->num_bytes = sizeof(usb_setup_packet_t) + wLength;
  s_ctrl_xfer->timeout_ms = timeout_ms;
  s_ctrl_inflight = true;

  esp_err_t err = usb_host_transfer_submit_control(s_client, s_ctrl_xfer);
  if (err != ESP_OK) {
    s_ctrl_inflight = false;
    xSemaphoreGive(s_ctrl_mtx);
    return err;
  }

  if (xSemaphoreTake(s_ctrl_sem, pdMS_TO_TICKS(timeout_ms + 500)) != pdTRUE) {
    log_printf(TAG, "Control transfer timeout (req=0x%02X)", bRequest);
    xSemaphoreGive(s_ctrl_mtx);
    return ESP_ERR_TIMEOUT;
  }

  esp_err_t res = (s_ctrl_status == USB_TRANSFER_STATUS_COMPLETED) ? ESP_OK : ESP_FAIL;
  if (res == ESP_OK && dir_in && data_out) {
    int payload = s_ctrl_actual - (int)sizeof(usb_setup_packet_t);
    if (payload < 0) payload = 0;
    if ((size_t)payload > wLength) payload = wLength;
    if (payload > 0) {
      memcpy(data_out, s_ctrl_xfer->data_buffer + sizeof(usb_setup_packet_t), payload);
    }
    if (actual_out) *actual_out = (size_t)payload;
  } else if (actual_out) {
    *actual_out = 0;
  }

  xSemaphoreGive(s_ctrl_mtx);
  return res;
}

static void abort_endpoint_safe(uint8_t ep_addr) {
  if (!s_dev || ep_addr == 0) return;
  usb_host_endpoint_halt(s_dev, ep_addr);
  usb_host_endpoint_flush(s_dev, ep_addr);
  if (!s_gone) {
    usb_host_endpoint_clear(s_dev, ep_addr);
  }
}

static void parse_and_select_printer_if(const usb_config_desc_t *cfg, UsbPrinterInfo *info) {
  memset(&s_chan, 0, sizeof(s_chan));
  s_has_devid_intf = false;

  struct Cand {
    bool active;
    uint8_t intf;
    uint8_t alt;
    uint8_t cls;
    uint8_t sub;
    uint8_t proto;
    uint8_t ep_out;
    uint8_t ep_in;
  } cur = {};

  char summary[256] = "";
  size_t sum_pos = 0;

  auto commit = [&]() {
    if (!cur.active) return;

    log_printf(TAG, "  IF %u alt %u: class=%02X/%02X/%02X OUT=0x%02X IN=0x%02X",
               cur.intf, cur.alt, cur.cls, cur.sub, cur.proto,
               cur.ep_out, cur.ep_in);

    if (sum_pos < sizeof(summary) - 24) {
      sum_pos += snprintf(summary + sum_pos, sizeof(summary) - sum_pos,
                          "%sIF%u:%02X/%02X/%02X",
                          sum_pos ? ", " : "", cur.intf, cur.cls, cur.sub, cur.proto);
    }

    // Prefer USB Printer Class Bidirectional (07/01/02) or Unidirectional (07/01/01)
    if (cur.cls == USB_CLASS_PRINTER && cur.sub == USB_SUBCLASS_PRINTER &&
        (cur.proto == USB_PROTO_BIDIR || cur.proto == USB_PROTO_UNIDIR) &&
        cur.ep_out != 0) {
      if (!s_chan.valid || cur.proto == USB_PROTO_BIDIR) {
        s_chan.valid = true;
        s_chan.intf_num = cur.intf;
        s_chan.alt_setting = cur.alt;
        s_chan.ep_out = cur.ep_out;
        s_chan.ep_in = cur.ep_in;
        s_devid_intf = cur.intf;
        s_devid_alt = cur.alt;
        s_has_devid_intf = true;
        info->has_raw_printer = true;
      }
    }
    memset(&cur, 0, sizeof(cur));
  };

  int offset = 0;
  const usb_standard_desc_t *d = (const usb_standard_desc_t *)cfg;
  while ((d = usb_parse_next_descriptor(d, cfg->wTotalLength, &offset)) != nullptr) {
    if (d->bDescriptorType == USB_B_DESCRIPTOR_TYPE_INTERFACE) {
      commit();
      const usb_intf_desc_t *intf = (const usb_intf_desc_t *)d;
      cur.active = true;
      cur.intf = intf->bInterfaceNumber;
      cur.alt = intf->bAlternateSetting;
      cur.cls = intf->bInterfaceClass;
      cur.sub = intf->bInterfaceSubClass;
      cur.proto = intf->bInterfaceProtocol;
    } else if (d->bDescriptorType == USB_B_DESCRIPTOR_TYPE_ENDPOINT && cur.active) {
      const usb_ep_desc_t *ep = (const usb_ep_desc_t *)d;
      if ((ep->bmAttributes & USB_BM_ATTRIBUTES_XFERTYPE_MASK) == USB_BM_ATTRIBUTES_XFER_BULK) {
        if (ep->bEndpointAddress & USB_B_ENDPOINT_ADDRESS_EP_DIR_MASK) {
          if (!cur.ep_in) cur.ep_in = ep->bEndpointAddress;
        } else {
          if (!cur.ep_out) cur.ep_out = ep->bEndpointAddress;
        }
      }
    }
  }
  commit();

  strncpy(info->iface_summary, summary, sizeof(info->iface_summary) - 1);
}

static void teardown_device() {
  s_gone = true;
  s_connected = false;

  if (s_dev && s_chan.claimed) {
    abort_endpoint_safe(s_chan.ep_out);
    if (s_chan.ep_in) abort_endpoint_safe(s_chan.ep_in);
  }

  // Reclaim channel token if held
  if (s_chan_pool && s_chan.valid) {
    int dummy = 0;
    xQueueReceive(s_chan_pool, &dummy, pdMS_TO_TICKS(5000));
    xQueueReset(s_chan_pool);
  }

  // Wait for any in-flight transfers
  uint32_t t1 = millis();
  while ((millis() - t1) < 1000) {
    if (!s_ctrl_inflight && s_chan.out_inflight_cnt <= 0 && !s_chan.in_inflight) break;
    usb_host_client_handle_events(s_client, pdMS_TO_TICKS(20));
  }

  for (size_t i = 0; i < OUT_NUM_XFERS; i++) {
    if (s_chan.out_xfer[i]) {
      usb_host_transfer_free(s_chan.out_xfer[i]);
      s_chan.out_xfer[i] = nullptr;
    }
  }
  if (s_chan.in_xfer) {
    usb_host_transfer_free(s_chan.in_xfer);
    s_chan.in_xfer = nullptr;
  }
  if (s_chan.claimed && s_dev) {
    usb_host_interface_release(s_client, s_dev, s_chan.intf_num);
    s_chan.claimed = false;
  }
  if (s_chan.out_free_q) {
    vQueueDelete(s_chan.out_free_q);
    s_chan.out_free_q = nullptr;
  }
  if (s_chan.out_done_sem) {
    vSemaphoreDelete(s_chan.out_done_sem);
    s_chan.out_done_sem = nullptr;
  }
  if (s_chan.in_sem) {
    vSemaphoreDelete(s_chan.in_sem);
    s_chan.in_sem = nullptr;
  }
  s_chan.out_inflight_cnt = 0;
  s_chan.valid = false;

  if (s_ctrl_xfer) {
    usb_host_transfer_free(s_ctrl_xfer);
    s_ctrl_xfer = nullptr;
  }
  if (s_dev) {
    usb_host_device_close(s_client, s_dev);
    s_dev = nullptr;
  }

  if (xSemaphoreTake(s_info_mtx, pdMS_TO_TICKS(200)) == pdTRUE) {
    memset(&s_info, 0, sizeof(s_info));
    xSemaphoreGive(s_info_mtx);
  }

  log_printf(TAG, "USB printer disconnected");
  if (s_event_cb) s_event_cb(false);
}

static void open_new_device(uint8_t dev_addr) {
  if (s_dev) {
    s_pending_addr = dev_addr;
    return;
  }

  esp_err_t err = usb_host_device_open(s_client, dev_addr, &s_dev);
  if (err != ESP_OK) {
    log_printf(TAG, "usb_host_device_open(%u) failed: %s", dev_addr, esp_err_to_name(err));
    s_dev = nullptr;
    return;
  }
  s_gone = false;

  const usb_device_desc_t *dev_desc = nullptr;
  const usb_config_desc_t *cfg_desc = nullptr;
  usb_device_info_t dev_info = {};

  if (usb_host_get_device_descriptor(s_dev, &dev_desc) != ESP_OK ||
      usb_host_get_active_config_descriptor(s_dev, &cfg_desc) != ESP_OK) {
    log_printf(TAG, "Failed reading USB descriptors");
    teardown_device();
    return;
  }
  usb_host_device_info(s_dev, &dev_info);

  static UsbPrinterInfo info;
  memset(&info, 0, sizeof(info));
  info.connected = true;
  info.vid = dev_desc->idVendor;
  info.pid = dev_desc->idProduct;
  info.port_status = 0x18; // Default Ready until queried
  copy_usb_str(dev_info.str_desc_manufacturer, info.manufacturer, sizeof(info.manufacturer));
  copy_usb_str(dev_info.str_desc_product, info.product, sizeof(info.product));
  copy_usb_str(dev_info.str_desc_serial_num, info.serial, sizeof(info.serial));

  log_printf(TAG, "Attached USB %04X:%04X \"%s\" \"%s\" SN:\"%s\" (%s)",
             info.vid, info.pid, info.manufacturer, info.product, info.serial,
             dev_info.speed == USB_SPEED_FULL ? "Full-12Mbps" : "Low-1.5Mbps");

  parse_and_select_printer_if(cfg_desc, &info);

  if (usb_host_transfer_alloc(sizeof(usb_setup_packet_t) + CTRL_BUF_SIZE, 0, &s_ctrl_xfer) != ESP_OK) {
    log_printf(TAG, "Failed to alloc control transfer");
    teardown_device();
    return;
  }

  xQueueReset(s_chan_pool);
  bool claimed_ok = false;
  if (s_chan.valid) {
    err = usb_host_interface_claim(s_client, s_dev, s_chan.intf_num, s_chan.alt_setting);
    if (err == ESP_OK) {
      s_chan.claimed = true;
      s_chan.out_free_q = xQueueCreate(OUT_NUM_XFERS, sizeof(uint8_t));
      s_chan.out_done_sem = xSemaphoreCreateBinary();
      s_chan.out_inflight_cnt = 0;
      s_chan.out_err_status = USB_TRANSFER_STATUS_COMPLETED;
      if (s_chan.ep_in) s_chan.in_sem = xSemaphoreCreateBinary();

      bool alloc_ok = (s_chan.out_free_q != nullptr && s_chan.out_done_sem != nullptr);
      for (size_t i = 0; i < OUT_NUM_XFERS && alloc_ok; i++) {
        if (usb_host_transfer_alloc(OUT_BUF_SIZE, 0, &s_chan.out_xfer[i]) == ESP_OK) {
          s_chan.out_ctx[i].ch = &s_chan;
          s_chan.out_ctx[i].idx = (uint8_t)i;
          s_chan.out_xfer[i]->device_handle = s_dev;
          s_chan.out_xfer[i]->bEndpointAddress = s_chan.ep_out;
          s_chan.out_xfer[i]->callback = out_cb;
          s_chan.out_xfer[i]->context = &s_chan.out_ctx[i];
          uint8_t slot = (uint8_t)i;
          xQueueSend(s_chan.out_free_q, &slot, 0);
        } else {
          alloc_ok = false;
        }
      }

      if (alloc_ok) {
        if (s_chan.ep_in && usb_host_transfer_alloc(IN_BUF_SIZE, 0, &s_chan.in_xfer) == ESP_OK) {
          s_chan.in_xfer->device_handle = s_dev;
          s_chan.in_xfer->bEndpointAddress = s_chan.ep_in;
          s_chan.in_xfer->callback = in_cb;
          s_chan.in_xfer->context = &s_chan;
        }
        int idx = 0;
        xQueueSend(s_chan_pool, &idx, 0);
        claimed_ok = true;
        log_printf(TAG, "Claimed USB Printer IF %u alt %u (OUT=0x%02X 2x8KB ping-pong, IN=0x%02X)",
                   s_chan.intf_num, s_chan.alt_setting, s_chan.ep_out, s_chan.ep_in);
      } else {
        log_printf(TAG, "Failed to alloc double-buffered Bulk OUT transfers");
        s_chan.valid = false;
      }
    } else {
      log_printf(TAG, "Cannot claim USB Printer IF %u: %s", s_chan.intf_num, esp_err_to_name(err));
      s_chan.valid = false;
    }
  }

  info.has_raw_printer = claimed_ok;
  info.has_ipp_usb = claimed_ok;
  info.ipp_channel_count = claimed_ok ? 1 : 0;

  if (xSemaphoreTake(s_info_mtx, pdMS_TO_TICKS(200)) == pdTRUE) {
    s_info = info;
    xSemaphoreGive(s_info_mtx);
  }

  s_connected = true;
  if (claimed_ok) {
    log_printf(TAG, "Printer READY on IF %u (PWG_RASTER 1-way Bulk OUT)", s_chan.intf_num);
  } else {
    log_printf(TAG, "WARNING: No USB Printer (07/01/02) interface found! (%s)", info.iface_summary);
  }

  if (s_event_cb) s_event_cb(true);
}

static void client_event_cb(const usb_host_client_event_msg_t *msg, void *arg) {
  (void)arg;
  if (msg->event == USB_HOST_CLIENT_EVENT_NEW_DEV) {
    open_new_device(msg->new_dev.address);
  } else if (msg->event == USB_HOST_CLIENT_EVENT_DEV_GONE) {
    teardown_device();
    if (s_pending_addr) {
      uint8_t next = s_pending_addr;
      s_pending_addr = 0;
      open_new_device(next);
    }
  }
}

static void usb_lib_task(void *arg) {
  (void)arg;
  while (true) {
    uint32_t flags = 0;
    esp_err_t err = usb_host_lib_handle_events(portMAX_DELAY, &flags);
    if (err == ESP_OK && (flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS)) {
      usb_host_device_free_all();
    }
  }
}

static void usb_client_task(void *arg) {
  (void)arg;
  while (true) {
    usb_host_client_handle_events(s_client, pdMS_TO_TICKS(100));
  }
}

bool usb_ipp_init(usb_ipp_event_cb_t cb) {
  s_event_cb = cb;
  s_info_mtx = xSemaphoreCreateMutex();
  s_ctrl_mtx = xSemaphoreCreateMutex();
  s_ctrl_sem = xSemaphoreCreateBinary();
  s_chan_pool = xQueueCreate(USB_IPP_MAX_CHANNELS, sizeof(int));
  memset(&s_info, 0, sizeof(s_info));
  memset(&s_chan, 0, sizeof(s_chan));

  usb_host_config_t host_cfg = {};
  host_cfg.skip_phy_setup = false;
  host_cfg.intr_flags = ESP_INTR_FLAG_LEVEL1;

  esp_err_t err = usb_host_install(&host_cfg);
  if (err != ESP_OK) {
    log_printf(TAG, "usb_host_install failed: %s", esp_err_to_name(err));
    return false;
  }

  usb_host_client_config_t client_cfg = {};
  client_cfg.is_synchronous = false;
  client_cfg.max_num_event_msg = 8;
  client_cfg.async.client_event_callback = client_event_cb;
  client_cfg.async.callback_arg = nullptr;

  err = usb_host_client_register(&client_cfg, &s_client);
  if (err != ESP_OK) {
    log_printf(TAG, "usb_host_client_register failed: %s", esp_err_to_name(err));
    return false;
  }

  xTaskCreatePinnedToCore(usb_lib_task, "usb_lib", 4096, nullptr, 5, nullptr, 0);
  xTaskCreatePinnedToCore(usb_client_task, "usb_cli", 8192, nullptr, 5, nullptr, 0);
  log_printf(TAG, "USB Host initialized (waiting for HP printer on USB OTG port)");
  return true;
}

bool usb_ipp_is_connected() {
  return s_connected && !s_gone;
}

bool usb_ipp_has_ipp_channels() {
  return s_connected && !s_gone && s_info.has_raw_printer;
}

void usb_ipp_get_info(UsbPrinterInfo *out) {
  if (!out) return;
  if (s_info_mtx && xSemaphoreTake(s_info_mtx, pdMS_TO_TICKS(100)) == pdTRUE) {
    *out = s_info;
    xSemaphoreGive(s_info_mtx);
  } else {
    memset(out, 0, sizeof(*out));
  }
}

int usb_ipp_acquire(uint32_t timeout_ms) {
  if (!s_chan_pool || !usb_ipp_has_ipp_channels()) return -1;
  int ch = -1;
  if (xQueueReceive(s_chan_pool, &ch, pdMS_TO_TICKS(timeout_ms)) == pdTRUE) {
    if (s_gone || !s_chan.valid) {
      xQueueSend(s_chan_pool, &ch, 0);
      return -1;
    }
    return ch;
  }
  return -1;
}

void usb_ipp_release(int ch) {
  if (!s_chan_pool || ch < 0) return;
  xQueueSend(s_chan_pool, &ch, 0);
}

static void reset_out_slots_idle() {
  if (!s_chan.out_free_q || s_chan.out_inflight_cnt > 0) return;
  xQueueReset(s_chan.out_free_q);
  for (uint8_t i = 0; i < OUT_NUM_XFERS; i++) {
    xQueueSend(s_chan.out_free_q, &i, 0);
  }
  s_chan.out_err_status = USB_TRANSFER_STATUS_COMPLETED;
}

void usb_ipp_stream_abort(int ch_idx) {
  if (ch_idx != 0 || !s_chan.valid) return;
  if (s_chan.out_inflight_cnt > 0 && s_dev) {
    abort_endpoint_safe(s_chan.ep_out);
    uint32_t t0 = millis();
    while (s_chan.out_inflight_cnt > 0 && (millis() - t0) < 1500) {
      xSemaphoreTake(s_chan.out_done_sem, pdMS_TO_TICKS(50));
    }
  }
  reset_out_slots_idle();
}

bool usb_ipp_stream_begin(int ch_idx) {
  if (ch_idx != 0 || s_gone || !s_chan.valid || !s_chan.out_free_q) return false;
  if (s_chan.out_inflight_cnt > 0) {
    usb_ipp_stream_abort(ch_idx);
  }
  reset_out_slots_idle();
  return true;
}

// Wait for either a free ping-pong Bulk OUT slot (want_slot != nullptr) OR all in-flight transfers to drain
// (want_slot == nullptr). While stalled >2s, polls EP0 GET_PORT_STATUS to detect mid-job paper-out/fault
// on HP M14-M17 and extends the wait budget up to 180s while staying responsive to cancel_flag (<=250ms).
static UsbStreamStatus wait_stream_ready(int ch_idx, uint8_t *want_slot, volatile bool *cancel_flag) {
  uint32_t t_wait = millis();
  uint32_t last_ep0_ms = 0;
  bool in_fault = false;
  bool fault_logged = false;

  while (true) {
    if (s_gone || !s_chan.valid) return USB_STREAM_ERR;
    if (cancel_flag && *cancel_flag) {
      usb_ipp_stream_abort(ch_idx);
      return USB_STREAM_CANCELED;
    }
    if (s_chan.out_err_status != USB_TRANSFER_STATUS_COMPLETED) {
      usb_transfer_status_t st = s_chan.out_err_status;
      log_printf(TAG, "OUT stream error status=%d", (int)st);
      usb_ipp_stream_abort(ch_idx);
      return USB_STREAM_ERR;
    }

    if (want_slot) {
      if (xQueueReceive(s_chan.out_free_q, want_slot, pdMS_TO_TICKS(250)) == pdTRUE) {
        if (in_fault) {
          uint8_t ps = 0x18;
          usb_ipp_get_port_status(&ps);
          log_printf(TAG, "HP M15a resumed after pause (port=0x%02X)", ps);
        }
        return USB_STREAM_OK;
      }
    } else {
      if (s_chan.out_inflight_cnt <= 0) {
        if (s_chan.out_err_status != USB_TRANSFER_STATUS_COMPLETED) {
          usb_ipp_stream_abort(ch_idx);
          return USB_STREAM_ERR;
        }
        if (in_fault) {
          uint8_t ps = 0x18;
          usb_ipp_get_port_status(&ps);
          log_printf(TAG, "HP M15a resumed and finished page (port=0x%02X)", ps);
        }
        return USB_STREAM_OK;
      }
      xSemaphoreTake(s_chan.out_done_sem, pdMS_TO_TICKS(250));
    }

    uint32_t now = millis();
    uint32_t elapsed = now - t_wait;
    if (elapsed >= 2000u && (last_ep0_ms == 0 || (now - last_ep0_ms) >= 1500u)) {
      last_ep0_ms = now;
      uint8_t ps = 0x18;
      if (usb_ipp_get_port_status(&ps)) {
        bool fault = ((ps & 0x20) != 0) || ((ps & 0x08) == 0);
        if (fault && !fault_logged) {
          fault_logged = true;
          in_fault = true;
          log_printf(TAG, "HP M15a %s mid-job (port=0x%02X) — waiting up to %us for reload...",
                     (ps & 0x20) ? "OUT OF PAPER" : "PRINTER ERROR", ps,
                     (unsigned)(STREAM_FAULT_TIMEOUT_MS / 1000u));
        } else if (!fault && in_fault) {
          in_fault = false;
          log_printf(TAG, "HP M15a fault cleared (port=0x%02X) — continuing...", ps);
        }
      }
    }

    uint32_t budget = (in_fault || fault_logged) ? STREAM_FAULT_TIMEOUT_MS : STREAM_BUSY_TIMEOUT_MS;
    if (elapsed >= budget) {
      log_printf(TAG, "OUT stream timeout (%us, fault=%d), aborting EP 0x%02X",
                 (unsigned)(elapsed / 1000u), in_fault ? 1 : 0, s_chan.ep_out);
      usb_ipp_stream_abort(ch_idx);
      return USB_STREAM_ERR;
    }
  }
}

UsbStreamStatus usb_ipp_stream_write(int ch_idx, const uint8_t *data, size_t len, volatile bool *cancel_flag) {
  if (ch_idx != 0 || !data) return USB_STREAM_ERR;
  if (len == 0) return USB_STREAM_OK;
  if (s_gone || !s_chan.valid || !s_chan.out_free_q) return USB_STREAM_ERR;

  size_t off = 0;
  while (off < len) {
    uint8_t slot = 0;
    UsbStreamStatus ws = wait_stream_ready(ch_idx, &slot, cancel_flag);
    if (ws != USB_STREAM_OK) return ws;

    // Re-check error status right after acquiring slot
    if (s_chan.out_err_status != USB_TRANSFER_STATUS_COMPLETED) {
      xQueueSend(s_chan.out_free_q, &slot, 0);
      usb_ipp_stream_abort(ch_idx);
      return USB_STREAM_ERR;
    }

    size_t chunk = len - off;
    if (chunk > OUT_BUF_SIZE) chunk = OUT_BUF_SIZE;

    usb_transfer_t *xfer = s_chan.out_xfer[slot];
    memcpy(xfer->data_buffer, data + off, chunk);
    xfer->num_bytes = chunk;
    xfer->timeout_ms = 0; // Managed dynamically by wait_stream_ready (cancel + paper-out aware)
    __sync_fetch_and_add(&s_chan.out_inflight_cnt, 1);

    esp_err_t err = usb_host_transfer_submit(xfer);
    if (err != ESP_OK) {
      __sync_fetch_and_sub(&s_chan.out_inflight_cnt, 1);
      xQueueSend(s_chan.out_free_q, &slot, 0);
      log_printf(TAG, "OUT ping-pong submit failed: %s", esp_err_to_name(err));
      usb_ipp_stream_abort(ch_idx);
      return USB_STREAM_ERR;
    }
    off += chunk;
  }
  return USB_STREAM_OK;
}

UsbStreamStatus usb_ipp_stream_flush(int ch_idx, volatile bool *cancel_flag) {
  if (ch_idx != 0 || s_gone || !s_chan.valid) return USB_STREAM_ERR;
  return wait_stream_ready(ch_idx, nullptr, cancel_flag);
}

int usb_ipp_write(int ch_idx, const uint8_t *data, size_t len, uint32_t timeout_ms) {
  if (ch_idx != 0 || !data) return -1;
  if (len == 0) return 0;
  if (s_gone || !s_chan.valid || !s_chan.out_free_q) return -1;

  if (!usb_ipp_stream_begin(ch_idx)) return -1;

  size_t sent = 0;
  while (sent < len) {
    if (s_gone) return -1;
    uint8_t slot = 0;
    if (xQueueReceive(s_chan.out_free_q, &slot, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) {
      usb_ipp_stream_abort(ch_idx);
      return -1;
    }
    size_t chunk = len - sent;
    if (chunk > OUT_BUF_SIZE) chunk = OUT_BUF_SIZE;

    xSemaphoreTake(s_chan.out_done_sem, 0);
    usb_transfer_t *xfer = s_chan.out_xfer[slot];
    memcpy(xfer->data_buffer, data + sent, chunk);
    xfer->num_bytes = chunk;
    xfer->timeout_ms = timeout_ms;
    __sync_fetch_and_add(&s_chan.out_inflight_cnt, 1);

    esp_err_t err = usb_host_transfer_submit(xfer);
    if (err != ESP_OK) {
      __sync_fetch_and_sub(&s_chan.out_inflight_cnt, 1);
      xQueueSend(s_chan.out_free_q, &slot, 0);
      log_printf(TAG, "OUT submit failed: %s", esp_err_to_name(err));
      return -1;
    }

    uint32_t t0 = millis();
    while (s_chan.out_inflight_cnt > 0) {
      uint32_t el = millis() - t0;
      if (el >= timeout_ms + 500u) {
        log_printf(TAG, "OUT timeout (%u ms), aborting EP 0x%02X", timeout_ms, s_chan.ep_out);
        usb_ipp_stream_abort(ch_idx);
        return -1;
      }
      xSemaphoreTake(s_chan.out_done_sem, pdMS_TO_TICKS(100));
    }

    if (s_chan.out_err_status != USB_TRANSFER_STATUS_COMPLETED) {
      log_printf(TAG, "OUT error status=%d", (int)s_chan.out_err_status);
      usb_ipp_stream_abort(ch_idx);
      return -1;
    }
    sent += chunk;
  }
  return (int)sent;
}

int usb_ipp_pjl_query(int ch_idx, const char *pjl_cmd, char *reply_out, size_t reply_cap, uint32_t timeout_ms) {
  if (ch_idx != 0 || !pjl_cmd || !reply_out || reply_cap < 2) return -1;
  reply_out[0] = '\0';
  if (s_gone || !s_chan.valid || !s_chan.in_xfer || !s_chan.ep_in) return -1;

  char req[256];
  int rlen = snprintf(req, sizeof(req), "\x1b%%-12345X%s\r\n\x1b%%-12345X", pjl_cmd);
  if (rlen <= 0 || rlen >= (int)sizeof(req)) return -1;

  if (usb_ipp_write(ch_idx, (const uint8_t *)req, (size_t)rlen, 2000) != rlen) {
    return -1;
  }

  size_t total = 0;
  uint32_t deadline = millis() + timeout_ms;
  while (!s_gone && total + 1 < reply_cap) {
    int32_t rem = (int32_t)(deadline - millis());
    if (rem <= 0) break;

    xSemaphoreTake(s_chan.in_sem, 0);
    s_chan.in_xfer->num_bytes = IN_BUF_SIZE;
    s_chan.in_xfer->timeout_ms = (uint32_t)rem;
    s_chan.in_inflight = true;

    esp_err_t err = usb_host_transfer_submit(s_chan.in_xfer);
    if (err != ESP_OK) {
      s_chan.in_inflight = false;
      return -1;
    }

    uint32_t wait_ms = (uint32_t)rem < 30 ? 30 : (uint32_t)rem;
    if (xSemaphoreTake(s_chan.in_sem, pdMS_TO_TICKS(wait_ms)) != pdTRUE) {
      abort_endpoint_safe(s_chan.ep_in);
      xSemaphoreTake(s_chan.in_sem, pdMS_TO_TICKS(500));
      break;
    }

    if (s_chan.in_status != USB_TRANSFER_STATUS_COMPLETED) {
      if (s_chan.in_status == USB_TRANSFER_STATUS_OVERFLOW || s_chan.in_status == USB_TRANSFER_STATUS_STALL) {
        abort_endpoint_safe(s_chan.ep_in);
      }
      if (total > 0) break;
      return -(int)s_chan.in_status;
    }

    int got = s_chan.in_actual;
    if (got == 0) {
      vTaskDelay(pdMS_TO_TICKS(10));
      continue;
    }
    size_t cp = (size_t)got;
    if (total + cp >= reply_cap) cp = reply_cap - 1 - total;
    memcpy(reply_out + total, s_chan.in_xfer->data_buffer, cp);
    total += cp;
    reply_out[total] = '\0';

    // PJL replies terminate with Form Feed (0x0C) or short packet (< 64 B)
    if (memchr(s_chan.in_xfer->data_buffer, 0x0C, (size_t)got) != nullptr || got < (int)IN_BUF_SIZE) {
      break;
    }
  }
  return (int)total;
}

bool usb_ipp_get_port_status(uint8_t *status_out) {
  if (!s_dev || s_gone || !s_has_devid_intf) return false;
  uint8_t st = 0;
  size_t got = 0;
  uint8_t req = USB_BM_REQUEST_TYPE_DIR_IN | USB_BM_REQUEST_TYPE_TYPE_CLASS |
                USB_BM_REQUEST_TYPE_RECIP_INTERFACE;
  if (submit_ctrl(req, PRN_REQ_GET_PORT_STATUS, 0, s_devid_intf, 1, &st, &got, 1500) == ESP_OK && got >= 1) {
    if (status_out) *status_out = st;
    if (xSemaphoreTake(s_info_mtx, pdMS_TO_TICKS(100)) == pdTRUE) {
      s_info.port_status = st;
      xSemaphoreGive(s_info_mtx);
    }
    return true;
  }
  return false;
}

bool usb_ipp_soft_reset() {
  if (!s_dev || s_gone || !s_has_devid_intf) return false;
  uint8_t req = USB_BM_REQUEST_TYPE_DIR_OUT | USB_BM_REQUEST_TYPE_TYPE_CLASS |
                USB_BM_REQUEST_TYPE_RECIP_INTERFACE;
  return submit_ctrl(req, PRN_REQ_SOFT_RESET, 0, s_devid_intf, 0, nullptr, nullptr, 2000) == ESP_OK;
}

void usb_ipp_post_attach_setup() {
  if (!s_dev || s_gone || !s_has_devid_intf) return;

  // 1) Read IEEE 1284 Device ID over EP0
  uint8_t *idbuf = (uint8_t *)malloc(512);
  if (idbuf) {
    size_t got = 0;
    uint8_t req = USB_BM_REQUEST_TYPE_DIR_IN | USB_BM_REQUEST_TYPE_TYPE_CLASS |
                  USB_BM_REQUEST_TYPE_RECIP_INTERFACE;
    uint16_t wIndex = ((uint16_t)s_devid_intf << 8) | s_devid_alt;
    if (submit_ctrl(req, PRN_REQ_GET_DEVICE_ID, 0, wIndex, 512, idbuf, &got, 2000) == ESP_OK && got > 2) {
      uint16_t decl_len = ((uint16_t)idbuf[0] << 8) | idbuf[1];
      size_t slen = got - 2;
      if (decl_len >= 2 && (size_t)(decl_len - 2) < slen) slen = decl_len - 2;
      if (slen >= sizeof(s_info.ieee1284_id)) slen = sizeof(s_info.ieee1284_id) - 1;
      if (xSemaphoreTake(s_info_mtx, pdMS_TO_TICKS(200)) == pdTRUE) {
        memcpy(s_info.ieee1284_id, idbuf + 2, slen);
        s_info.ieee1284_id[slen] = '\0';
        xSemaphoreGive(s_info_mtx);
      }
      log_printf(TAG, "IEEE 1284 ID (%u B): %.*s", (unsigned)slen, (int)slen, (const char *)(idbuf + 2));
    }
    free(idbuf);
  }

  // 2) Query initial USB Port Status over EP0
  uint8_t ps = 0;
  if (usb_ipp_get_port_status(&ps)) {
    log_printf(TAG, "USB Port Status: 0x%02X (PaperEmpty=%d Online=%d NoErr=%d)",
               ps, (ps & 0x20) ? 1 : 0, (ps & 0x10) ? 1 : 0, (ps & 0x08) ? 1 : 0);
  }
}

#pragma once

#include <Arduino.h>
#include <stdint.h>
#include <stddef.h>

#define USB_IPP_MAX_CHANNELS 1

struct UsbPrinterInfo {
  bool connected;
  bool has_ipp_usb;      // true when USB printer print channel (IF 0) is ready
  bool has_raw_printer;  // true when class 07/01/01 or 07/01/02 is claimed
  uint16_t vid;
  uint16_t pid;
  uint8_t ipp_channel_count;
  uint8_t port_status;   // USB Printer GET_PORT_STATUS byte (0x18 = Online & OK)
  char manufacturer[64];
  char product[64];
  char serial[64];
  char ieee1284_id[512];
  char iface_summary[256];
};

typedef void (*usb_ipp_event_cb_t)(bool connected);

bool usb_ipp_init(usb_ipp_event_cb_t cb);
bool usb_ipp_is_connected();
bool usb_ipp_has_ipp_channels();
void usb_ipp_get_info(UsbPrinterInfo *out);

// Acquire/release the USB Printer Bulk OUT channel (IF 0, ch=0). Returns -1 on timeout/disconnect.
int usb_ipp_acquire(uint32_t timeout_ms);
void usb_ipp_release(int ch);

// Streaming Bulk OUT result codes (ping-pong double-buffered DMA + mid-job EP0 paper-out monitor)
enum UsbStreamStatus : int {
  USB_STREAM_OK = 0,
  USB_STREAM_ERR = -1,
  USB_STREAM_CANCELED = -2
};

// 1-way synchronous Bulk OUT write to IF 0 (for short PJL commands). Returns bytes written or -1 on error.
int usb_ipp_write(int ch, const uint8_t *data, size_t len, uint32_t timeout_ms);

// High-throughput double-buffered (2x8 KB ping-pong) Bulk OUT streaming for HP M14-M17.
// Monitors EP0 GET_PORT_STATUS when stalled (>2s) to detect mid-job paper-out/fault and wait up to 180s.
// Responds to cancel_flag within <=250 ms by aborting in-flight Bulk OUT transfers.
bool usb_ipp_stream_begin(int ch);
UsbStreamStatus usb_ipp_stream_write(int ch, const uint8_t *data, size_t len, volatile bool *cancel_flag);
UsbStreamStatus usb_ipp_stream_flush(int ch, volatile bool *cancel_flag);
void usb_ipp_stream_abort(int ch);

// Safe short (<64 B) PJL/PML query over IF 0 Bulk OUT + Bulk IN (0x82).
// Caller must hold `ch` via usb_ipp_acquire(). Returns reply length (>=0), or -1 on error/overflow.
int usb_ipp_pjl_query(int ch, const char *pjl_cmd, char *reply_out, size_t reply_cap, uint32_t timeout_ms = 1200);

// EP0 USB Printer Class GET_PORT_STATUS (bit5=PaperEmpty, bit4=Selected, bit3=NoError).
bool usb_ipp_get_port_status(uint8_t *status_out);

// EP0 USB Printer Class SOFT_RESET.
bool usb_ipp_soft_reset();

// Runs blocking EP0 control transfers (GET_DEVICE_ID, GET_PORT_STATUS)
// safely outside usb_client_task right after attach.
void usb_ipp_post_attach_setup();

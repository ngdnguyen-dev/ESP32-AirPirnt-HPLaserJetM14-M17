# System Architecture & Technical Deep Dive

This document explains how **ESP32-AirPrint-HPLaserJetM14-M17** turns a USB-only **HP LaserJet Pro M14–M17** printer into a fully driverless Wi-Fi AirPrint / IPP Everywhere printer using a single **ESP32-S3**.

---

## 1. Real Hardware Analysis (HP LaserJet Pro M15a — `03F0:BE2A`)

Probing a real **HP LaserJet M15a** (`W2G50A`) exposes the following USB configuration:

| Interface | Alt | Class / Sub / Proto | Endpoints | Role |
| :--- | :---: | :--- | :--- | :--- |
| `IF 0` | `0` | `07/01/02` (USB Printer Bidir) | `OUT 0x01`, `IN 0x82` | **Main print pipe** (`PJL`, `PWG_RASTER`, `URP`) |
| `IF 1` | `0` / `1` | `FF/04/01` / `07/01/04` | `OUT 0x03`, `IN 0x84` | HP LEDM / IPP-over-USB #1 |
| `IF 2` | `0` / `1` | `FF/04/01` / `07/01/04` | `OUT 0x06`, `IN 0x87` | HP LEDM / IPP-over-USB #2 |
| `IF 3` | `0` / `1` | `FF/04/01` / `07/01/04` | `OUT 0x09`, `IN 0x8A` | HP LEDM / IPP-over-USB #3 |

**IEEE 1284 Device ID** (retrieved cleanly via EP0 `GET_DEVICE_ID`):
```text
MFG:HP;CMD:PJL,PML,PWG_RASTER,URP;MDL:HP LaserJet M14-M17;CLS:PRINTER;DES:HP LaserJet M15a;MEM:MEM=259MB;PRN:W2G50A;...
```

**Supported PDL formats** (retrieved via USB 2.0 Hi-Speed `Get-Printer-Attributes` on `IF 1 alt 1` and `@PJL INFO CONFIG` on `IF 0`):
- **`IF 1` (IPP-over-USB):** `application/PCLm` (`flate` compression), `image/pwg-raster` (`sgray_8`, `300x300dpi` & `600x600dpi`), `application/octet-stream`. **No `image/urf`!** (Only the Wi-Fi `M15w` firmware includes `image/urf`; the USB-only `M15a` omits it.)
- **`IF 0` (USB Printer Class):** `PWG_RASTER` (`sgray_8`, `300x300dpi` & `600x600dpi`) and `URP`, wrapped in `@PJL JOB` / `@PJL ENTER LANGUAGE=PWG_RASTER` / `@PJL EOJ`.

---

## 2. Why a Transparent `ipp-usb` Proxy Fails on ESP32-S3

ESP32-S3's integrated DWC2 USB OTG controller operates at **USB 1.1 Full-Speed (12 Mbps, `wMaxPacketSize = 64`)** only.

Hardware testing revealed two blockers for a naive transparent IPP-over-USB proxy:

1. **HP M15a Full-Speed Bulk IN `BBLEER` bug:**
   - EP0 Control IN (`GET_DEVICE_ID`, `GET_PORT_STATUS`) works reliably at Full Speed (even for 237-byte descriptors).
   - Bulk OUT (`ESP32-S3 -> HP M15a`) works reliably for arbitrarily large streams.
   - **Any Bulk IN transfer `>= 64 bytes`** (`IF 0` long PJL replies, and ALL HTTP/IPP responses on `IF 1/2/3`) triggers a babble/packet-size violation from the printer on Full Speed, causing ESP32-S3's DWC2 core to abort with `USB_TRANSFER_STATUS_OVERFLOW` (`status = 5`, `BBLEER`).
2. **Missing `image/urf` support on USB-only M15a:**
   - Apple iPhone / iPad AirPrint sends **`image/urf` (`UNIRAST\0`)** (either `W8` grayscale or `SRGB24` color). Forwarding `image/urf` straight to the M15a is silently ignored or rejected.

---

## 3. Winning Architecture

```mermaid
flowchart LR
    subgraph Clients["Network Clients (Wi-Fi LAN)"]
        IOS["iPhone / iPad / macOS<br/>(AirPrint: image/urf)"]
        WIN["Windows 10/11 & Android<br/>(IPP Everywhere: image/pwg-raster)"]
        WEB["Browser Web UI<br/>(Svelte 5 + pdf.js -> image/urf)"]
    end

    subgraph ESP32["ESP32-S3 Bridge"]
        MDNS["mDNS Advertiser<br/>_ipp._tcp + _universal + _print"]
        HTTP80["HTTP Server :80<br/>Offline Svelte 5 + pdf.js<br/>REST /api/* + Captive Portal"]
        IPP631["Local IPP 2.0 Server :631<br/>RFC 8010/8011, Chunked, 100-Continue, CORS"]
        CONV["Streaming Converter<br/>URF / PWG -> PWG_RASTER sgray_8<br/>(~12 KB RAM, line-by-line)"]
        USB["USB Host Driver (IF 0)<br/>1-way Bulk OUT 0x01<br/>EP0 GET_DEVICE_ID & GET_PORT_STATUS"]
    end

    PRN["HP LaserJet M14-M17<br/>(USB IF 0: PJL + PWG_RASTER)"]

    IOS & WIN & WEB -->|"POST /ipp/print"| IPP631
    WEB <-->|"GET / + /api/*"| HTTP80
    IPP631 --> CONV
    CONV -->|"4 KB Buffered Bulk OUT"| USB
    USB -->|"1-Way USB Bulk OUT"| PRN
    PRN -.->|"EP0 Control Only (No Bulk IN)"| USB
```

### Key Benefits
- **Zero Bulk IN transfers during printing** → 100% immune to the HP M15a Full-Speed `BBLEER` bug.
- **Line-by-line streaming (`~12 KB` heap)** → handles huge 600 dpi multi-page PDFs without needing PSRAM or SD card buffering.
- **Universal compatibility:**
  - Accepts **`image/urf`** (`W8`, `K8`, `SRGB24`, `CMYK32` at `300` or `600` dpi) from iOS, macOS, and the embedded Svelte Web UI.
  - Accepts **`image/pwg-raster`** (`sgray_8`, `black_8`, `black_1`, `srgb_8`, `rgb_8` at `300` or `600` dpi) from Windows Microsoft IPP Class Driver, Android Mopria, and Linux CUPS.
  - Accepts raw PJL passthrough (`\x1b%-12345X...`) via `application/octet-stream`.

---

## 4. Streaming Raster Conversion Details (`urf_to_pwg.cpp`)

### Wire Framing to HP M15a (`IF 0`)
```text
\x1b%-12345X@PJL JOB\r\n
@PJL ENTER LANGUAGE=PWG_RASTER\r\n
RaS2
  [Page 1: 1796-byte PWG 5102.4 header (sgray_8)] + [PackBits RLE lines]
  [Page 2: 1796-byte PWG 5102.4 header (sgray_8)] + [PackBits RLE lines]
  ...
\x1b%-12345X@PJL EOJ\r\n
\x1b%-12345X
```

### Critical PackBits Difference (URF vs. PWG 5102.4)
- **Apple URF (`UNIRAST\0`)** uses `0x80` (`128`) as *"fill remaining pixels of the line with white"*.
- **PWG Raster 5102.4 (`RaS2`)** does **NOT** define `0x80` as fill-to-white:
  - `0..127` (`count - 1`): repeat the next pixel `1..128` times.
  - `129..255` (`257 - count`): copy `2..128` literal pixels.
  - Emitting `0x80` into a PWG Raster stream corrupts decoding on HP printers! `pwg_encode_gray8_row()` strictly emits only `0..127` and `129..255`.

### 1796-Byte PWG Page Header Key Fields (`sgray_8`)
| Offset | Size | Field | Value |
| :---: | :---: | :--- | :--- |
| `0` | 64 | `MediaClass` | `"PwgRaster"` |
| `276` | 8 | `HWResolution` | `[dpi, dpi]` (`300` or `600`) |
| `340` | 4 | `NumCopies` | `1` (`CP1`: clients repeat pages for copies) |
| `352` | 8 | `PageSize` | `[pt_w, pt_h]` (e.g. `[595, 842]` for A4) |
| `372` | 4 | `cupsWidth` | Pixel width (e.g. `4961` @ 600 dpi A4) |
| `376` | 4 | `cupsHeight` | Pixel height (e.g. `7016` @ 600 dpi A4) |
| `384` | 4 | `cupsBitsPerColor` | `8` |
| `388` | 4 | `cupsBitsPerPixel` | `8` |
| `392` | 4 | `cupsBytesPerLine` | `cupsWidth` |
| `396` | 4 | `cupsColorOrder` | `0` (`CUPS_ORDER_CHUNKED`) |
| `400` | 4 | `cupsColorSpace` | `18` (`CUPS_CSPACE_SW` — sGray, `0xFF`=white, `0x00`=black) |
| `420` | 4 | `cupsNumColors` | `1` |
| `452` | 4 | `TotalPageCount` | Page count from URF header or `0` (streaming) |
| `456` | 4 | `CrossFeedTransform` | `1` |
| `460` | 4 | `FeedTransform` | `1` |
| `480` | 4 | `AlternatePrimary` | `0x00FFFFFF` |
| `484` | 4 | `PrintQuality` | `3` (Draft) / `4` (Normal) / `5` (High) |
| `1732` | 64 | `cupsPageSizeName` | `iso_a4_210x297mm`, `na_letter_8.5x11in`, `iso_a5_148x210mm`, `iso_a6_105x148mm` |

---

## 5. Local AirPrint IPP 2.0 Server (`ipp_proxy.cpp`)

Runs on **TCP port `631`** with up to 4 concurrent FreeRTOS worker tasks (`16 KB` stack each):
- **HTTP/1.1 Transport:** `Keep-Alive`, `Content-Length`, `Transfer-Encoding: chunked`, `Expect: 100-continue`, and full CORS (`OPTIONS` + `Access-Control-Allow-Origin: *`) for browser printing from port `80`.
- **Supported IPP 2.0 Operations:**
  - `0x000B` `Get-Printer-Attributes` (including RFC 8010 `media-col-default`, `media-col-ready`, `media-col-database` with 4.23 mm HP margins, `urf-supported`, `pwg-raster-document-*`)
  - `0x0004` `Validate-Job`
  - `0x0005` `Create-Job`
  - `0x0006` `Send-Document` (streaming)
  - `0x0002` `Print-Job` (streaming)
  - `0x0008` `Cancel-Job` (gracefully pads remaining lines white & sends `@PJL EOJ`)
  - `0x0009` `Get-Job-Attributes`
  - `0x000A` `Get-Jobs`
  - `0x003C` `Identify-Printer`

---

## 6. mDNS Service Advertisement (`airprint_mdns.cpp`)

Advertises on port `631`:
- Service: `_ipp._tcp`
- Subtypes: **`_universal._sub._ipp._tcp`** (required for iOS/iPadOS AirPrint) and **`_print._sub._ipp._tcp`** (required for macOS, Android Mopria, Windows 10/11, CUPS)
- Key TXT records:
  - `rp=ipp/print`
  - `pdl=image/urf,image/pwg-raster,application/octet-stream`
  - `URF=V1.4,W8,SRGB24,CP1,RS300-600,DM1,PQ4`
  - `Color=F`, `Duplex=F`, `Copies=T`, `PaperMax=legal-A4`, `Scan=F`, `Fax=F`
  - `UUID=45535033-3253-4300-8000-<6-byte-eFuse-MAC>`

---

## 7. Web UI REST API (`web_ui.cpp`, port 80)

| Endpoint | Method | Purpose |
| :--- | :---: | :--- |
| `/` | `GET` | Offline Svelte 5 + `pdf.js` Web App (gzipped `PROGMEM` assets + ETag caching) |
| `/api/state` | `GET` | Live printer status, USB descriptors, EP0 port status, active/recent jobs, Wi-Fi info, heap & uptime |
| `/api/scan` | `GET` | Scan nearby 2.4 GHz Wi-Fi networks |
| `/api/config` | `POST` | Save Wi-Fi SSID/password, AirPrint name, and `.local` hostname to NVS Flash & reboot |
| `/api/rgb` | `POST` | Live-update & save onboard WS2812 RGB LED settings (`mode`, `brightness`, `color`, `pin`, `c_*`, `preview`, `reset_colors`, `save`) |
| `/api/toner` | `POST` | Calibrate / refill smart toner meter (`action=refill|refresh|clear`, `percent`, `yield`) backed by 28-byte `@PJL INFO PAGECOUNT` |
| `/api/identify` | `POST` | Trigger bright white Identify flash on the onboard RGB LED |
| `/api/probe` | `POST` | Re-read IEEE 1284 ID + EP0 USB port status & refresh mDNS |
| `/api/testprint` | `POST` | Print a crisp low-toner A4 600 dpi `PWG_RASTER` test page directly over `IF 0` |
| `/api/usbreset` | `POST` | Full soft printer recovery: EP0 `SOFT_RESET` + `@PJL EOJ` + `@PJL RESET` + live status re-probe (`GET_PORT_STATUS` & `PAGECOUNT`) |
| `/api/ota` | `POST` | Multipart Web OTA firmware update (`hp_airprint_s3.ino.bin`), verifies ESP32-S3 `0xE9` + `chip_id=0x0009` + `esp_app_desc_t` magic, flashes inactive OTA slot (`app0` ↔ `app1`) & reboots |
| `/api/ota/github` | `POST` | Start background HTTPS 1-click OTA directly from official GitHub Releases `.bin` (strictly restricted to `OTA_GITHUB_REPO` URLs, follows 302 CDN redirects, validates ESP32-S3 app header before flashing) |
| `/api/ota/status` | `GET` | Poll live background GitHub OTA progress (`state`, `written`, `total`, `percent`, `message`) |
| `/api/logs` | `GET` | Read circular live diagnostic log buffer |
| `/api/logs/clear` | `POST` | Clear live diagnostic logs |
| `/api/reboot` | `POST` | Soft-reboot ESP32-S3 |

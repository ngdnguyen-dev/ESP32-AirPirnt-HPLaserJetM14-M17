# Build & Flashing Guide

Pre-packed gzipped Web UI assets (`web_assets.h` / `web_assets.cpp`) are already included inside `firmware/hp_airprint_s3/`, so **you do NOT need Node.js** if you just want to compile and flash the firmware!

---

## Prerequisites

- **Board:** ESP32-S3 DevKit with dual USB-C ports (one **UART/COM** port for flashing/power and one **USB/OTG** port for the printer — e.g. ESP32-S3-N16R8 or ESP32-S3-N8R2, minimum **4 MB Flash**).
- **ESP32 Arduino Core:** `esp32:esp32` **v3.x** (tested on **v3.1.3** / ESP-IDF v5.3).
- **USB OTG Cable:** USB-C Male to USB-A Female OTG adapter + standard USB-A to USB-B printer cable (or direct USB-C to USB-B cable).
- **Power:** Supply clean 5V (>= 1A) through the ESP32-S3 **UART/COM** port (or 5V pin). Note that HP LaserJet printers are self-powered from AC mains and draw negligible VBUS current, though the ESP32-S3 board still needs 5V present on the OTG VBUS pin for the printer to detect USB connection (most dual-USB ESP32-S3 DevKits bridge `5V_IN -> USB_OTG_VBUS` via a jumper or solder pad labeled `USB-OTG` / `5V-IN` — verify 5V is enabled on the OTG port!).

---

## Option 1: Flash with `arduino-cli` (Recommended — Fastest)

### 1. Install ESP32 Core (one-time)
```bash
arduino-cli config init
arduino-cli config add board_manager.additional_urls https://espressif.github.io/arduino-esp32/package_esp32_index.json
arduino-cli core update-index
arduino-cli core install esp32:esp32
```

### 2. Compile & Upload
Replace `COM9` (Windows) or `/dev/ttyUSB0` (Linux/macOS) with your ESP32-S3 UART port:

```bash
arduino-cli compile \
  --fqbn "esp32:esp32:esp32s3:USBMode=default,CDCOnBoot=default,PartitionScheme=min_spiffs" \
  firmware/hp_airprint_s3

arduino-cli upload \
  -p COM9 \
  --fqbn "esp32:esp32:esp32s3:USBMode=default,CDCOnBoot=default,PartitionScheme=min_spiffs" \
  firmware/hp_airprint_s3
```

### Windows One-Command Helper (`flash.ps1`)
```powershell
cd firmware\hp_airprint_s3
.\flash.ps1 -Port COM9
```

---

## Option 2: Flash with Arduino IDE 2.x

1. Install **esp32 by Espressif Systems** (`3.x`) from **Boards Manager**.
2. Open `firmware/hp_airprint_s3/hp_airprint_s3.ino`.
3. Configure **Tools**:
   - **Board:** `ESP32S3 Dev Module`
   - **Partition Scheme:** `Minimal SPIFFS (1.9MB APP with OTA/190KB SPIFFS)` *(required! Firmware + full offline Svelte + `pdf.js` Web UI is ~1.65 MB)*
   - **USB Mode:** `Hardware CDC and JTAG` (`default`)
   - **USB CDC On Boot:** `Disabled` (`default` — keeps USB OTG free for USB Host mode!)
   - **Upload Speed:** `921600`
   - **Port:** Select the **UART/CH343/CP2102 COM port** (NOT the OTG port).
4. Click **Upload**.

> **Important:** `USB CDC On Boot` must be **Disabled** (`default`) because the ESP32-S3 native USB-OTG peripheral is switched into **USB Host mode** to drive the HP printer. Serial logs (`115200 baud`) go out on the board's dedicated UART port.

---

## Option 3: Modifying & Rebuilding the Svelte 5 Web UI

If you edit anything under `web/src/`:

```bash
# 1. Install dependencies & type-check
cd web
npm install
npm run check

# 2. Build production bundle into web/dist/
npm run build

# 3. Gzip & pack into firmware/hp_airprint_s3/web_assets.h & .cpp
cd ..
python scripts/pack_web.py
```

Then recompile and upload `firmware/hp_airprint_s3` using Option 1 or Option 2.

---

## Bench Testing via Serial Monitor (115200 baud)

While the ESP32-S3 UART port is connected to your PC and the HP printer is plugged into the USB OTG port:
- You should see:
  ```text
  [USB] Attached USB 03F0:BE2A "HP" "HP LaserJet M14-M17" ...
  [USB] Claimed USB Printer IF 0 alt 0 (1-way Bulk OUT=0x01)
  [USB] IEEE 1284 ID (...): ...DES:HP LaserJet M15a...
  [USB] USB Port Status: 0x18 (PaperEmpty=0 Online=1 NoErr=1)
  [IPP] Printer ready: "HP LaserJet M15a" (IF0 PWG_RASTER 300/600dpi sgray_8, port=0x18, state=none)
  ```
- Type **`t`** in Serial Monitor (or **double-press the `BOOT` button (GPIO 0)**) to print an immediate A4 600 dpi `PWG_RASTER` test page directly from the ESP32-S3.
- **Hold the `BOOT` button (GPIO 0) for 5 seconds** to erase saved Wi-Fi credentials and reboot into AP setup mode (`HP-AirPrint-Setup`).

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
  --fqbn "esp32:esp32:esp32s3:USBMode=default,CDCOnBoot=default,PartitionScheme=min_spiffs,PSRAM=opi" \
  firmware/hp_airprint_s3

arduino-cli upload \
  -p COM9 \
  --fqbn "esp32:esp32:esp32s3:USBMode=default,CDCOnBoot=default,PartitionScheme=min_spiffs,PSRAM=opi" \
  firmware/hp_airprint_s3
```

### Windows One-Command Helper (`flash.ps1`)
```powershell
cd firmware\hp_airprint_s3
.\flash.ps1 -Port COM9
```

To export a `.ino.bin` file for **Web OTA** updates (no USB cable needed):
```powershell
cd firmware\hp_airprint_s3
.\flash.ps1 -ExportBin
# Output: firmware\hp_airprint_s3\build\hp_airprint_s3.ino.bin
```

---

## Option 2: Update Over Wi-Fi via Web OTA (After Initial Flash)

Because the `min_spiffs` partition scheme reserves **two 1.9 MB OTA slots (`app0` & `app1`)**, all future firmware updates can be done wirelessly right from your browser — without unplugging the ESP32-S3 from the printer!

### 2A. 1-Click Online Update from GitHub Releases (Easiest)
1. Open the Web UI (`http://hp-airprint.local/` or the ESP32-S3 IP) → **Settings** → **Firmware Update (Web OTA)**.
2. The Web UI automatically checks [**GitHub Releases**](https://github.com/ngdnguyen-dev/ESP32-AirPirnt-HPLaserJetM14-M17/releases/latest) (shows a **New** badge in the sidebar whenever a newer version is published), or click **Check for updates**.
3. Click **Update Now (1-Click)**. The ESP32-S3 downloads `hp_airprint_s3.ino.bin` directly over HTTPS, verifies the ESP32-S3 app header, flashes the inactive OTA partition (`app0` ↔ `app1`), preserves all NVS settings (Wi-Fi, printer name, RGB LED colors, toner calibration), reboots automatically, and reloads the page.

### 2B. Manual `.bin` Upload (Works on Offline LANs)
1. Get **`hp_airprint_s3.ino.bin`**:
   - **Pre-built:** Download `hp_airprint_s3.ino.bin` from [**GitHub Releases (Latest)**](https://github.com/ngdnguyen-dev/ESP32-AirPirnt-HPLaserJetM14-M17/releases/latest) (auto-built on every push to `main` via `.github/workflows/release.yml`).
   - **Or build locally with `arduino-cli`:**
     ```bash
     arduino-cli compile \
       --fqbn "esp32:esp32:esp32s3:USBMode=default,CDCOnBoot=default,PartitionScheme=min_spiffs,PSRAM=opi" \
       --output-dir firmware/hp_airprint_s3/build \
       firmware/hp_airprint_s3
     ```
   - **Or Windows PowerShell:** `.\flash.ps1 -ExportBin`
   - **Or Arduino IDE 2.x:** **Sketch → Export Compiled Binary** (`Ctrl+Alt+S`)
2. In **Settings → Firmware Update (Web OTA)**, select **`hp_airprint_s3.ino.bin`** *(do NOT upload `merged.bin` or `bootloader.bin` — the firmware checks the ESP32-S3 app header and safely rejects invalid files)* and click **Upload & Update**.

> **First-time USB flash without installing `arduino-cli`?** Download **`hp_airprint_s3.ino.merged.bin`** from Releases and flash it at address `0x0`:
> ```bash
> esptool.py --chip esp32s3 --port COM9 --baud 921600 write_flash 0x0 hp_airprint_s3.ino.merged.bin
> ```

---

## Option 3: Flash with Arduino IDE 2.x

1. Install **esp32 by Espressif Systems** (`3.x`) from **Boards Manager**.
2. Open `firmware/hp_airprint_s3/hp_airprint_s3.ino`.
3. Configure **Tools**:
   - **Board:** `ESP32S3 Dev Module`
   - **PSRAM:** `OPI PSRAM` *(unlocks 8 MB PSRAM on N16R8/N8R8; safely auto-ignored on non-PSRAM boards)*
   - **Partition Scheme:** `Minimal SPIFFS (1.9MB APP with OTA/190KB SPIFFS)` *(required! Firmware + full offline Svelte + `pdf.js` Web UI is ~1.86 MB)*
   - **USB Mode:** `Hardware CDC and JTAG` (`default`)
   - **USB CDC On Boot:** `Disabled` (`default` — keeps USB OTG free for USB Host mode!)
   - **Upload Speed:** `921600`
   - **Port:** Select the **UART/CH343/CP2102 COM port** (NOT the OTG port).
4. Click **Upload**.

> **Important:** `USB CDC On Boot` must be **Disabled** (`default`) because the ESP32-S3 native USB-OTG peripheral is switched into **USB Host mode** to drive the HP printer. Serial logs (`115200 baud`) go out on the board's dedicated UART port.

---

## Option 4: Modifying & Rebuilding the Svelte 5 Web UI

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

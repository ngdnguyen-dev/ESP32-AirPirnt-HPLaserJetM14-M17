# ESP32-S3 AirPrint Bridge for HP LaserJet Pro M14–M17 (M15a)

> **Biến máy in USB HP LaserJet Pro M14–M17 (M14a, M15a, M16a, M17a...) thành máy in Wi-Fi AirPrint & IPP Everywhere hoàn chỉnh — không cần driver, không cần server PC/Raspberry Pi, kèm giao diện Web UI offline đầy đủ tích hợp ngay trên một bo ESP32-S3 duy nhất!**

[![MCU](https://img.shields.io/badge/MCU-ESP32--S3-blue)](#phần-cứng-cần-chuẩn-bị)
[![Protocols](https://img.shields.io/badge/Protocols-AirPrint%20%7C%20IPP%202.0%20%7C%20PWG__RASTER-green)](#kiến-trúc-hoạt-động)
[![Web UI](https://img.shields.io/badge/Web%20UI-Svelte%205%20%2B%20pdf.js%20(Offline)-orange)](#tính-năng-web-ui)
[![Release](https://img.shields.io/github/v/release/ngdnguyen-dev/ESP32-AirPirnt-HPLaserJetM14-M17?label=Firmware%20OTA)](https://github.com/ngdnguyen-dev/ESP32-AirPirnt-HPLaserJetM14-M17/releases/latest)
[![Build](https://github.com/ngdnguyen-dev/ESP32-AirPirnt-HPLaserJetM14-M17/actions/workflows/release.yml/badge.svg)](https://github.com/ngdnguyen-dev/ESP32-AirPirnt-HPLaserJetM14-M17/actions/workflows/release.yml)
[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE)

---

## Tính năng nổi bật

- **In không dây gốc (Driverless) từ mọi thiết bị:**
  - **iPhone / iPad / macOS (Apple AirPrint):** Tự hiện máy in qua mDNS (`_universal._sub._ipp._tcp`), nhận trực tiếp `image/urf` (`W8` & `SRGB24`, `300/600 dpi`).
  - **Windows 10 / 11 (Microsoft IPP Class Driver):** Tự nhận qua Wi-Fi không cần cài driver HP, in trực tiếp `image/pwg-raster`.
  - **Android (Mopria / Default Print Service) & Linux (CUPS):** Tự nhận qua `_print._sub._ipp._tcp`.
- **Dịch raster trực tiếp theo từng dòng (Streaming ~12 KB RAM):**
  - Tự động chuyển `image/urf` (kể cả ảnh màu RGB24) và `image/pwg-raster` (`sgray_8`, `srgb_8`, `black_8`, `black_1`) → **`PJL + PWG_RASTER (sgray_8, 300/600 dpi)`** bơm **1 chiều qua USB `IF 0` Bulk OUT**.
  - **Khắc phục triệt để lỗi phần cứng `BBLEER` (`USB_TRANSFER_STATUS_OVERFLOW`)** khi nối HP LaserJet M15a vào cổng USB Full-Speed (12 Mbps) của ESP32-S3!
- **Web UI Offline đầy đủ (tích hợp sẵn trong Flash ESP32-S3, không cần Internet):**
  - **Printer:** Xem trạng thái máy in thời gian thực (Ready / Printing / Hết giấy / Lỗi), **nút Reset mềm máy in nhanh (`USB SOFT_RESET` + `@PJL EOJ` + `@PJL RESET` + đọc lại trạng thái) tự hiện ngay khi máy báo lỗi**, **đọc bộ đếm trang phần cứng trực tiếp từ máy in (`@PJL INFO PAGECOUNT`, 28 byte — không lỗi `BBLEER`) & theo dõi % mực đen (`CF248A`) tự động đồng bộ lên AirPrint/macOS/Windows**, hỗ trợ **7 khổ giấy (`A4, A5, A6, B5, Letter, C5, DL`)**, in thử trang A4 600 dpi, theo dõi và hủy lệnh in đang chạy.
  - **Files:** Thư viện lưu trữ PDF & ảnh cục bộ trên trình duyệt (IndexedDB), in nhanh chỉ với 1 chạm.
  - **Process (Chỉnh sửa & Photocopy 2 mặt CCCD/CMND):** Chụp/chọn ảnh, tự căn góc & cắt viền tài liệu (perspective crop), xoay, lọc trắng đen/tăng tương phản, **ghép 2 mặt thẻ CCCD/GPLX lên 1 mặt giấy A4**, xuất PDF hoặc in thẳng.
  - **Settings:** Chuyển đổi ngôn ngữ giao diện **Tiếng Việt (đầy đủ dấu) / English**, **giao diện Sáng / Tối / Tự động (Dark / Light / Auto)**, **cài Web UI như ứng dụng di động toàn màn hình (PWA — `manifest.json` + icon cho iPhone & Android)**, quét & cấu hình Wi-Fi 2.4 GHz (Captive Portal `HP-AirPrint-Setup`), đổi tên AirPrint & hostname `.local`, **tự kiểm tra phiên bản mới & cập nhật Firmware 1 chạm trực tiếp từ GitHub Releases (hoặc tải lên thủ công `.ino.bin` khi không có Internet — giữ nguyên Wi-Fi/mực/RGB & tự khởi động lại)**, **điều khiển đèn LED RGB trên mạch (Status / Solid / Breathe / Rainbow / Off, độ sáng, chọn màu tĩnh, tùy chỉnh riêng màu từng trạng thái & lỗi, chọn chân GPIO 48/38 & nháy Identify)**, Reset mềm máy in, xem thông số USB / IEEE 1284 / IPP và **Live Logs** ngay trên trình duyệt.
- **Tiện ích nút cứng `BOOT` (GPIO 0):**
  - Nhấn đúp (`2 lần` trong 0.6s): In ngay 1 trang test A4 600 dpi.
  - Nhấn giữ `5 giây`: Xóa cấu hình Wi-Fi và khởi động lại vào chế độ cài đặt AP (`HP-AirPrint-Setup`).

---

## Máy in tương thích

| Dòng máy in | Trạng thái | Ghi chú |
| :--- | :---: | :--- |
| **HP LaserJet Pro M15a** (`03F0:BE2A`) | Đã kiểm chứng thực tế | Test in thực tế Windows 11, IPP 2.0, Web UI & PWG_RASTER 300/600 dpi |
| **HP LaserJet Pro M14a / M15w / M16a / M17a / M17w** | Tương thích 100% | Chung nền tảng phần cứng & firmware `HP LaserJet M14-M17` (`PJL + PWG_RASTER`) |
| **Các dòng HP LaserJet khác hỗ trợ `PWG_RASTER` qua USB `IF 0`** (M28–M31, M109–M112, M139–M142...) | Tương thích (chỉ phần in) | Firmware không khóa cứng VID/PID, tự đọc IEEE 1284 ID |
| Các máy đời quá cũ chỉ nhận PCL5/PCL6/GDI/ZJS (HP 1020, 1005, P1102...) | Không hỗ trợ | Máy không có bộ giải mã `PWG_RASTER` |

---

## Kiến trúc hoạt động

```mermaid
flowchart LR
    A["iPhone / macOS<br/>(AirPrint: image/urf)"] --> D
    B["Windows / Android<br/>(IPP: image/pwg-raster)"] --> D
    C["Browser Web UI :80<br/>(Svelte 5 + pdf.js)"] --> D

    subgraph ESP32-S3
        D["AirPrint IPP 2.0 Server<br/>Port 631 + mDNS"]
        E["Streaming Converter<br/>URF / PWG -> sgray_8<br/>(~12 KB RAM)"]
        F["USB Host IF 0<br/>1-Way Bulk OUT 0x01<br/>EP0 Device ID & Status"]
        D --> E --> F
    end

    F -->|"PJL + PWG_RASTER (300/600 dpi)"| G["HP LaserJet M14-M17"]
```

> **Tại sao không dùng proxy `ipp-usb` 2 chiều thông thường?**
> Qua đo đạc trực tiếp trên HP LaserJet M15a, máy in USB-only này **không hỗ trợ `image/urf`** và gặp lỗi phần cứng ở tốc độ USB Full-Speed 12 Mbps: mọi gói Bulk IN phản hồi `>= 64 byte` đều gây lỗi `BBLEER` (`USB_TRANSFER_STATUS_OVERFLOW`) trên DWC2 của ESP32-S3. Vì vậy dự án đặt **AirPrint IPP 2.0 Server ngay trên ESP32-S3** và stream 1 chiều `PJL + PWG_RASTER (sgray_8)` ra cổng `IF 0` (`Bulk OUT 0x01`), giúp in cực nhanh, ổn định tuyệt đối và không bao giờ dính `BBLEER`.
>
> Xem phân tích kỹ thuật chi tiết tại [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

---

## Phần cứng cần chuẩn bị

1. **Bo mạch ESP32-S3** loại có **2 cổng USB-C** (`UART/COM` và `USB/OTG`), Flash `>= 4 MB` (khuyên dùng **ESP32-S3-N16R8** hoặc **N8R2**).
2. **Đầu chuyển USB-C OTG** (USB-C đực → USB-A cái) + dây cáp máy in USB-A sang USB-B (hoặc cáp thẳng USB-C sang USB-B).
3. **Nguồn 5V (>= 1A)** cắm vào cổng **`UART/COM`** của ESP32-S3 (đảm bảo bo ESP32-S3 đã nối jumper cấp 5V ra chân VBUS cổng `USB/OTG` — đa số mạch ESP32-S3 DevKitC có sẵn cầu hàn `USB-OTG` / `IN-OUT 5V`).

### Sơ đồ nối dây
```text
[Củ sạc 5V / PC] ──USB-C──> [Cổng UART/COM]  ESP32-S3  [Cổng USB/OTG] ──OTG + Cáp USB-B──> [HP LaserJet M15a]
```

---

## Cài đặt & Nạp Firmware nhanh

### Cách nhanh nhất: Tải sẵn từ GitHub Releases (không cần cài IDE/biên dịch)
Truy cập [**Releases mới nhất**](https://github.com/ngdnguyen-dev/ESP32-AirPirnt-HPLaserJetM14-M17/releases/latest) (tự động build & cập nhật mỗi khi có commit mới nhờ GitHub Actions):
- **Đã có sẵn firmware trên ESP32-S3 (Cập nhật không dây Web OTA):** Tải **`hp_airprint_s3.ino.bin`** → mở Web UI → **Cài đặt → Cập nhật Firmware qua mạng (OTA)** → chọn tệp và bấm **Tải lên & Cập nhật** (giữ nguyên Wi-Fi, tên máy in, đèn RGB và mốc mực).
- **Nạp mới lần đầu qua cáp USB:** Tải **`hp_airprint_s3.ino.merged.bin`** và nạp tại địa chỉ `0x0` bằng `esptool` hoặc Espressif Flash Download Tool.

### Hoặc tự biên dịch từ mã nguồn
Thư mục `firmware/hp_airprint_s3/` đã đóng gói sẵn Web UI (`web_assets.h` / `web_assets.cpp`), bạn chỉ cần biên dịch và nạp luôn — **không cần cài Node.js**:

```bash
arduino-cli compile \
  --fqbn "esp32:esp32:esp32s3:USBMode=default,CDCOnBoot=default,PartitionScheme=min_spiffs" \
  firmware/hp_airprint_s3

arduino-cli upload \
  -p COM9 \
  --fqbn "esp32:esp32:esp32s3:USBMode=default,CDCOnBoot=default,PartitionScheme=min_spiffs" \
  firmware/hp_airprint_s3
```

Hoặc trên Windows chạy nhanh:
```powershell
cd firmware\hp_airprint_s3
.\flash.ps1 -Port COM9
```

> Xem hướng dẫn đầy đủ cho **Arduino IDE 2.x**, **`arduino-cli`** và cách chỉnh sửa/build lại **Svelte 5 Web UI** tại [docs/FLASHING.md](docs/FLASHING.md).

---

## Hướng dẫn sử dụng lần đầu

1. **Cấp nguồn ESP32-S3** và cắm cáp USB từ máy in HP vào cổng **USB OTG** của ESP32-S3.
2. **Kết nối Wi-Fi cấu hình:** Lấy điện thoại/laptop kết nối vào mạng Wi-Fi **`HP-AirPrint-Setup`** (không mật khẩu).
3. **Cài Wi-Fi nhà bạn:** Mở trình duyệt truy cập **`http://192.168.4.1/`** → vào tab **Settings** → bấm **Scan Wi-Fi**, chọn mạng **2.4 GHz**, nhập mật khẩu, đặt tên máy in tùy ý rồi bấm **Save & Reboot**.
4. **In không dây ngay:**
   - **Web UI:** Truy cập `http://hp-airprint.local/` (hoặc IP của ESP32-S3 trong mạng LAN).
   - **iPhone / iPad / Mac:** Mở tài liệu/ảnh → Chia sẻ → **In (Print)** → chọn **`HP LaserJet M15a (ESP32)`**.
   - **Windows 10/11:** Mở **Settings → Bluetooth & devices → Printers & scanners → Add device** → chọn **`HP LaserJet M15a (ESP32)`** (tự nhận `Microsoft IPP Class Driver`, không cần cài driver HP!).
   - **Android:** Mở tài liệu → In → chọn **`HP LaserJet M15a (ESP32)`**.

---

## Cấu trúc thư mục

```text
ESP32-AirPirnt-HPLaserJetM14-M17/
├── firmware/
│   └── hp_airprint_s3/        # Firmware ESP32-S3 (Arduino Core 3.x / ESP-IDF 5.x)
│       ├── hp_airprint_s3.ino # Entry point, Wi-Fi STA/AP, nút BOOT, serial shortcuts
│       ├── usb_ipp.h/.cpp     # USB Host Printer Class IF 0 (1-way Bulk OUT + EP0)
│       ├── urf_to_pwg.h/.cpp  # Bộ dịch streaming image/urf & image/pwg-raster -> sgray_8
│       ├── ipp_proxy.h/.cpp   # AirPrint IPP 2.0 Server nội bộ (port 631, RFC 8010/8011)
│       ├── ipp_probe.h/.cpp   # Đọc IEEE 1284 ID, EP0 Port Status & tạo trang in thử A4
│       ├── airprint_mdns.*    # Quảng bá Bonjour / AirPrint / IPP Everywhere mDNS
│       ├── web_ui.h/.cpp      # HTTP Server (port 80), Captive Portal & REST /api/*
│       ├── web_assets.h/.cpp  # Web UI Svelte 5 + pdf.js đã nén gzip (~589 KB PROGMEM)
│       ├── config_store.*     # Lưu cấu hình Wi-Fi / tên máy in / LED RGB vào NVS Flash
│       ├── rgb_led.h/.cpp     # Điều khiển LED RGB WS2812 (RMT phần cứng, Status/Solid/Breathe/Rainbow/Identify)
│       ├── log_ring.h/.cpp    # Bộ đệm log vòng cho Live Logs trên Web UI
│       └── flash.ps1          # Script PowerShell tự build & nạp nhanh trên Windows
├── web/                       # Mã nguồn giao diện Web UI (Svelte 5 + Vite + pdf.js)
├── scripts/
│   └── pack_web.py            # Script nén gzip web/dist -> firmware/hp_airprint_s3/web_assets.*
├── docs/
│   ├── ARCHITECTURE.md        # Tài liệu kỹ thuật chi tiết USB, PWG_RASTER, IPP 2.0 & API
│   └── FLASHING.md            # Hướng dẫn biên dịch, nạp mạch & rebuild Web UI
├── LICENSE                    # MIT License
└── README.md
```

---

## Xử lý sự cố thường gặp (Troubleshooting)

- **Windows hiện tên máy in nhưng cứ quay `"Connecting"` mãi:**
  Kiểm tra dịch vụ **`Print Spooler`** trên Windows có đang bị tắt không. Mở PowerShell (Administrator) chạy:
  ```powershell
  Set-Service -Name Spooler -StartupType Automatic; Start-Service -Name Spooler
  ```
- **ESP32-S3 không nhận máy in USB:**
  - Đảm bảo cắm máy in vào đúng cổng **`USB/OTG`** (không phải cổng `UART/COM`).
  - Kiểm tra trên bo mạch ESP32-S3 cầu hàn cấp 5V cho cổng OTG (`USB-OTG` / `5V`) đã nối chưa (đo 2 chân nguồn cổng OTG phải có ~5V).
  - Bật nguồn máy in HP trước hoặc tắt/bật lại máy in.
- **Quên mật khẩu Wi-Fi hoặc đổi router:**
  Nhấn giữ nút **`BOOT` (GPIO 0)** trong **5 giây** → ESP32-S3 sẽ xóa Wi-Fi cũ và phát lại Wi-Fi **`HP-AirPrint-Setup`**.
- **In từ điện thoại không thấy máy in:**
  Đảm bảo điện thoại và ESP32-S3 đang cùng 1 mạng LAN (không bật *AP Isolation / Client Isolation* trên router, và ESP32-S3 chỉ hỗ trợ Wi-Fi **2.4 GHz**).

---

## Credits & License

- **Web UI (`web/`)** được tùy biến từ dự án mã nguồn mở [ngxson/esp32-usb-to-airprint](https://github.com/ngxson/esp32-usb-to-airprint) (MIT License, Copyright © 2026 Xuan-Son Nguyen).
- Phát hành theo giấy phép **MIT License** — xem chi tiết tại [LICENSE](LICENSE).

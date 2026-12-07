# MotoMap S3 — ESP32-S3 N16R8 Edition
*Heading-Up Navigation, Offline Maps, Fall Detection & Emergency Zalo SOS*  
*Hệ thống dẫn đường thông minh, bản đồ Offline, cảm biến té ngã & Cảnh báo SOS Zalo*

---

## 🌐 Language / Ngôn ngữ
- [English](#-english)
- [Tiếng Việt](#-tiếng-việt)
- [Architecture & Algorithms (Tiếng Việt)](ARCHITECTURE_AND_ALGORITHMS.md) · [Cloudflare Worker Setup](tools/cloudflare_alert_worker/README.md)

---

# 🇬🇧 English

## 1. Overview
The **MotoMap S3 Edition** is an open-source, automotive-grade navigation and rider safety device engineered for the **ESP32-S3 DevKitC-1 N16R8** microcontroller (**16 MB Quad-SPI Flash, 8 MB Octal-SPI PSRAM**).

Equipped with an onboard GPS receiver, a 6-DoF inertial measurement unit (IMU), an SPI color IPS display, and dual Wi-Fi (AP + Station), MotoMap provides true standalone heading-up turn-by-turn navigation without requiring continuous phone screen operation or high data usage.

```
       +-----------------------------------------------------------+
       |                     M O T O M A P  S 3                    |
       |                                                           |
       |  [NEO-6M GPS] --(UART)--> [ESP32-S3 Dual-Core 240MHz]     |
       |  [MPU-6050 IMU] -(I2C)-->       |       |                 |
       |                                 |       |-(DMA SPI)--> [ST7789 IPS Display]
       |  [Phone Hotspot] <--(Wi-Fi)-----+       |
       |         |                               +-(LittleFS)-> [Web UI & Offline Tiles]
       |         v
       |  [Vercel Serverless Relay]
       |         v
       |  [Cloudflare Worker + KV]
       |         v
       |  [Zalo Bot Platform] ----> [Emergency Relatives' Zalo Chats]
       +-----------------------------------------------------------+
```

---

## 2. Core Features

1. **Heading-Up Navigation:**  
   Smooth real-time rotating map and route canvas aligned with vehicle heading (compass or GPS track). The navigation arrow stays anchored at 12 o'clock while the map rotates fluidly.
2. **Double-Buffering in 8 MB Octal PSRAM:**  
   A 400×400 canvas rendered entirely in PSRAM via DMA SPI at 240 MHz CPU clock. Zero screen flicker, zero Flash degradation.
3. **Proactive Route Tile Pre-Fetching & Offline Maps:**  
   Background worker pre-caches map tiles along upcoming route segments into 6.68 MB LittleFS storage with 3-tier memory caching for uninterrupted navigation in dead zones.
4. **Autonomous Fall Detection & SOS Display Arbitration (FreeRTOS Core 0 + Core 1):**  
   Continuous 6-DoF motion tracking at 50 Hz. If vehicle tilt (Roll/Pitch) exceeds 45° continuously for 5 seconds, Core 1 locks the LCD with a 30 s SOS countdown (`OTA > SOS > Navigation > Idle/Media`). Righting the bike (`< 40°` for 2 s) or holding `GPIO 14` for 3 s cancels the alert and resumes navigation; after 30 s, navigation stops, Zalo SOS is sent, and the `SOS DA GUI` screen stays locked until a 5 s hold or Web clear.
5. **Assisted Origin & Automated Emergency SOS via Zalo Bot:**  
   Supports setting an assisted starting point from the smartphone Web Portal while waiting for NEO-6M GPS lock (auto-handover on first real fix). Emergency alerts package GPS coordinates, speed, heading, and a Google Maps link via Cloudflare Gateway & Vercel Relay.
6. **Modern Collapsible Web Dashboard:**  
   Responsive mobile/desktop web portal featuring a collapsible navigation sidebar, multi-API destination search, assisted origin picker, offline tile downloader, and Developer Mode (real-time IMU diagnostics, Web OTA, and Cloud OTA).
7. **Standby Screen & Dynamic QR Code:**  
   Displays an enlarged high-contrast QR code for instant smartphone connection when connected to Wi-Fi/4G. Reverts to the clean AP standby screen as soon as connection is lost.
8. **Dual-Bank OTA & Cloud HTTPS Updating:**  
   Fail-safe dual-bank architecture (`app0` 4.5 MB, `app1` 4.5 MB) with automatic rollback protection. Supports in-browser Web OTA, LAN ArduinoOTA (port 3232), and remote **Cloud HTTPS OTA** via GitHub Releases or Cloudflare R2 with **SHA-256** verification.

---

## 3. Hardware Pinout & Wiring

| Peripheral | Pin | ESP32-S3 GPIO | Function |
| :--- | :--- | :--- | :--- |
| **ST7789 IPS Display** | SCL / SCK | **GPIO 13** | SPI Clock (FSPI) |
| | SDA / MOSI | **GPIO 12** | SPI Data (FSPI) |
| | RST / RES | **GPIO 11** | Hardware Reset |
| | DC / A0 | **GPIO 10** | Data / Command Selection |
| | CS | **GPIO 9** | Chip Select (CS) |
| | VCC / GND | 3V3 / GND | Power & Ground |
| **NEO-6M GPS Module** | TX | **GPIO 17** | GPS TX -> ESP32-S3 RX (UART1) |
| | RX | **GPIO 18** | GPS RX <- ESP32-S3 TX (UART1) |
| | VCC / GND | 3V3 (or 5V) / GND | Power & Ground |
| **MPU-6050 IMU** | SDA | **GPIO 8** | I2C Data (SDA) |
| | SCL | **GPIO 7** | I2C Clock (SCL) |
| | VCC / GND | 3V3 / GND | Power & Ground |
| **External Button** | Pin 1 | **GPIO 14** | External Pushbutton (Pin 2 connects to GND, active LOW) |

---

## 4. Build and Installation

### Prerequisites
- [PlatformIO Core (CLI)](https://platformio.org/install/cli) or VS Code with PlatformIO IDE extension.
- Python 3.8+.

### Quick Build Script (`build.cmd`)
```cmd
:: 1. Flash firmware (automatically compiles if changed)
.\build.cmd upload

:: 2. Upload Web UI & assets to LittleFS (only needed when modifying files in data/)
.\build.cmd uploadfs

:: 3. Monitor serial logs
.\build.cmd monitor

:: 4. (Optional) Wireless OTA update over Wi-Fi
.\build.cmd ota [ESP32_IP]      :: Flash firmware.bin over ArduinoOTA
.\build.cmd otafs [ESP32_IP]    :: Flash littlefs.bin over ArduinoOTA

:: 5. (Optional) Package Cloud OTA release for GitHub Releases
.\tools\publish_ota_github.ps1 -Version "2.1.2" -Repo "<owner>/<repo>" -IncludeFs -Notes "Release notes"
```

*(Note: Close the Serial Monitor before running `upload` or `uploadfs` to prevent COM port conflicts).*

---

## 5. Web Dashboard Architecture

The Web Server runs locally on ESP32-S3 with a dark-themed responsive interface:
- **Collapsible Sidebar:** Tap the hamburger icon on top-left to toggle between:
  - 🗺️ **Home & Maps:** Hotspot Wi-Fi config, Destination search, Leaflet Map with Retina 512px tiles, turn-by-turn status, offline map downloader, and media/animation uploader.
  - ⚙️ **Settings:** Zalo SOS alert ON/OFF toggle switch, recipient phone numbers, and Developer Mode toggle.
- **Developer Mode Switch:**
  - *Standard Mode (Default):* Clean rider-focused interface hiding debug sensors, gateway credentials, and OTA controls.
  - *Developer Mode (Active):* Unlocks advanced fields for Cloudflare Gateway URL, Bearer Auth Token, diagnostic endpoints (`/api/status`, `/api/imu`, `/api/alert-config`, `/api/ota/info`), **real-time IMU Tilt & Fall Detection monitor**, and in-browser **Web OTA Firmware & Filesystem Updater**.

---

## 6. Zalo SOS Alert Pipeline Setup

### Option 1: Instant Setup (Using Pre-Deployed Gateway)
1. **Link Recipient Phone Number:**  
   Open your Zalo Bot and send:
   ```text
   DK 0901234567
   ```
   The bot will confirm successful linkage.
2. **Configure on Device:**  
   Open the Web Dashboard (`http://192.168.4.1/` -> Settings), enter the registered phone number, and toggle Zalo alert ON.
3. **Test:**  
   Click **Send Test Alert** in Settings or tilt the bike > 45° to verify delivery.

### Option 2: Self-Hosting (Optional for Developers)
- **Cloudflare Worker:** Create a `PHONE_KV` namespace (`npx wrangler kv namespace create PHONE_KV`), set its `id` in `tools/cloudflare_alert_worker/wrangler.toml`, configure secrets, and run `cd tools/cloudflare_alert_worker && npx wrangler deploy` (see [Worker README](tools/cloudflare_alert_worker/README.md)).
- **Vercel Relay:** Set `CLOUDFLARE_WORKER_URL` (pointing to `https://<your-worker>.workers.dev/webhook`) in Vercel Project Environment Variables, then run `cd tools/zalo_relay_vercel && npx vercel --prod`.
- **Webhook Registration:** Access `https://<WORKER_DOMAIN>/api/set-webhook` to link with Zalo Bot Platform.

---

# 🇻🇳 Tiếng Việt

## 1. Giới thiệu tổng quan
**MotoMap S3 Edition** là hệ thống dẫn đường độc lập và cảnh báo an toàn thông minh dành riêng cho xe máy, chạy trên vi điều khiển **ESP32-S3 DevKitC-1 N16R8** (**16 MB Quad-SPI Flash, 8 MB Octal-SPI PSRAM**). Chi tiết kiến trúc xem thêm tại [ARCHITECTURE_AND_ALGORITHMS.md](ARCHITECTURE_AND_ALGORITHMS.md).

Thiết bị tích hợp module định vị vệ tinh GPS, cảm biến đo chuyển động và góc nghiêng 6 trục (IMU), màn hình màu IPS chống lóa, cùng kết nối Wi-Fi kép (vừa phát AP vừa kết nối Hotspot điện thoại), mang đến trải nghiệm dẫn đường từng khúc cua xoay theo hướng xe (Heading-Up) hoàn toàn tự chủ mà không làm nóng máy hay hao pin điện thoại.

---

## 2. Tính năng nổi bật

1. **Bản đồ xoay theo hướng xe (Heading-Up Navigation):**  
   Bản đồ và lộ trình OSRM tự động xoay mượt mà theo góc la bàn / GPS của xe. Mũi tên dẫn đường cố định ở góc 12 giờ.
2. **Double-Buffering 100% trong 8 MB PSRAM:**  
   Canvas 400×400 xử lý và xoay hoàn toàn trong bộ nhớ Octal PSRAM qua kênh DMA SPI tốc độ 240 MHz. Không giật hình, không hao mòn bộ nhớ Flash.
3. **Tải trước bản đồ theo lộ trình (Pre-Fetching) & Bản đồ Offline:**  
   Tác vụ nền tự động tải trước các mảnh bản đồ dọc theo cung đường sắp đi và lưu vào phân vùng LittleFS 6.68 MB, giúp dẫn đường liên tục ngay cả khi vào vùng mất sóng 4G.
4. **Phát hiện té ngã & Phân quyền hiển thị SOS (FreeRTOS Core 0 + Core 1):**  
   Cảm biến MPU-6050 lấy mẫu 50 Hz trên Core 0; khi nghiêng quá 45° liên tục 5 giây, Core 1 khóa toàn bộ LCD (`OTA > SOS > Navigation > Idle/Media`) để đếm ngược SOS 30 giây. Dựng xe thẳng (`< 40°` trong 2 giây) hoặc giữ `GPIO 14` 3 giây sẽ hủy cảnh báo và quay lại dẫn đường; hết 30 giây sẽ dừng dẫn đường, gửi Zalo SOS và giữ màn hình `SOS DA GUI` cho tới khi giữ nút 5 giây hoặc xóa trên Web.
5. **Assisted Origin & Gửi cảnh báo SOS qua Zalo Bot:**  
   Hỗ trợ chọn điểm xuất phát từ điện thoại để tính tuyến trước trong lúc chờ GPS NEO-6M bắt fix (tự chuyển sang NEO-6M ngay khi có fix thật). Cảnh báo SOS đóng gói toạ độ GPS, vận tốc, hướng di chuyển và link Google Maps gửi qua Cloudflare Gateway & Vercel Relay.
6. **Giao diện Web Dashboard thanh bên có thể thu gọn:**  
   Giao diện Dark Theme hiện đại, có thanh bên (Sidebar), bản đồ Retina, chọn điểm xuất phát hỗ trợ, công tắc Zalo SOS và Chế độ Nhà phát triển (chẩn đoán IMU thời gian thực, Web OTA và Cloud OTA).
7. **Màn hình chờ thông minh & Mã QR tự động:**  
   Khi có mạng Wi-Fi/4G, màn hình hiển thị mã QR phóng to để điện thoại quét kết nối nhanh. Khi ngắt 4G hoặc mất kết nối, màn hình lập tức hạ về giao diện chờ ban đầu không mã QR.
8. **Nạp phần mềm từ xa (Dual-Bank OTA & Cloud HTTPS OTA):**  
   Cấu trúc 2 phân vùng ứng dụng độc lập (`app0` 4.5 MB, `app1` 4.5 MB) chống brick. Hỗ trợ Web OTA qua trình duyệt, ArduinoOTA qua LAN (port 3232), và **Cloud HTTPS OTA** qua GitHub Releases / Cloudflare R2 có kiểm tra **SHA-256**.

---

## 3. Sơ đồ đấu nối chân phần cứng (ESP32-S3 N16R8)

| Ngoại vi | Chân linh kiện | GPIO ESP32-S3 | Chức năng |
| :--- | :--- | :--- | :--- |
| **Màn hình IPS ST7789** | SCL / SCK | **GPIO 13** | Xung nhịp SPI (FSPI Clock) |
| | SDA / MOSI | **GPIO 12** | Dữ liệu SPI (FSPI MOSI) |
| | RST / RES | **GPIO 11** | Reset phần cứng LCD |
| | DC / A0 | **GPIO 10** | Chọn Data / Command |
| | CS | **GPIO 9** | Chip Select (CS) |
| | VCC / GND | 3V3 / GND | Nguồn & Mass |
| **Module GPS NEO-6M** | TX | **GPIO 17** | GPS TX -> ESP32-S3 RX (UART1) |
| | RX | **GPIO 18** | GPS RX <- ESP32-S3 TX (UART1) |
| | VCC / GND | 3V3 (hoặc 5V) / GND | Nguồn & Mass |
| **Cảm biến IMU MPU-6050** | SDA | **GPIO 8** | Dữ liệu I2C (SDA) |
| | SCL | **GPIO 7** | Xung nhịp I2C (SCL) |
| | VCC / GND | 3V3 / GND | Nguồn & Mass |
| **Nút nhấn rời** | Chân 1 của nút | **GPIO 14** | Nút chuyển chế độ (Chân 2 nối GND) |

---

## 4. Hướng dẫn biên dịch và Nạp chương trình

Thực hiện tại thư mục gốc dự án bằng script tiện ích `build.cmd`:

```cmd
:: 1. Nạp firmware vào ESP32-S3 (tự động biên dịch nếu có thay đổi)
.\build.cmd upload

:: 2. Nạp giao diện Web & tài nguyên vào phân vùng LittleFS (chỉ cần chạy khi sửa file data/)
.\build.cmd uploadfs

:: 3. Mở Serial Monitor theo dõi thông tin
.\build.cmd monitor

:: 4. (Tùy chọn) Nạp không dây qua Wi-Fi (ArduinoOTA)
.\build.cmd ota [ESP32_IP]      :: Nạp firmware.bin qua Wi-Fi
.\build.cmd otafs [ESP32_IP]    :: Nạp littlefs.bin qua Wi-Fi

:: 5. (Tùy chọn) Đóng gói bản Cloud OTA cho GitHub Releases
.\tools\publish_ota_github.ps1 -Version "2.1.2" -Repo "<owner>/<repo>" -IncludeFs -Notes "Mo ta ban cap nhat"
```

*(Lưu ý: Luôn đóng Serial Monitor trước khi chạy `upload` hoặc `uploadfs` để tránh lỗi tranh chấp cổng COM).*

---

## 5. Hướng dẫn sử dụng Web Dashboard

1. **Kết nối thiết bị:**
   - Kết nối điện thoại vào Wi-Fi do ESP32 phát: `MotoMap-ESP32` (Mạng mở, không mật khẩu) hoặc quét mã QR trên màn hình.
   - Mở trình duyệt truy cập: `http://192.168.4.1/`.
2. **Thanh bên điều hướng (Collapsible Sidebar):**
   - Bấm vào biểu tượng 3 dấu gạch ở góc trên bên trái để mở thanh bên.
   - **Trang chủ & Bản đồ:** Nhập Wi-Fi hotspot của điện thoại, tìm kiếm điểm đến, xem lộ trình dẫn đường, tải bản đồ offline và quản lý ảnh/video hiển thị.
   - **Cài đặt:** Gạt công tắc bật/tắt chế độ gửi tin nhắn qua Zalo, nhập số điện thoại người nhận cứu hộ, và quản lý các tùy chọn thiết bị.
3. **Chế độ Nhà phát triển (Developer Mode):**
   - Mặc định ở chế độ người dùng: giao diện gọn gàng, ẩn toàn bộ màn hình debug cảm biến té ngã IMU, URL máy chủ Cloudflare, Auth Token và khu vực nạp OTA để đảm bảo an toàn và trực quan.
   - Khi bật công tắc **Chế độ Nhà phát triển**: hiển thị đầy đủ Cloudflare Gateway URL, Gateway Auth Token, bảng liên kết kiểm tra nhanh các API hệ thống (`/api/status`, `/api/imu`, `/api/alert-config`, `/api/ota/info`), **khối giám sát & chẩn đoán cảm biến góc nghiêng IMU theo thời gian thực**, và **công cụ nạp Firmware/Filesystem từ xa (Web OTA)** trực tiếp trên trình duyệt.

---

## 6. Thiết lập Hệ thống Cảnh báo SOS qua Zalo Bot

### Cách 1: Sử dụng nhanh (Hệ thống đã triển khai sẵn)
1. **Liên kết số điện thoại người nhận:**  
   Người thân mở Zalo Bot (`Bot MotoMap SOS`), nhắn tin theo cú pháp:
   ```text
   DK 0901234567
   ```
   Bot sẽ phản hồi xác nhận liên kết thành công.
2. **Cấu hình trên thiết bị:**  
   Mở Web Dashboard (`http://192.168.4.1/` -> Cài đặt), nhập số điện thoại trên vào ô danh sách và gạt kích hoạt cảnh báo Zalo.
3. **Kiểm tra thử nghiệm:**  
   Nhấn nút **Gửi thử nghiệm** trên web hoặc nghiêng xe quá 45° trong 5 giây.

### Cách 2: Tự triển khai Gateway riêng (Tùy chọn cho Nhà phát triển)
- **Cloudflare Worker:** Tạo KV namespace `PHONE_KV` (`npx wrangler kv namespace create PHONE_KV`), điền `id` vào `tools/cloudflare_alert_worker/wrangler.toml`, cấu hình secret và chạy `cd tools/cloudflare_alert_worker && npx wrangler deploy` (chi tiết tại [Worker README](tools/cloudflare_alert_worker/README.md)).
- **Vercel Relay:** Cấu hình biến môi trường `CLOUDFLARE_WORKER_URL` (trỏ tới `https://<worker-cua-ban>.workers.dev/webhook`) trên Vercel rồi chạy `cd tools/zalo_relay_vercel && npx vercel --prod`.
- **Đăng ký Webhook:** Mở `https://<WORKER_DOMAIN>/api/set-webhook` trên trình duyệt để tự động kích hoạt Webhook Zalo.

---

## 7. Cấu trúc thư mục mã nguồn

```
Vehicle_Map/
├── data/                             # Giao diện Webserver & Phân vùng LittleFS
│   ├── app.js                        # Logic xử lý giao diện, bản đồ, IMU, settings
│   ├── index.html                    # Cấu trúc HTML responsive với Sidebar & Tab
│   ├── styles.css                    # CSS Dark theme đồng bộ, switch toggle
│   └── ui/                           # Ảnh nền màn hình chờ & màn hình SOS
├── include/                          # Header files C++
│   ├── AlertManager.h                # Quản lý hàng đợi và tác vụ gửi cảnh báo SOS
│   ├── ButtonManager.h               # Đọc & chống dội nút nhấn rời GPIO 14
│   ├── CloudOtaManager.h             # Cập nhật Cloud HTTPS OTA + kiểm tra SHA-256
│   ├── ConnectionManager.h           # Wi-Fi Station, SoftAP, WebServer, Captive Portal, OTA
│   ├── DebugLog.h                    # Hệ thống ghi log (tắt mặc định, 0% RAM/ROM)
│   ├── DisplayConfig.h               # Thông số phần cứng màn hình LCD ST7789
│   ├── DisplayManager.h              # Quản lý đồ họa LovyanGFX, mã QR, màn hình SOS/Idle
│   ├── GpsManager.h                  # Đọc NMEA UART1 NEO-6M & xuất GpsSnapshot
│   ├── ImuManager.h                  # Đọc cảm biến MPU-6050, lọc bù & phục hồi bus I2C
│   ├── MediaManager.h                # Quản lý ảnh chờ, stream JPEG và animation PSRAM
│   ├── ModeController.h              # Điều phối 3 chế độ hiển thị (Idle/Navigation/Media)
│   ├── MotoMapTypes.h                # Kiểu dữ liệu & enum dùng chung
│   ├── NavMath.h                     # Thuật toán Polyline6, Haversine, lọc bù & FSM té ngã
│   ├── NavigationMapManager.h        # Bộ dựng bản đồ xoay Heading-Up trong PSRAM
│   ├── PinConfig.h                   # Cấu hình chân GPIO phần cứng an toàn
│   ├── RouteManager.h                # Quản lý lộ trình dẫn đường OSRM & Assisted Origin
│   ├── SettingsStore.h               # Lưu trữ bền vững Wi-Fi, điểm đến, Alert & Cloud OTA trong NVS
│   ├── SyncGuards.h                  # Lớp khóa RAII liên nhân (FsLock, NetTlsGate, OtaGuard, UiActionQueue)
│   └── TextUtils.h                   # Chuyển tên đường UTF-8 sang ASCII cho font TFT
├── src/                              # Source code C++ (.cpp)
├── test/test_nav_math/               # Kiểm thử đơn vị Host SIL (Unity, [env:native])
├── tools/
│   ├── cloudflare_alert_worker/      # Cloudflare Worker Gateway + KV Database
│   ├── zalo_relay_vercel/            # Vercel Serverless Webhook Relay
│   ├── publish_ota_github.ps1        # Đóng gói & tạo manifest SHA-256 cho GitHub Releases OTA
│   ├── publish_ota.ps1               # Đóng gói & upload OTA lên Cloudflare R2
│   ├── sync_env.ps1                  # Đồng bộ .note/doc_env -> data/env.js
│   └── video_to_frames.ps1           # Tách frame video bằng FFmpeg
├── ARCHITECTURE_AND_ALGORITHMS.md    # Tài liệu kiến trúc, giải thuật & cơ chế hoạt động
├── build.cmd                         # Script Windows tự động build, upload, monitor, ota
├── partitions_16mb.csv               # Bảng phân vùng Dual-Bank OTA 16MB Flash
├── platformio.ini                    # Cấu hình môi trường biên dịch PlatformIO
└── test_localhost.cmd                # Script chạy thử giao diện Web cục bộ trên PC
```

# MotoMap ESP32-S3 N16R8 — Tài liệu Kiến trúc, Giải thuật & Cơ chế Hoạt động

Tài liệu này mô tả chi tiết phần cứng, kiến trúc phần mềm đa nhân (Dual-Core FreeRTOS), phân vùng bộ nhớ, các giải thuật toán học/xử lý tín hiệu và luồng hoạt động của toàn bộ chức năng trong dự án **MotoMap S3**.

---

## 1. Tổng quan Phần cứng & Phân bổ Chân (Pinout)

Dự án chạy trên vi điều khiển **ESP32-S3 N16R8** (240 MHz Dual-Core Xtensa LX7, **16 MB QIO Flash**, **8 MB Octal PSRAM**), cấu hình trong [`platformio.ini`](platformio.ini) và [`include/PinConfig.h`](include/PinConfig.h):

> **Lưu ý phần cứng N16R8:** Các chân `GPIO 26` → `GPIO 37` được dành riêng cho Octal Flash / Octal PSRAM, tuyệt đối không sử dụng cho ngoại vi.

| Ngoại vi | Giao tiếp | Chân ESP32-S3 | Ghi chú |
| :--- | :--- | :--- | :--- |
| **Màn hình TFT ST7789** (320×240, GMT020) | SPI2 (FSPI, 50 MHz write) | `SCLK=13`, `MOSI=12`, `RST=11`, `DC=10`, `CS=9`, `MISO=-1`, `BL=-1` | `DisplayManager::Panel` |
| **Module GPS (NEO-6M/7M/8M)** | UART (`9600 bps`, 8N1) | `RX=17` (nối TX GPS), `TX=18` (nối RX GPS) | `GpsManager` |
| **Cảm biến IMU (MPU-6050 / MPU-6500 / 9250)** | I2C (`0x68` hoặc `0x69`) | `SDA=8`, `SCL=7` | `ImuManager` (tần số lấy mẫu 50 Hz) |
| **Nút nhấn vật lý rời** | GPIO `INPUT_PULLUP` | `GPIO 14` ↔ `GND` (Active `LOW`, debounce 25 ms) | `ButtonManager` |

---

## 2. Kiến trúc Đa nhân (Dual-Core Active Object) & Đồng bộ Hóa

ESP32-S3 có 2 nhân vật lý. Dự án tách biệt rõ tác vụ **UI/Realtime I/O** và tác vụ **Mạng/Cảm biến nặng** để màn hình TFT luôn mượt, không bị giật khi tải bản đồ hoặc gửi HTTPS ([`src/main.cpp`](src/main.cpp), [`include/SyncGuards.h`](include/SyncGuards.h)):

### Phân bổ Core
- **Core 1 (`loopTask` — Arduino loop)**:
  - Độc quyền bus `SPI2` LCD, đọc GPS UART (`gpsManager.loop()`), đọc nút nhấn (`buttonManager.loop()`).
  - Xử lý giao diện TFT (`DisplayManager`, `ModeController`, `NavigationMapManager::loop()`, `MediaManager::loop()`).
  - Điều phối hiển thị theo **Display Arbitration FSM** (`OTA > SOS > Navigation > Idle/Media`): khi có té ngã, khóa màn hình đếm ngược **SOS 30 giây** và màn hình `SOS DA GUI`, chặn hoàn toàn bản đồ/media vẽ đè.
  - Nhận yêu cầu cập nhật UI từ Core 0 thông qua hàng đợi `UiActionQueue`.
- **Core 0 (6 Background FreeRTOS Tasks)**:
  - `ImuTask` (Priority 3, Stack 6144 B): Đọc MPU-6050 ở 50 Hz, chạy bộ lọc bù và máy trạng thái phát hiện té ngã.
  - `AlertWorker` (Priority 3, Stack 8192 B): Gửi cảnh báo tai nạn qua HTTPS tới Cloudflare Worker / Zalo Relay.
  - `WebOtaTask` (Priority 2, Stack 8192 B): Chạy WebServer (`_server`), Captive Portal DNS, mDNS, ArduinoOTA và gọi `CloudOtaManager::loop()`.
  - `RouteTask` (Priority 1, Stack 8192 B): Gọi API OSRM qua HTTP vào buffer PSRAM, giải mã polyline, hỗ trợ Assisted Origin và tính toán dẫn đường.
  - `map_tile` (`NavigationMapManager`, Priority 1, Stack 8192 B): Tải PNG map tile từ server vào ping-pong buffer trong PSRAM.
  - `CloudOtaTask` (`CloudOtaManager`, Priority 1, Stack 10240 B): Kiểm tra `manifest.json`, tải stream Firmware/LittleFS qua HTTPS (GitHub Releases / Cloudflare R2), đối chiếu **SHA-256** trước khi ghi Flash.

### Cơ chế Đồng bộ & Bảo vệ Tài nguyên ([`include/SyncGuards.h`](include/SyncGuards.h))
1. **`FsLock` (RAII Recursive Mutex)**: Khóa mọi thao tác đọc/ghi trên `LittleFS` giữa Core 0 và Core 1 (lưu tile bản đồ, đọc giao diện web, phát media).
2. **`NetTlsGate` (RAII Mutex, timeout 15s)**: Tuần tự hóa các kết nối HTTPS/TLS nặng trên Core 0 để tránh hết Internal SRAM (OOM) khi nhiều task cùng mở socket TLS.
3. **`OtaGuard` (`std::atomic<bool>`)**: Tạm dừng toàn bộ thao tác ghi Flash và tải nền khi đang cập nhật OTA.
4. **`UiActionQueue` (FreeRTOS Queue)**: Hàng đợi POD cho phép các task trên Core 0 gửi lệnh vẽ UI (`ShowIdle`, `EnterMediaMode`, `ShowSavedImage`, `ShowStatus`, `DrawStreamFrame`) về Core 1 xử lý an toàn trên bus SPI2.
5. **Watchdog Timer (`esp_task_wdt`)**: Timeout 10 giây (panic on hang) giám sát cả Core 1 `loopTask`, `ImuTask` và `WebOtaTask`.

---

## 3. Phân vùng Bộ nhớ (16 MB Flash & 8 MB PSRAM)

Cấu hình trong [`partitions_16mb.csv`](partitions_16mb.csv):

| Phân vùng | Offset | Kích thước | Mục đích |
| :--- | :--- | :--- | :--- |
| `nvs` | `0x9000` | 20 KB | Lưu cấu hình Wi-Fi, điểm đến, Alert Gateway, Cloud OTA |
| `otadata` | `0xe000` | 8 KB | Trạng thái boot OTA (`app0` / `app1`) và rollback |
| `app0` (`ota_0`) | `0x10000` | 4.5 MB | Firmware chính (slot A) |
| `app1` (`ota_1`) | `0x490000` | 4.5 MB | Firmware OTA (slot B) |
| `spiffs` (LittleFS) | `0x910000` | ~6.69 MB | Giao diện Web (`data/`), ảnh nền, tile bản đồ offline, `/saved_image.jpg`, `/animation/` |
| `coredump` | `0xFC0000` | 256 KB | Lưu core dump khi crash |

**Sử dụng 8 MB PSRAM (`ps_malloc` / `heap_caps_malloc(..., MALLOC_CAP_SPIRAM)`):**
- `_mapSprite` (400×400 px, 16-bit) và `_frameSprite` (320×240 px, 16-bit): Double buffering chống nhấp nháy màn hình khi xoay bản đồ.
- `_psramTileCache`: Cache tối đa **24 map tiles** (~3.0 MB) + 2 ping-pong download buffers (`128 KB` mỗi buffer) + `_flashTileBuffer` (`128 KB`), tổng cố định **~3.85 MB**.

---

## 4. Chi tiết Giải thuật & Cách hoạt động từng Chức năng

### 4.1. Đọc Cảm biến IMU & Bộ lọc Bù (Complementary Filter 50 Hz)
Nguồn: [`src/ImuManager.cpp`](src/ImuManager.cpp), [`src/NavMath.cpp`](src/NavMath.cpp)

- **Lấy mẫu chính xác thời gian thực**: `ImuTask` chạy chu kỳ cố định `SAMPLE_INTERVAL = 20 ms` (50 Hz) bằng `vTaskDelayUntil`. Cấu hình MPU-6050 với dải đo gia tốc ±8g (`4096 LSB/g`), con quay hồi chuyển ±500°/s (`65.5 LSB/(°/s)`), DLPF ~20 Hz (đảm bảo định lý lấy mẫu Nyquist cho tần số 50 Hz).
- **Khôi phục Bus I2C tự động**: Nếu đọc lỗi liên tiếp 5 lần (`kMaxConsecutiveErrors = 5`), hàm `recoverI2cBus()` sẽ bit-bang tối đa 9 xung clock trên `SCL` để giải phóng slave bị kẹt `SDA LOW`, sau đó khởi tạo lại cảm biến.
- **Giải thuật Complementary Angle Filter ($\alpha = 0.98$)**:
  1. Tính góc nghiêng tức thời từ gia tốc kế (ổn định dài hạn nhưng nhiễu rung động):
     $$\text{accelRoll} = \text{atan2}(a_y, a_z) \cdot \frac{180}{\pi}$$
     $$\text{accelPitch} = \text{atan2}(-a_x, \sqrt{a_y^2 + a_z^2}) \cdot \frac{180}{\pi}$$
  2. Tích phân vận tốc góc từ Gyroscope (nhạy, ít nhiễu rung nhưng trôi theo thời gian):
     $$\text{predRoll} = \text{roll}_{t-1} + g_x \cdot \Delta t, \quad \text{predPitch} = \text{pitch}_{t-1} + g_y \cdot \Delta t$$
  3. Trộn hai nguồn bằng sai số góc ngắn nhất `shortestAngleDelta` (tránh nhảy cóc tại biên $\pm 180^\circ$):
     $$\text{roll}_t = \text{predRoll} + (1 - \alpha) \cdot \Delta(\text{predRoll}, \text{accelRoll})$$
     $$\text{pitch}_t = \text{predPitch} + (1 - \alpha) \cdot \Delta(\text{predPitch}, \text{accelPitch})$$

---

### 4.2. Phát hiện Té ngã (Hysteresis FSM) & Màn hình Đếm ngược SOS 30s
Nguồn: [`include/NavMath.h`](include/NavMath.h), [`src/NavMath.cpp`](src/NavMath.cpp), [`src/ImuManager.cpp`](src/ImuManager.cpp), [`src/DisplayManager.cpp`](src/DisplayManager.cpp), [`src/main.cpp`](src/main.cpp)

- **Máy trạng thái có độ trễ (Hysteresis Finite State Machine — `FallDetectorFsm`)**:
  Ngưỡng kích hoạt được thiết kế tách biệt với ngưỡng xóa để chống nhiễu rung xóc ổ gà:
  - Ngưỡng nghiêng ngã: `kFallAngleDeg = 45.0°`, thời gian giữ: `kFallHoldMs = 5000 ms` (5 giây).
  - Ngưỡng dựng lại xe: `kClearAngleDeg = 40.0°`, thời gian giữ: `kClearHoldMs = 2000 ms` (2 giây).
  - **4 trạng thái**:
    1. `Upright`: $|roll| \le 45^\circ$ và $|pitch| \le 45^\circ$. Nếu vượt $45^\circ$ → chuyển sang `Tilting`.
    2. `Tilting`: Đếm thời gian nghiêng. Nếu hạ xuống $\le 45^\circ$ trước 5s → quay về `Upright`. Nếu giữ $> 45^\circ$ đủ **5 giây** → chuyển sang `FallConfirmed`, đặt cờ nguyên tử `_fallPending = true`.
    3. `FallConfirmed`: Xe được xác nhận đã ngã. Chỉ tự trở về `Upright` nếu xe được dựng thẳng ($< 40^\circ$ cả 2 trục) liên tục 2 giây.
    4. `Dismissed`: Khi người dùng chủ động hủy cảnh báo, FSM giữ ở trạng thái này (không báo lại liên tục khi xe vẫn đang nằm nghiêng) cho đến khi xe được dựng thẳng lại $< 40^\circ$ trong 2 giây.

- **Luồng Đếm ngược SOS 30 giây & Khóa màn hình SOS (Display Arbitration FSM)**:
  1. Khi `imuManager.isFallPending()` bật lên `true`, `loop()` trên Core 1 chuyển `s_sosState` sang `Countdown` (chạy **trước** `routeManager.loop()` và `navigationMapManager.loop()`), chiếm trọn quyền vẽ LCD để bản đồ không vẽ đè luân phiên.
  2. Màn hình `showSosCountdown(secondsLeft)` hiển thị `"BAN BI TAI NAN?"`, số đếm ngược **30 → 0**, thanh tiến trình và hướng dẫn `"Giu nut 3s de HUY"`.
  3. **Hủy cảnh báo**: Nếu xe được dựng thẳng lại (`|roll| < 40° && |pitch| < 40°` liên tục $\ge 2\text{ s}$), `ImuManager::evaluateFall()` tự động xóa `_fallPending = false` để Core 1 lập tức ngắt đếm ngược và quay lại màn hình dẫn đường/chờ. Ngoài ra, nếu người dùng nhấn giữ nút `GPIO 14` liên tục $\ge 3000\text{ ms}$ (`buttonManager.isHeldFor(3000)`), hoặc bấm xóa từ Web UI: gọi `imuManager.clearFallAlert()`, hiện màn hình xanh `"DA HUY"` (`CancelledBanner`, non-blocking 2 giây) rồi khôi phục lại màn hình bản đồ/màn hình chờ.
  4. **Xác nhận gửi SOS**: Nếu hết 30 giây mà không hủy, gọi `imuManager.confirmFallAlert()` để đẩy `AlertEvent` vào hàng đợi của `AlertWorker` (gửi cảnh báo kèm tọa độ GPS qua **Zalo** thông qua Cloudflare Worker / Vercel Relay), đồng thời gọi `routeManager.stop()` để dừng dẫn đường và giữ màn hình khóa `showSosSent()` (`"SOS DA GUI"`) liên tục cho tới khi giữ nút `GPIO 14` 5 giây hoặc xóa từ Web Portal.

---

### 4.3. Định vị GPS, Assisted Origin & Dẫn đường Từng bước (Turn-by-Turn Navigation)
Nguồn: [`src/GpsManager.cpp`](src/GpsManager.cpp), [`src/RouteManager.cpp`](src/RouteManager.cpp), [`src/NavMath.cpp`](src/NavMath.cpp)

- **Xử lý GPS (`GpsManager`)**:
  - Đọc luồng NMEA từ UART theo batch 64 bytes/lần, giải mã bằng `TinyGPSPlus`.
  - Một bản tin GPS chỉ được coi là hợp lệ (`valid = true`) khi: có vị trí hợp lệ, tuổi dữ liệu `ageMs <= 3000 ms`, và số vệ tinh `satellites >= 4`.
  - Toàn bộ dữ liệu được đóng gói qua `GpsSnapshot` bảo vệ bởi mutex để các task Core 0 đọc an toàn.
- **Điểm xuất phát hỗ trợ từ điện thoại (Assisted Origin)**:
  - `POST /api/destination` nhận thêm tùy chọn `origin_lat`, `origin_lon` từ Web Portal (lấy qua Geolocation hoặc chấm trên bản đồ Leaflet).
  - Khi NEO-6M chưa có fix, `RouteManager` dùng tọa độ này tính trước tuyến OSRM và dựng bản đồ preview (`CHO GPS (<sat> sat)`); ngay khi NEO-6M có fix thật đầu tiên sẽ tự chuyển hoàn toàn sang NEO-6M (và reroute ngay nếu lệch $> 60\text{ m}$).
- **Tìm đường OSRM & Giải mã Polyline6**:
  - Gọi API OSRM (`router.project-osrm.org`, fallback `routing.openstreetmap.de`) với `geometries=polyline6&overview=simplified&steps=true`.
  - Hàm `NavMath::decodePolyline6` giải mã chuỗi tọa độ nén độ chính xác $10^{-6}$ độ (tối đa giới hạn điểm để bảo vệ bộ nhớ).
- **Giải thuật Theo dõi Tuyến đường (Map Matching & Off-route Detection)**:
  - **Khoảng cách Haversine (`distanceMeters`)**: Tính khoảng cách giữa 2 tọa độ trên mặt cầu Trái Đất ($R = 6.371.000\text{ m}$).
  - **Chiếu điểm lên đoạn thẳng (`projectPointOntoSegment` / `pointToSegmentMeters`)**: Chuyển kinh/vĩ độ sang hệ tọa độ phẳng cục bộ (mét) nhân với $\cos(\text{lat})$, chiếu vuông góc vị trí xe lên từng đoạn polyline để tìm đoạn gần nhất (`_nearestRouteIndex` chỉ tiến tới theo lộ trình) và cắt bỏ phần đoạn đường đã đi qua phía sau mũi tên xe khi vẽ bản đồ.
  - **Chuyển bước rẽ (`kStepAdvanceDistanceM = 30 m`)**: Khi khoảng cách tới điểm rẽ tiếp theo $\le 30\text{ m}$, tự động chuyển sang bước chỉ đường kế tiếp.
  - **Báo đến nơi (`kArrivalDistanceM = 25 m`)**: Khi còn cách đích $\le 25\text{ m}$, chuyển trạng thái `Arrived`.
  - **Phát hiện đi lạc (`kOffRouteDistanceM = 60 m`, `kOffRouteFixCount = 3`)**: Nếu xe lệch khỏi mọi đoạn đường trên tuyến $> 60\text{ m}$ trong **3 lần cập nhật GPS liên tiếp**, hệ thống chuyển sang `OffRoute` và tự động tìm đường lại (với `kRerouteCooldownMs = 15000 ms` chống spam API).

---

### 4.4. Bản đồ Dẫn đường Heading-Up & Xoay Tile Thời gian thực
Nguồn: [`src/NavigationMapManager.cpp`](src/NavigationMapManager.cpp)

- **Phép chiếu Web Mercator (Slippy Map Tiles)**:
  Chuyển đổi $(\text{lat}, \text{lon}, \text{zoom})$ thành tọa độ pixel thế giới $(worldX, worldY)$ trên lưới $256 \times 2^{\text{zoom}}$:
  $$x = \frac{\text{lon} + 180}{360} \cdot 2^{\text{zoom}} \cdot 256, \quad y = \frac{1 - \frac{\ln(\tan\phi + \sec\phi)}{\pi}}{2} \cdot 2^{\text{zoom}} \cdot 256$$
- **Chuyển đổi Zoom bằng nút nhấn (`cycleZoom`)**:
  - Nhấn đơn nút `GPIO 14` khi đang dẫn đường sẽ xoay vòng mức zoom: **Gần (`17`) → Vừa (`16`) → Xa (`15`) → Gần (`17`)**, đồng thời gọi `requestCacheInvalidation()` để làm mới cache tile.
- **Kiến trúc Tải & Cache Tile 3 Tầng**:
  1. **RAM Cache (PSRAM)**: `24` sprite đã giải mã PNG (`_psramTileCache`), quản lý theo thuật toán thay thế **LRU** (`lastAccess`).
  2. **Flash Cache (LittleFS)**: Lưu file PNG offline tại `/tiles/{z}/{x}/{y}.png`.
  3. **Download Bất đồng bộ (Core 0)**: `MapDownloadTask` tải tile thiếu hoặc **look-ahead tile** phía trước tuyến đường qua HTTP/HTTPS vào ping-pong buffer 128 KB rồi đẩy kết quả về Core 1 qua `xQueueSend`.
- **Rendering Heading-Up Double Buffering**:
  - Vẽ tối đa 9 tile xung quanh xe và đường route màu lên canvas `_mapSprite` (`400×400` px trong PSRAM — đủ rộng để xoay $360^\circ$ không bị hở góc).
  - Xoay `_mapSprite` theo góc hướng di chuyển (`-_displayCourseDeg`, làm mượt bằng `shortestAngleDelta`) bằng hàm `pushRotateZoom` lên `_frameSprite` (`320×240` px).
  - Vẽ icon mũi tên xe, banner chỉ dẫn ngã rẽ, tên đường, khoảng cách, ETA, tốc độ lên `_frameSprite` rồi đẩy toàn bộ 1 khung hình ra màn hình ST7789 qua SPI DMA (tốc độ khung hình tối thiểu 50 ms/frame, hoàn toàn không xé hình).

---

### 4.5. Nút nhấn Vật lý & Quản lý Chế độ (`ButtonManager` & `ModeController`)
Nguồn: [`src/ButtonManager.cpp`](src/ButtonManager.cpp), [`src/main.cpp`](src/main.cpp)

- **Chống dội phím (Debounce)**: Đọc trạng thái `GPIO 14` (`INPUT_PULLUP`, active `LOW`), lọc nhiễu cơ học với ngưỡng `25 ms`.
- **Phân biệt Nhấn đơn vs Nhấn giữ**:
  - `wasPressed()`: Bắt sườn nhấn (latched) cho thao tác nhấn đơn.
  - `isHeldFor(durationMs)`: Kiểm tra thời gian giữ liên tục từ `_pressStartMs` (dùng cho giữ **3 giây** để hủy SOS).
- **Chức năng theo ngữ cảnh**:
  - **Đang dẫn đường**: Nhấn 1 lần → Đổi mức Zoom bản đồ (`17 → 16 → 15 → 17`).
  - **Đang chờ (Idle) / Media**: Nhấn 1 lần → Chuyển đổi qua lại giữa màn hình chờ (QR Code / thông tin Wi-Fi) và Ảnh/Animation đã lưu.
  - **Đang đếm ngược SOS**: Nhấn giữ **3 giây** → Hủy gửi cảnh báo tai nạn.

---

### 4.6. Kết nối Wi-Fi, Captive Portal & Cập nhật Dual-Bank OTA (Web / LAN / Cloud)
Nguồn: [`src/ConnectionManager.cpp`](src/ConnectionManager.cpp), [`src/CloudOtaManager.cpp`](src/CloudOtaManager.cpp)

- **Chế độ Dual Wi-Fi (`WIFI_AP_STA`)**:
  - Khi chưa có Wi-Fi hoặc mất kết nối, ESP32 phát điểm truy cập mở (không mật khẩu) tên **`MotoMap-ESP32`** tại `192.168.4.1`.
  - Chạy **Captive Portal DNS Server** (cổng 53) chuyển hướng mọi truy vấn tên miền về `192.168.4.1` để điện thoại tự động bật trang cấu hình khi kết nối.
  - Khi đã kết nối Wi-Fi thành công, màn hình chờ hiển thị **mã QR** chứa URL cục bộ (mDNS `http://motomap.local/` hoặc IP) để quét mở nhanh bảng điều khiển.
- **Web OTA (`POST /api/ota/update`) & ArduinoOTA**:
  - Hỗ trợ nạp cục bộ qua trình duyệt hoặc mạng LAN (cổng `3232`) cả **Firmware (`firmware.bin`)** lẫn **Filesystem (`littlefs.bin`)**.
- **Cloud HTTPS OTA (`CloudOtaManager`, `GET/POST /api/ota/cloud/*`)**:
  - Tải `manifest.json` và stream `.bin` qua HTTPS từ **GitHub Releases** hoặc **Cloudflare Worker + R2**, hỗ trợ `HTTPC_STRICT_FOLLOW_REDIRECTS`.
  - Kiểm tra **SHA-256** (`mbedtls/md.h`) từng chunk 4 KB và chỉ cho phép nạp khi `RouteState::Idle`, tốc độ $\le 2.0\text{ km/h}$, không có SOS. Nếu có lỗi boot sau OTA, `confirmOtaBootValid()` sẽ tự động rollback về phân vùng cũ.

---

### 4.7. Phát Media
- **Media ([`src/MediaManager.cpp`](src/MediaManager.cpp))**: Giải mã ảnh JPEG bằng `TJpg_Decoder` trực tiếp ra ST7789 từ RAM (streaming `/media/frame`), ảnh tĩnh lưu trong LittleFS (`/saved_image.jpg` — đọc vào buffer PSRAM và kiểm tra header `0xFF 0xD8` qua `drawJpegFile()`, tự fallback về `Idle` nếu giải mã lỗi khi khởi động), hoặc chuỗi frame animation trong `/animation/`.

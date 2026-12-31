# PROJECT IOT: BÃI ĐỖ XE THÔNG MINH

## 1. Danh sách thiết bị cần chuẩn bị thêm

> **Phần cứng hiện có:** Bộ kit cơ bản, vi điều khiển ESP32 và module đầu đọc RFID RC522.

### 1.1. Nhóm thiết bị cho Thanh chắn (Barie)
- ~~**Động cơ Servo SG90 hoặc MG996R:** Dùng làm cơ cấu quay nâng/hạ thanh chắn mô hình *(SG90 nhẹ, rẻ, dễ test trên breadboard; MG996R bánh răng kim loại, khỏe hơn nếu gắn thanh chắn dài hoặc nặng)*.~~
- ~~**Thanh chắn mô hình & trụ đỡ:** Cắt từ mica, thanh gỗ nhẹ, ống nhựa nhỏ hoặc in 3D để gắn trực tiếp lên cánh tay đòn của servo.~~
- **Nguồn cấp riêng 5V cho Servo (Khuyên dùng):** Tránh lấy dòng lớn trực tiếp từ chân 5V/VIN của ESP32 khi servo tải nặng gây sụt áp làm reset mạch. Nên dùng module nguồn breadboard 3.3V/5V hoặc adapter 5V riêng *(lưu ý nối chung **GND** với ESP32)*.

### 1.2. Nhóm cảm biến & hiển thị *(Tùy chọn mở rộng)*
- ~~**Cảm biến hồng ngoại vật cản (IR Obstacle Sensor):** Đặt trước/sau barie để phát hiện xe dừng chờ quẹt thẻ hoặc kiểm tra xe đã đi qua hẳn chưa trước khi hạ barie.~~
- ~~**Cảm biến siêu âm HC-SR04:** Đo khoảng cách và phát hiện có xe tại từng ô đỗ cụ thể hoặc đo khoảng cách xe trước cổng vào.~~
- ~~**Màn hình OLED 0.96 inch (I2C - SSD1306) hoặc LCD 16x2 I2C:** Hiển thị trạng thái số chỗ trống, thông báo *"Mời vào"*, *"Thẻ hợp lệ"* hoặc *"Bãi đầy"* trực tiếp tại cổng.~~
- ~~**Module 2 Relay (`relay_ctrl`):** Kênh 1 (`IN1`) bật đèn/thiết bị làn xe khi mở barie; Kênh 2 (`IN2`) kích đèn/còi cảnh báo khi thẻ không có trong Whitelist, cổng đang khóa hoặc bãi đầy.~~

---

## 2. TODO List chi tiết theo từng phần (Phục vụ báo cáo)

### Phần 1: Nền tảng ESP32 & Sơ đồ chân (Pinout)
- [x] **Hoàn tất kiểm tra ESP32 & GPIO:** Xác nhận build/flash thành công trên môi trường ESP-IDF (C++17) và kiểm tra các chân đầu ra/đầu vào.
- [x] **Chốt sơ đồ chân (Pinout) toàn hệ thống:** Lập bảng phân công chân GPIO cho RFID RC522 (SPI), Servo, 2 cảm biến IR, màn hình OLED I2C và Module 2 Relay; tránh các chân strapping nhạy cảm và nhóm chân nối Flash nội (`D6–D11`).

### Phần 2: Đầu đọc thẻ RFID RC522
- [x] **Kiểm tra & đọc UID thẻ RFID RC522:** Đấu nối RC522 với ESP32 qua chuẩn SPI, test đọc mã UID của từng thẻ/móc khóa RFID và in ra log kiểm tra.

### Phần 3: Cơ cấu thanh chắn (Barie Servo)
- [x] **Lắp ráp cơ cấu thanh chắn Servo:** Gắn thanh chắn vào trục servo, căn chỉnh góc quay mở (ví dụ `90°`) và góc đóng (`0°`) đảm bảo không bị kẹt cơ khí *(đã cập nhật điều khiển Servo 360° qua `BarrierConfig`)*.
- [x] **Xây dựng logic đóng/mở barie an toàn:** Kiểm tra chế độ cổng (`AUTO` / `HOLD_OPEN` / `LOCKED`), Whitelist (nếu bật) và số chỗ trống khi xe vào, tự nhận diện xe vào (quẹt lần 1) / xe ra (quẹt lần 2 — luôn cho phép ra kể cả khi bãi đầy), giữ mở khi xe đang qua 2 cảm biến IR trước/sau, chỉ hạ barie sau `close_delay_ms` (mặc định `1s`) khi cả 2 cảm biến trống (tự đóng sau `no_pass_timeout_ms`, mặc định `8s`, nếu xe không đi qua; cooldown `1.5s` chống nhận đúp thẻ).

### Phần 4: Cảm biến làn xe & Quản lý chỗ đỗ
- [x] **Tích hợp cảm biến phát hiện xe (2x IR):** Tích hợp 2 cảm biến hồng ngoại `ir_sensor` (trước barie `GPIO34`, sau barie `GPIO35`, Active-LOW), có lọc chống nhiễu debounce `50ms`, hiển thị và log phát hiện xe đầy đủ cho cả đầu vào lẫn đầu ra (`IN` / `OUT` / `IN/OUT`).
- [x] **Quản lý trạng thái chỗ đỗ:** Theo dõi danh sách UID xe đang đỗ (`ParkedTracker`), tự động trừ chỗ khi xe vào và trả lại chỗ trống khi quẹt lại thẻ đi ra; đồng bộ realtime lên OLED & MQTT Dashboard, hỗ trợ tinh chỉnh tổng sức chứa (`1..200` slot) / số xe đang đỗ / reset từ xa và **lưu bền trong NVS Flash**.

### Phần 5: Hiển thị & Cảnh báo tại chỗ
- [x] **Hiển thị thông tin lên OLED SSD1306:** Hiển thị số chỗ trống (`SLOTS: X/Y FREE`), trạng thái kết nối server (`SMART PARKING` / `SMART PARKING - OFF`), chế độ cổng (`HOLD OPEN` / `GATE LOCKED`), phát hiện xe ở cả 2 đầu IR (`CAR DETECTED: IN!`, `OUT!`, `IN/OUT`), UID thẻ, thông báo `PLEASE ENTER...` / `EXIT - GOODBYE!` và cảnh báo `PARKING FULL!` / `CARD DENIED!` / `GATE LOCKED!`.
- [x] **Tích hợp Module 2 Relay (`components/relay_ctrl`):**
  - Kênh 1 (`IN1 = GPIO26`, Active-LOW): Tự bật khi barie mở (quẹt thẻ hợp lệ hoặc mở từ xa) và tắt khi barie đóng về `IDLE`.
  - Kênh 2 (`IN2 = GPIO27`, Active-LOW): Báo lỗi phân biệt theo nhịp — **3 xung ngắn** (`180ms` bật / `120ms` nghỉ) khi thẻ không có trong Whitelist hoặc cổng đang khóa (`LOCKED`), và **2 xung dài** (`350ms` bật / `180ms` nghỉ) khi bãi đầy (`PARKING_FULL`, kích ngay cả lúc xe vừa tới `IR_BEFORE` lẫn lúc quẹt thẻ vào).

### Phần 6: Kết nối IoT, Điều khiển MQTT & Chống sập Server
- [x] **Kết nối Wi-Fi cho ESP32:** Tích hợp kết nối Wi-Fi STA kèm watchdog tự kết nối lại định kỳ khi rớt mạng trong `components/mqtt_dashboard`, tự động in địa chỉ truy cập Dashboard LAN ra Serial Monitor.
- [x] **Giao thức MQTT mở rộng & Chống sập Server (Fail-Safe):** Đẩy trạng thái bãi đỗ, IR, 2 kênh Relay, chế độ cổng, timer động, hàng đợi offline; nhận lệnh điều khiển barie, chỉnh sức chứa slot, chuyển chế độ cổng (`AUTO / HOLD_OPEN / LOCKED`), chỉnh timer động, bật/tắt/test Relay và lệnh hệ thống (`sync / reset_parked / clear_cards / reboot`). Khi broker sập, ESP32 tự lưu bền cấu hình & whitelist vào **NVS**, gom sự kiện vào **ring buffer offline (24 bản ghi)** để xả bù khi có mạng lại và hỗ trợ tự động chuyển sang **Backup Broker**.
- [x] **Xây dựng Dashboard / Giao diện theo dõi:** Giao diện High-Density Operational Dashboard (`components/mqtt_dashboard/web/index.html`) kết nối MQTT over WebSocket với Dark/Paper mode, biểu đồ telemetry, MQTT Live Stream Inspector, Command Palette (`Ctrl+K`), chỉnh tổng slot, đổi chế độ cổng, chỉnh timer, điều khiển Relay + Test Alarm, Backup Broker failover và lưu cache `localStorage` khi server offline (chi tiết ở mục 4).

### Phần 7: Kiểm thử, Tối ưu & Hoàn thiện báo cáo
- [ ] **Kiểm thử kịch bản thực tế & ngoại lệ:** Test các tình huống quẹt thẻ lạ, quẹt thẻ liên tục, bãi đầy xe, mất kết nối Wi-Fi / sập broker Mosquitto, sụt áp nguồn khi servo quay.
- [x] **Tối ưu mã nguồn & chia module:** Tách riêng các component độc lập (`rfid_rc522`, `lcd_i2c`, `servo_barrier`, `ir_sensor`, `relay_ctrl`, `mqtt_dashboard`) kèm Unity test từng component.
- [ ] **Hoàn thiện tài liệu báo cáo:** Tổng hợp sơ đồ khối hệ thống, sơ đồ đấu nối chân, lưu đồ thuật toán, bảng linh kiện/chi phí, ảnh/video demo thực tế và đánh giá hạn chế/hướng phát triển.

---

## 3. Hiện trạng tích hợp (RFID + OLED + Servo 360° + 2x IR + 2x Relay + MQTT LAN)

### Sơ đồ chân (Pinout) đang dùng trong `src/main.cpp`
| Module | Giao tiếp | Chân ESP32 | Ghi chú |
| :--- | :--- | :--- | :--- |
| **OLED SSD1306** (`lcd_i2c`) | I2C (`I2C_NUM_0`) | `SDA = GPIO21`, `SCL = GPIO22` | Địa chỉ I2C `0x3C` |
| **RFID RC522** (`rfid_rc522`) | SPI (`SPI2_HOST`) | `SCK = GPIO18`, `MISO = GPIO19`, `MOSI = GPIO23`, `SDA/CS = GPIO5`, `RST = GPIO17` | Quét UID mỗi `100ms`, cooldown cùng thẻ `1.5s` |
| **Servo Barie 360°** (`servo_barrier`) | PWM (LEDC) | `PWM = GPIO25` | `open_speed = 25` (`300ms`), `close_speed = -25` (`280ms`) |
| **Relay Kênh 1 — Làn xe** (`relay_ctrl`) | GPIO Output | `IN1 = GPIO26` | Active-LOW, giữ jumper `JD-VCC — VCC`, pre-load OFF chống nhảy giả lúc boot |
| **Relay Kênh 2 — Cảnh báo** (`relay_ctrl`) | GPIO Output | `IN2 = GPIO27` | Active-LOW, 3 xung ngắn = lỗi thẻ/khóa cổng; 2 xung dài = bãi đầy |
| **IR Trước Barie (Vào)** (`ir_sensor`) | GPIO Input | `GPIO34` | Active-LOW, debounce `50ms` |
| **IR Sau Barie (Ra)** (`ir_sensor`) | GPIO Input | `GPIO35` | Active-LOW, debounce `50ms` |
| **Cảm biến nhiệt độ/độ ẩm** (`dht22`) | 1-Wire | `GPIO32` | Cảnh báo cháy `>= 50°C` hoặc tăng đột ngột `>= +5°C` → tự mở barie + bật còi `IN2` |
| **Nút cứng Bảo vệ 1 — Cổng & Học thẻ** | GPIO Input (Pull-up nội) | `GPIO33` | Bấm ngắn `< 1.5s`: Mở/Đóng cổng • Giữ nút + dí thẻ `5s`: tự thêm thẻ vào Whitelist (NVS) |
| **Nút cứng Bảo vệ 2 — Chỗ trống (RAM)** | GPIO Input (Pull-up nội) | `GPIO4` | Bấm ngắn: trả lại `+1` chỗ trống • Nhấn giữ `>= 1.5s`: đặt lại bãi trống (`0` xe) |

### Luồng hoạt động cổng barie (Vào / Ra theo UID thẻ)
1. **`IDLE`**: Hiển thị số chỗ trống (`SLOTS: X/Y FREE`), trạng thái kết nối MQTT (`SMART PARKING` hoặc `SMART PARKING - OFF`), chế độ cổng (`AUTO` / `HOLD OPEN` / `GATE LOCKED`), trạng thái 2 cảm biến IR (`CAR DETECTED: IN!`, `OUT!`, `IN/OUT` hoặc `BARRIER: CLOSED`), quét thẻ RFID và nhận lệnh từ MQTT Dashboard.
   - Nếu đang ở chế độ `AUTO` và bãi đã đầy (`free_slots == 0`), ngay khi có xe tiến vào `IR_BEFORE`, hệ thống tự động báo sớm **2 xung dài trên Relay `IN2`** (cooldown `5s`) và gửi sự kiện `PARKING_FULL`.
2. **Nhận diện Vào / Ra khi quẹt thẻ:**
   - **Cổng đang `LOCKED`:** Từ chối mọi thẻ, OLED hiện `GATE LOCKED!`, kích **3 xung ngắn Relay `IN2`**, gửi event `GATE_LOCKED`.
   - **Quẹt lần 1 (UID chưa ở trong bãi → `ENTRY`):**
     - Không có trong Whitelist (khi bật Whitelist) → OLED hiện `CARD DENIED!`, kích **3 xung ngắn Relay `IN2`**, gửi event `CARD_DENIED`.
     - Bãi hết chỗ (`free_slots == 0`) → OLED hiện `PARKING FULL!`, kích **2 xung dài Relay `IN2`**, gửi event `PARKING_FULL`.
     - Hợp lệ & còn chỗ → mở barie (`PLEASE ENTER...`) + bật **Relay `IN1`**.
   - **Quẹt lại lần 2 (UID đang ở trong bãi → `EXIT`):** Tự nhận diện xe đi ra (luôn mở kể cả khi bãi đầy `0/Y FREE`) → mở barie (`EXIT - GOODBYE!`) + bật **Relay `IN1`**.
3. **`WAIT_CAR_PASS`**: Chờ xe đi qua cảm biến IR (tự đóng sau `no_pass_timeout_ms`, mặc định `8s`, nếu xe không đi qua — không thay đổi số chỗ).
4. **`CAR_PASSING`**: Giữ barie mở đến khi cả 2 cảm biến IR đều trống.
5. **`WAIT_CLOSE_DELAY`**: Đợi an toàn `close_delay_ms` (mặc định `1s`) sau khi xe qua hẳn (nếu phát hiện vật cản lại sẽ giữ mở tiếp) → đóng barie + tắt **Relay `IN1`**, cập nhật danh sách xe đang đỗ & lưu NVS (`+1` xe khi vào / `-1` xe trả chỗ khi ra), gửi sự kiện `CAR_ENTERED` / `CAR_EXITED` lên MQTT và quay về `IDLE`.

### Build, Flash & Chạy Unit Test
*(Dự án đã cấu hình sẵn `sdkconfig.defaults` với partition ứng dụng lớn `1.5MB`, stack `main = 8192` và `sys_evt = 4096` cho Wi-Fi + MQTT.)*
```bash
# Build & nạp firmware chính
idf.py build
idf.py -p /dev/ttyUSB0 flash monitor

# Build Unity test cho từng component
idf.py -C test -D TEST_COMPONENTS="relay_ctrl" build
idf.py -C test -D TEST_COMPONENTS="mqtt_dashboard" build
```

---

## 4. MQTT Dashboard & Cơ chế chống sập Server (`components/mqtt_dashboard`)

Hệ thống dùng giao thức **MQTT** gọn nhẹ (`espressif/mqtt` qua ESP-IDF Component Manager) để ESP32 gửi trạng thái theo thời gian thực và nhận đầy đủ lệnh vận hành từ xa.

### Kiến trúc kết nối (Nội bộ mạng LAN)
- **MQTT Broker (Mosquitto trên máy tính LAN):** Lắng nghe cổng `1883` (TCP cho ESP32) và cổng `9001` (WebSocket cho trình duyệt) theo cấu hình `components/mqtt_dashboard/broker/mosquitto.conf` (đã bật `persistence true` + `autosave_interval 60` để không mất retained messages khi restart broker).
- **ESP32 (`MqttDashboard`):** Kết nối Wi-Fi STA cùng mạng LAN với máy tính → kết nối `mqtt://<IP_MAY_TINH>:1883`, keepalive `15s`, heartbeat mỗi `15s`, hỗ trợ LWT tự báo `offline` nếu mất nguồn/mạng và tự in địa chỉ truy cập Dashboard LAN ra Serial Monitor.
- **Giao diện theo dõi (`components/mqtt_dashboard/web/index.html`):** Thiết kế High-Density Operational Dashboard (Dark / Paper mode, Command Palette `Ctrl+K`, biểu đồ telemetry, MQTT Live Stream Inspector). Mở bằng trình duyệt trên máy tính hoặc điện thoại cùng mạng LAN, tự kết nối `ws://<IP_MAY_TINH>:9001`.

### Phân quyền & Xác thực Admin (SHA-256)
- **Gửi lên server / Xem giám sát (Public / Read-Only):** ESP32 và mọi client đều có thể gửi dữ liệu trạng thái lên server (`status`, `event`, `online`, `cards`) và xem realtime trên Web Dashboard mà không cần đăng nhập.
- **Gửi lệnh từ server xuống ESP32 (`cmd/*` — Chỉ dành cho Admin):**
  - Mọi lệnh điều khiển (`cmd/barrier`, `cmd/slots`, `cmd/cards`, `cmd/settings`, `cmd/relay`, `cmd/system`) đều bắt buộc đính kèm cặp băm SHA-256 `auth_user` + `auth_pass` được ESP32 kiểm tra bằng so sánh hằng thời gian (*constant-time compare*). Lệnh không hợp lệ sẽ bị ESP32 từ chối và ghi log `CMD_UNAUTHORIZED`.
  - **Tài khoản Admin mặc định:** `admin` / `admin` — **không lưu plaintext**, chỉ lưu dưới dạng **SHA-256** (`8c6976e5b5410415bde908bd4dee15dfb167a9c873fc4bb8a81f6f2ab448a918`) trong firmware và trong NVS Flash (`parking_cfg`).
  - Hỗ trợ đăng nhập (`VIEW ONLY` → `ADMIN: ON`) và **đổi tài khoản / mật khẩu Admin** trực tiếp trên Web Dashboard qua `<prefix>/cmd/auth` (lưu bền SHA-256 mới vào NVS).
  - Kèm sẵn file ACL mẫu tại `components/mqtt_dashboard/broker/acl.conf` nếu muốn bật thêm lớp phân quyền trực tiếp trên Mosquitto Broker.

### Cơ chế đề phòng sập Server & Chạy Offline (Fail-Safe)
1. **ESP32 chạy độc lập hoàn toàn khi server sập:** Barie, RFID, 2x IR, OLED và 2x Relay không bị block khi mất Wi-Fi/MQTT; dòng đầu OLED tự đổi sang `SMART PARKING - OFF` để nhận biết ngay tại cổng.
2. **Lưu bền cấu hình & Whitelist vào NVS Flash (`parking_cfg`):** Toàn bộ `total_slots`, `occupied_slots`, `require_whitelist`, `gate_mode`, `close_delay_ms`, `no_pass_timeout_ms` và danh sách thẻ Whitelist (tối đa 32 thẻ) đều được lưu xuống NVS và tự khôi phục sau khi mất điện hoặc reboot.
3. **Hàng đợi sự kiện Offline (Ring Buffer 24 sự kiện):** Khi MQTT Broker sập, mọi sự kiện `CAR_ENTERED`, `CAR_EXITED`, `CARD_DENIED`, `PARKING_FULL`... được giữ tạm trong RAM; ngay khi broker sống lại, ESP32 tự xả (flush) bù theo đúng thứ tự với tiền tố `[OFFLINE]`.
4. **Failover sang Backup Broker (ESP32 & Web):**
   - Trên ESP32: có thể điền `MQTT_BACKUP_BROKER_URI` trong `src/main.cpp`; nếu server chính mất kết nối liên tiếp 3 lần (hoặc mất kết nối kéo dài), ESP32 tự chuyển sang broker dự phòng qua `esp_mqtt_client_set_uri`.
   - Trên Web Dashboard: hỗ trợ nhập ô **Backup Broker** trong ngăn cấu hình LAN (tự failover sau 2 lần retry), lưu cache trạng thái/thẻ/log vào `localStorage` để reload trang khi mất server vẫn xem được dữ liệu gần nhất, và cảnh báo `ESP32: STALE` nếu quá 40s không nhận heartbeat.

### Hướng dẫn chạy Server & Truy cập các trang theo Role trong mạng LAN
1. **Xem địa chỉ IP mạng LAN của máy tính bằng `ip addr`:**
   ```bash
   ip -4 addr show
   ```
   Tìm địa chỉ `inet` ở card mạng đang nối LAN/Wi-Fi (thường tên `enp*`, `eth0` hoặc `wlan0`, ví dụ `192.168.1.134/24` → IP là `192.168.1.134`). *Tránh lấy nhầm `127.0.0.1` (`lo`) hoặc card ảo `docker0`, `virbr0`, `br-*`.*
2. **Cập nhật thông tin Wi-Fi & IP Broker trong `src/main.cpp`:**
   Chỉnh `WIFI_SSID`, `WIFI_PASS`, `MQTT_BROKER_URI = "mqtt://<IP_MAY_TINH>:1883"` (và `MQTT_BACKUP_BROKER_URI` nếu có máy dự phòng), sau đó build & nạp ESP32:
   ```bash
   idf.py -p /dev/ttyUSB0 flash monitor
   ```
3. **Chạy MQTT Broker Server đã khóa Auth & ACL (Terminal 1):**
   ```bash
   mosquitto -c components/mqtt_dashboard/broker/mosquitto.conf -v
   ```
   *(Cấu hình đặt `allow_anonymous false`, dùng `components/mqtt_dashboard/broker/passwd` + `acl.conf` tách riêng 4 tài khoản MQTT: `esp32`, `admin`, `guard`, `user`.)*
4. **Chạy Web & RBAC Auth Server trên cổng `8000` (Terminal 2):**
   ```bash
   python3 components/mqtt_dashboard/server/app.py
   ```
   *(Thay thế `http.server` tĩnh để xác thực phiên HttpOnly Cookie/Bearer Token phía server, khóa RBAC trên API và chỉ cấp thông tin kết nối MQTT đúng vai trò sau khi đăng nhập.)*
5. **Địa chỉ truy cập WebApp (cùng chạy trên cổng `8000`):**
   - **Trang chính chọn phân quyền (Portal):** mở `http://localhost:8000/` (trên máy tính) hoặc `http://<IP_MAY_TINH>:8000/` (trên điện thoại/máy khác cùng mạng LAN) — người dùng chỉ cần bấm chọn **Bảo vệ**, **Khách gửi xe** hoặc **Admin**, không cần nhớ đường dẫn từng trang.
   - Đường dẫn trực tiếp từng Role (tất cả đều chặn hiển thị DOM & không kết nối MQTT trước khi đăng nhập):

   | Role | Truy cập trên máy tính | Truy cập trên điện thoại / máy khác trong LAN | Tài khoản mặc định | Chức năng chính |
   | :--- | :--- | :--- | :--- | :--- |
   | **Trang chính (Chọn Role)** | `http://localhost:8000/` | `http://<IP_MAY_TINH>:8000/` | *Không cần đăng nhập* | Hiện tóm tắt chỗ trống, barie, nhiệt độ qua `/api/portal/summary` và 3 nút chọn vào **Bảo vệ / Khách / Admin** |
   | **Người trông xe (Bảo vệ)** | `http://localhost:8000/guard.html` | `http://<IP_MAY_TINH>:8000/guard.html` | `baove` / `123456` | Xem chỗ trống cỡ lớn, nhiệt độ/độ ẩm, bảng xe đang gửi & tiền cần thu, mở/đóng cổng & chỉnh số chỗ qua API RBAC *(cấm đọc logs/whitelist/admin)* |
   | **Khách gửi xe (User WebApp)** | `http://localhost:8000/user.html` | `http://<IP_MAY_TINH>:8000/user.html` | *Không cần mật khẩu* — chỉ nhập `UID thẻ` *(hoặc Biển số)* | Tinh gọn chỉ hiển thị **4 chỉ số**: **Nhiệt độ**, **Độ ẩm**, **Thời gian đã đỗ xe** và **Số tiền cần phải đóng** của đúng xe đang tra cứu *(cấm đọc logs/barie/tổng chỗ/xe khác và cấm ghi lệnh)* |
   | **Admin (Quản trị kỹ thuật)** | `http://localhost:8000/admin.html` | `http://<IP_MAY_TINH>:8000/admin.html` | `admin` / `admin` *(SHA-256)* | Toàn quyền giám sát NFR Telemetry, MQTT Stream, Logs, Relay, Whitelist, đổi mật khẩu, cấu hình broker |

   *(Đường dẫn Portal LAN cũng được ESP32 tự động in ra trên `idf.py monitor` ngay khi nối Wi-Fi/MQTT.)*

> [!IMPORTANT]
> **Lưu ý về Tường lửa (Firewall) & Mạng LAN:**
> - Nếu ESP32 báo lỗi `esp-tls: select() timeout` / `Error transport connect` dù `mosquitto` đang chạy, nguyên nhân phổ biến nhất là tường lửa trên máy tính đang chặn cổng `1883` (hoặc `9001`, `8000`).
> - **Mở cổng với `firewalld` (Arch / Fedora / RHEL):**
>   ```bash
>   sudo firewall-cmd --add-port=1883/tcp --add-port=9001/tcp --add-port=8000/tcp --permanent
>   sudo firewall-cmd --reload
>   ```
> - **Mở cổng với `ufw` (Ubuntu / Debian):**
>   ```bash
>   sudo ufw allow 1883/tcp
>   sudo ufw allow 9001/tcp
>   sudo ufw allow 8000/tcp
>   ```
> - Đảm bảo **ESP32 và máy tính ở cùng một dải mạng LAN** (ví dụ cùng `192.168.1.x`, kiểm tra dòng `ESP32 LAN IP` trên `idf.py monitor`) và router Wi-Fi không bật tính năng *AP Isolation*.

### Bảng Topic MQTT (mặc định `<prefix>` = `smart_parking/gate1`)

| Hướng | Topic | Retain | Payload |
| :--- | :--- | :---: | :--- |
| ESP32 → Web | `<prefix>/online` | Có | `"online"` / `"offline"` (LWT) |
| ESP32 → Web | `<prefix>/status` | Có | `{"barrier_open":false,"gate_state":"IDLE","gate_mode":"AUTO","ir_before":false,"ir_after":false,"relay1_on":false,"relay2_on":false,"total_slots":6,"occupied_slots":0,"free_slots":6,"require_whitelist":false,"close_delay_ms":1000,"no_pass_timeout_ms":8000,"broker_index":0,"offline_queue":0,"last_uid":"---","uptime_s":120}` |
| ESP32 → Web | `<prefix>/event` | Không | `{"uptime_s":120,"event":"CAR_ENTERED","uid":"AA:BB:CC:DD","note":"Xe da vao bai - giam 1 cho trong"}` *(có thêm `"buffered":true` nếu xả bù sau khi server sập)* |
| ESP32 → Web | `<prefix>/cards` | Có | `{"cards":[{"uid":"AA:BB:CC:DD","label":"Xe A","pin_hash":"<sha256_16>"}]}` |
| ESP32 → Web | `<prefix>/parked` | Có | `{"parked":[{"uid":"AA:BB:CC:DD","entry_uptime_s":45}],"reservations":[{"uid":"11:22:33:44","expire_uptime_s":950}]}` |
| ESP32 → Web | `<prefix>/auth_res` | Không | `{"req_id":"...","action":"verify"\|"change","ok":true,"error":""}` |
| Web → ESP32 | `<prefix>/cmd/reserve` | Không | `{"action":"reserve"\|"cancel","uid":"AA:BB:CC:DD","ttl_s":900}` *(chỉ cần UID thẻ hợp lệ)* |
| Web → ESP32 | `<prefix>/cmd/auth` | Không | `{"action":"verify","auth_user":"<sha256>","auth_pass":"<sha256>","req_id":"..."}` hoặc `{"action":"change",...,"new_user_hash":"<sha256>","new_pass_hash":"<sha256>"}` |
| Web → ESP32 | `<prefix>/cmd/barrier` | Không | `{"cmd":"OPEN"\|"CLOSE","auth_user":"<sha256>","auth_pass":"<sha256>"}` *(yêu cầu Admin SHA-256)* |
| Web → ESP32 | `<prefix>/cmd/slots` | Không | `{"delta":1}`, `{"occupied_slots":0}`, hoặc `{"total_slots":10}` (`1..200`) *(kèm `auth_user`/`auth_pass`)* |
| Web → ESP32 | `<prefix>/cmd/cards` | Không | `{"action":"add"\|"remove"\|"clear",...}` *(kèm `auth_user`/`auth_pass`)* |
| Web → ESP32 | `<prefix>/cmd/settings` | Không | `{"require_whitelist":true}`, `{"gate_mode":"AUTO"\|"HOLD_OPEN"\|"LOCKED"}`, `{"close_delay_ms":1500,"no_pass_timeout_ms":10000}` *(kèm `auth_user`/`auth_pass`)* |
| Web → ESP32 | `<prefix>/cmd/relay` | Không | `{"channel":1,"state":"on"\|"off"\|"toggle"}`, `{"channel":2,"pulse_ms":500}`, hoặc `{"action":"test_alarm"}` *(kèm `auth_user`/`auth_pass`)* |
| Web → ESP32 | `<prefix>/cmd/system` | Không | `{"action":"sync"\|"reset_parked"\|"clear_cards"\|"reboot"}` *(kèm `auth_user`/`auth_pass`)* |

### Tích hợp vào `src/main.cpp`
1. Đã thêm `relay_ctrl` và `mqtt_dashboard` vào `REQUIRES` trong `src/CMakeLists.txt` *(lần đầu build `idf.py` tự tải gói `espressif/mqtt` theo `components/mqtt_dashboard/idf_component.yml`)*.
2. Khởi tạo `static MqttDashboard` với cấu hình Wi-Fi LAN, `broker_uri` (`mqtt://<IP_MAY_TINH>:1883`), `backup_broker_uri` (tùy chọn), `enable_nvs_persistence = true` và `dashboard_web_port` (`8000`).
3. Vòng lặp chính gọi `dashboard.poll_maintenance()` để duy trì heartbeat/watchdog, đồng bộ trạng thái IR/Relay/Barie/Slot/UID, và xử lý an toàn luồng các lệnh `take_pending_command`, `take_pending_relay_command`, `take_pending_system_command`.

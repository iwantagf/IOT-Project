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
- ~~**LED xanh / đỏ (hoặc module LED/Relay):** Báo hiệu làn mở/đóng hoặc bật đèn chiếu sáng khu vực đỗ xe.~~

---

## 2. TODO List chi tiết theo từng phần (Phục vụ báo cáo)

### Phần 1: Nền tảng ESP32 & Sơ đồ chân (Pinout)
- [x] **Hoàn tất kiểm tra ESP32 & LED:** Xác nhận build/flash thành công trên môi trường phát triển và điều khiển được các bóng LED tín hiệu.
- [x] **Chốt sơ đồ chân (Pinout) toàn hệ thống:** Lập bảng phân công chân GPIO cho RFID RC522 (SPI), Servo, cảm biến IR/siêu âm, màn hình I2C; tránh các chân strapping nhạy cảm và nhóm chân nối Flash nội (`D6–D11`).

### Phần 2: Đầu đọc thẻ RFID RC522
- [x] **Kiểm tra & đọc UID thẻ RFID RC522:** Đấu nối RC522 với ESP32 qua chuẩn SPI, test đọc mã UID của từng thẻ/móc khóa RFID và in ra log kiểm tra.

### Phần 3: Cơ cấu thanh chắn (Barie Servo)
- [x] **Lắp ráp cơ cấu thanh chắn Servo:** Gắn thanh chắn vào trục servo, căn chỉnh góc quay mở (ví dụ `90°`) và góc đóng (`0°`) đảm bảo không bị kẹt cơ khí *(đã cập nhật điều khiển Servo 360° qua `BarrierConfig`)*.
- [x] **Xây dựng logic đóng/mở barie an toàn:** Kiểm tra Whitelist (nếu bật) và số chỗ trống khi xe vào, tự nhận diện xe vào (quẹt lần 1) / xe ra (quẹt lần 2 — luôn cho phép ra kể cả khi bãi đầy), giữ mở khi xe đang qua 2 cảm biến IR trước/sau, chỉ hạ barie sau `1s` khi cả 2 cảm biến trống (tự đóng sau `8s` nếu xe không đi qua, cooldown `1.5s` chống nhận đúp thẻ).

### Phần 4: Cảm biến làn xe & Quản lý chỗ đỗ
- [x] **Tích hợp cảm biến phát hiện xe (IR / HC-SR04):** Tích hợp 2 cảm biến hồng ngoại `ir_sensor` (trước barie `GPIO34`, sau barie `GPIO35`, Active-LOW), có lọc chống nhiễu debounce `50ms` để tránh barie đóng/mở liên tục.
- [x] **Quản lý trạng thái chỗ đỗ:** Theo dõi danh sách UID xe đang đỗ (`ParkedTracker`), tự động trừ chỗ khi xe vào và trả lại chỗ trống khi quẹt lại thẻ đi ra; đồng bộ realtime lên OLED và MQTT Dashboard (hỗ trợ chỉnh/reset số chỗ từ xa).

### Phần 5: Hiển thị & Cảnh báo tại chỗ
- [x] **Hiển thị thông tin lên OLED/LCD:** Hiển thị trực tiếp trên OLED SSD1306 I2C số chỗ trống (`SLOTS: X/4 FREE`), trạng thái barie, phát hiện xe, UID thẻ, thông báo `PLEASE ENTER...` / `EXIT - GOODBYE!` và cảnh báo `PARKING FULL!` / `CARD DENIED!`.
- [ ] **Bổ sung âm thanh/đèn báo hiệu:** Còi bíp xác nhận thẻ hợp lệ, cảnh báo thẻ sai hoặc hết chỗ; tùy chọn tự bật đèn chiếu sáng khi trời tối (nếu dùng quang trở).

### Phần 6: Kết nối IoT, Dữ liệu & Giao diện giám sát
- [x] **Kết nối Wi-Fi cho ESP32:** Tích hợp kết nối Wi-Fi STA kèm cơ chế tự động kết nối lại khi rớt mạng trong `components/mqtt_dashboard`, tự động in địa chỉ truy cập Dashboard LAN ra Serial Monitor.
- [x] **Gửi/nhận dữ liệu qua MQTT (mạng LAN):** Đẩy trạng thái bãi đỗ, cảm biến IR, sự kiện xe vào/ra, UID thẻ và nhận lệnh điều khiển qua MQTT Broker nội bộ Mosquitto (`espressif/mqtt`, cổng `1883` TCP / `9001` WebSocket).
- [x] **Xây dựng Dashboard / Giao diện theo dõi:** Giao diện High-Density Operational Dashboard (`components/mqtt_dashboard/web/index.html`) kết nối MQTT over WebSocket với Dark/Light mode, biểu đồ telemetry, MQTT Live Stream Inspector, Command Palette (`Ctrl+K`), lịch sử ra/vào, mở/đóng barie từ xa và quản lý danh sách thẻ RFID (chi tiết ở mục 4).

### Phần 7: Kiểm thử, Tối ưu & Hoàn thiện báo cáo
- [ ] **Kiểm thử kịch bản thực tế & ngoại lệ:** Test các tình huống quẹt thẻ lạ, quẹt thẻ liên tục, bãi đầy xe, mất kết nối Wi-Fi, sụt áp nguồn khi servo quay.
- [ ] **Tối ưu mã nguồn & chia module:** Tách riêng các class/module điều khiển RFID, Servo, cảm biến, màn hình và kết nối mạng để dễ bảo trì và trình bày.
- [ ] **Hoàn thiện tài liệu báo cáo:** Tổng hợp sơ đồ khối hệ thống, sơ đồ đấu nối chân, lưu đồ thuật toán, bảng linh kiện/chi phí, ảnh/video demo thực tế và đánh giá hạn chế/hướng phát triển.

---

## 3. Hiện trạng tích hợp (RFID + OLED + Servo 360° + 2x IR + MQTT LAN)

### Sơ đồ chân (Pinout) đang dùng trong `src/main.cpp`
| Module | Giao tiếp | Chân ESP32 | Ghi chú |
| :--- | :--- | :--- | :--- |
| **OLED SSD1306** (`lcd_i2c`) | I2C (`I2C_NUM_0`) | `SDA = GPIO21`, `SCL = GPIO22` | Địa chỉ I2C `0x3C` |
| **RFID RC522** (`rfid_rc522`) | SPI (`SPI2_HOST`) | `SCK = GPIO18`, `MISO = GPIO19`, `MOSI = GPIO23`, `SDA/CS = GPIO5`, `RST = GPIO17` | Quét UID mỗi `100ms`, cooldown cùng thẻ `1.5s` |
| **Servo Barie 360°** (`servo_barrier`) | PWM (LEDC) | `PWM = GPIO25` | `open_speed = 25` (`300ms`), `close_speed = -25` (`280ms`) |
| **IR Trước Barie** (`ir_sensor`) | GPIO Input | `GPIO34` | Active-LOW, debounce `50ms` |
| **IR Sau Barie** (`ir_sensor`) | GPIO Input | `GPIO35` | Active-LOW, debounce `50ms` |

### Luồng hoạt động cổng barie (Vào / Ra theo UID thẻ)
1. **`IDLE`**: Hiển thị số chỗ trống (`SLOTS: X/4 FREE`), trạng thái barie (`BARRIER: CLOSED` hoặc `CAR DETECTED!`), quét thẻ RFID và lắng nghe lệnh mở/đóng từ MQTT Dashboard.
2. **Nhận diện Vào / Ra khi quẹt thẻ:**
   - **Quẹt lần 1 (UID chưa ở trong bãi → `ENTRY`):** Kiểm tra Whitelist (nếu bật) và kiểm tra bãi còn chỗ (`free_slots > 0`) → mở barie (`PLEASE ENTER...`).
   - **Quẹt lại lần 2 (UID đang ở trong bãi → `EXIT`):** Tự nhận diện xe đi ra (luôn mở kể cả khi bãi đầy `0/4 FREE`) → mở barie (`EXIT - GOODBYE!`).
3. **`WAIT_CAR_PASS`**: Chờ xe đi qua cảm biến IR (tự đóng sau `8s` nếu xe không đi qua — không thay đổi số chỗ).
4. **`CAR_PASSING`**: Giữ barie mở đến khi cả 2 cảm biến IR đều trống.
5. **`WAIT_CLOSE_DELAY`**: Đợi an toàn `1s` sau khi xe qua hẳn (nếu phát hiện vật cản lại sẽ giữ mở tiếp) → đóng barie, cập nhật danh sách xe đang đỗ (`+1` xe khi vào / `-1` xe trả chỗ khi ra), gửi sự kiện `CAR_ENTERED` / `CAR_EXITED` lên MQTT và quay về `IDLE`.

### Build & Flash
*(Dự án đã cấu hình sẵn `sdkconfig.defaults` với partition ứng dụng lớn `1.5MB`, stack `main = 8192` và `sys_evt = 4096` cho Wi-Fi + MQTT.)*
```bash
idf.py build
idf.py -p /dev/ttyUSB0 flash monitor
```

---

## 4. MQTT Dashboard (`components/mqtt_dashboard`)

Hệ thống dùng giao thức **MQTT** gọn nhẹ (`espressif/mqtt` qua ESP-IDF Component Manager) để ESP32 gửi trạng thái khi có thay đổi và nhận lệnh điều khiển theo thời gian thực.

### Kiến trúc kết nối (Nội bộ mạng LAN)
- **MQTT Broker (Mosquitto trên máy tính LAN):** Lắng nghe cổng `1883` (TCP cho ESP32) và cổng `9001` (WebSocket cho trình duyệt) theo cấu hình `components/mqtt_dashboard/broker/mosquitto.conf`.
- **ESP32 (`MqttDashboard`):** Kết nối Wi-Fi STA cùng mạng LAN với máy tính → kết nối `mqtt://<IP_MAY_TINH>:1883`, hỗ trợ LWT tự báo `offline` nếu mất nguồn/mạng và tự in địa chỉ truy cập Dashboard LAN ra Serial Monitor.
- **Giao diện theo dõi (`components/mqtt_dashboard/web/index.html`):** Thiết kế High-Density Operational Dashboard (Dark / Editorial Paper mode, Command Palette `Ctrl+K`, biểu đồ telemetry, MQTT Live Stream Inspector). Mở bằng trình duyệt trên máy tính hoặc điện thoại cùng mạng LAN, tự kết nối `ws://<IP_MAY_TINH>:9001`.

### Hướng dẫn chạy MQTT Broker & Giao diện Web trong mạng LAN
1. **Xem địa chỉ IP mạng LAN của máy tính bằng `ip addr`:**
   ```bash
   ip -4 addr show
   ```
   Tìm địa chỉ `inet` ở card mạng đang nối LAN/Wi-Fi (thường tên `enp*`, `eth0` hoặc `wlan0`, ví dụ `192.168.1.134/24` → IP là `192.168.1.134`). *Tránh lấy nhầm `127.0.0.1` (`lo`) hoặc card ảo `docker0`, `virbr0`, `br-*`.*
2. **Cập nhật thông tin Wi-Fi & IP Broker trong `src/main.cpp`:**
   Chỉnh `WIFI_SSID`, `WIFI_PASS` và `MQTT_BROKER_URI = "mqtt://<IP_MAY_TINH>:1883"` (dùng cổng `1883`), sau đó chạy `idf.py -p /dev/ttyUSB0 flash monitor`.
3. **Chạy Mosquitto Broker (Terminal 1):**
   ```bash
   mosquitto -c components/mqtt_dashboard/broker/mosquitto.conf -v
   ```
4. **Chạy Web Dashboard (Terminal 2):**
   ```bash
   python3 -m http.server 8000 -d components/mqtt_dashboard/web
   ```
   - Truy cập trên máy tính: `http://localhost:8000`
   - Truy cập trên điện thoại/máy khác cùng mạng LAN: `http://<IP_MAY_TINH>:8000` (cũng được ESP32 tự in ra ở `idf.py monitor`).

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
| ESP32 → Web | `<prefix>/status` | Có | `{"barrier_open":false,"gate_state":"IDLE","ir_before":false,"ir_after":false,"total_slots":4,"occupied_slots":0,"free_slots":4,"require_whitelist":false,"last_uid":"---","uptime_s":120}` |
| ESP32 → Web | `<prefix>/event` | Không | `{"uptime_s":120,"event":"CAR_ENTERED","uid":"AA:BB:CC:DD","note":"Xe da vao bai - giam 1 cho trong"}` |
| ESP32 → Web | `<prefix>/cards` | Có | `{"cards":[{"uid":"AA:BB:CC:DD","label":"Xe A"}]}` |
| Web → ESP32 | `<prefix>/cmd/barrier` | Không | `"OPEN"` hoặc `"CLOSE"` |
| Web → ESP32 | `<prefix>/cmd/slots` | Không | `{"delta":1}` hoặc `{"occupied_slots":0,"total_slots":4}` |
| Web → ESP32 | `<prefix>/cmd/cards` | Không | `{"action":"add","uid":"AA:BB:CC:DD","label":"Xe A"}` hoặc `{"action":"remove","uid":"AA:BB:CC:DD"}` |
| Web → ESP32 | `<prefix>/cmd/settings` | Không | `{"require_whitelist":true}` |

### Tích hợp vào `src/main.cpp`
1. Đã thêm `mqtt_dashboard` vào `REQUIRES` trong `src/CMakeLists.txt` *(lần đầu build `idf.py` tự tải gói `espressif/mqtt` theo `components/mqtt_dashboard/idf_component.yml`)*.
2. Khởi tạo `static MqttDashboard` với cấu hình Wi-Fi LAN, `broker_uri` (`mqtt://<IP_MAY_TINH>:1883`) và `dashboard_web_port` (`8000`).
3. Vòng lặp chính cập nhật trạng thái IR, barie, slot, UID và đọc lệnh mở/đóng từ Dashboard qua `take_pending_command(&manual_open)` để đảm bảo an toàn luồng với Servo/OLED.
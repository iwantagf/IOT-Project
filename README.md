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
- [x] **Xây dựng logic đóng/mở barie an toàn:** Mở barie khi quẹt thẻ RFID, giữ mở trong lúc xe đang đi qua 2 cảm biến IR trước/sau, chỉ hạ barie sau `1s` khi cả 2 cảm biến xác nhận xe đã rời khỏi vùng nguy hiểm (tự đóng sau `8s` nếu xe không đi qua; mở rộng kiểm tra thẻ hợp lệ và số chỗ trống ở bước sau).

### Phần 4: Cảm biến làn xe & Quản lý chỗ đỗ
- [x] **Tích hợp cảm biến phát hiện xe (IR / HC-SR04):** Tích hợp 2 cảm biến hồng ngoại `ir_sensor` (trước barie `GPIO34`, sau barie `GPIO35`, Active-LOW), có lọc chống nhiễu debounce `50ms` để tránh barie đóng/mở liên tục.
- [ ] **Quản lý trạng thái từng ô đỗ:** Đếm số lượng xe hiện tại, cập nhật trạng thái còn trống/hết chỗ theo thời gian thực khi xe vào hoặc rời bãi.

### Phần 5: Hiển thị & Cảnh báo tại chỗ
- [ ] **Hiển thị thông tin lên OLED/LCD:** Đã hiển thị trạng thái barie, phát hiện xe và UID thẻ trên OLED SSD1306 I2C; còn bổ sung số slot trống và cảnh báo khi bãi hết chỗ.
- [ ] **Bổ sung âm thanh/đèn báo hiệu:** Còi bíp xác nhận thẻ hợp lệ, cảnh báo thẻ sai hoặc hết chỗ; tùy chọn tự bật đèn chiếu sáng khi trời tối (nếu dùng quang trở).

### Phần 6: Kết nối IoT, Dữ liệu & Giao diện giám sát
- [ ] **Kết nối Wi-Fi cho ESP32:** Cấu hình kết nối mạng ổn định và cơ chế tự động kết nối lại khi rớt mạng.
- [ ] **Gửi/nhận dữ liệu lên nền tảng IoT/Server:** Đẩy sự kiện xe vào/ra, UID thẻ, mốc thời gian và số chỗ trống qua giao thức MQTT hoặc HTTP/REST API.
- [ ] **Xây dựng Dashboard / Giao diện theo dõi:** Hiển thị trạng thái bãi đỗ trực quan, lịch sử ra/vào và hỗ trợ thao tác từ xa (mở barie thủ công, quản lý danh sách thẻ) nếu cần.

### Phần 7: Kiểm thử, Tối ưu & Hoàn thiện báo cáo
- [ ] **Kiểm thử kịch bản thực tế & ngoại lệ:** Test các tình huống quẹt thẻ lạ, quẹt thẻ liên tục, bãi đầy xe, mất kết nối Wi-Fi, sụt áp nguồn khi servo quay.
- [ ] **Tối ưu mã nguồn & chia module:** Tách riêng các class/module điều khiển RFID, Servo, cảm biến, màn hình và kết nối mạng để dễ bảo trì và trình bày.
- [ ] **Hoàn thiện tài liệu báo cáo:** Tổng hợp sơ đồ khối hệ thống, sơ đồ đấu nối chân, lưu đồ thuật toán, bảng linh kiện/chi phí, ảnh/video demo thực tế và đánh giá hạn chế/hướng phát triển.

---

## 3. Hiện trạng tích hợp (RFID + OLED + Servo 360° + 2x IR)

### Sơ đồ chân (Pinout) đang dùng trong `src/main.cpp`
| Module | Giao tiếp | Chân ESP32 | Ghi chú |
| :--- | :--- | :--- | :--- |
| **OLED SSD1306** (`lcd_i2c`) | I2C (`I2C_NUM_0`) | `SDA = GPIO21`, `SCL = GPIO22` | Địa chỉ I2C `0x3C` |
| **RFID RC522** (`rfid_rc522`) | SPI (`SPI2_HOST`) | `SCK = GPIO18`, `MISO = GPIO19`, `MOSI = GPIO23`, `SDA/CS = GPIO5`, `RST = GPIO17` | Quét UID mỗi `100ms` |
| **Servo Barie 360°** (`servo_barrier`) | PWM (LEDC) | `PWM = GPIO25` | `open_speed = 25` (`300ms`), `close_speed = -25` (`280ms`) |
| **IR Trước Barie** (`ir_sensor`) | GPIO Input | `GPIO34` | Active-LOW, debounce `50ms` |
| **IR Sau Barie** (`ir_sensor`) | GPIO Input | `GPIO35` | Active-LOW, debounce `50ms` |

### Luồng hoạt động cổng barie
1. **`IDLE`**: Hiển thị trạng thái chờ (`BARRIER: CLOSED` hoặc `CAR DETECTED!` khi IR trước phát hiện xe) và quét thẻ RFID.
2. **`WAIT_CAR_PASS`**: Quẹt thẻ thành công → hiển thị UID, mở barie và chờ xe đi vào cảm biến IR sau (tự đóng nếu sau `8s` không có xe đi qua).
3. **`CAR_PASSING`**: IR sau phát hiện xe → giữ barie mở đến khi cả 2 cảm biến IR đều trống.
4. **`WAIT_CLOSE_DELAY`**: Đợi an toàn `1s` sau khi xe qua hẳn (nếu có vật cản xuất hiện lại sẽ giữ mở tiếp) rồi đóng barie và quay về `IDLE`.

### Build & Flash
```bash
idf.py build
idf.py -p /dev/ttyUSB0 flash monitor
```
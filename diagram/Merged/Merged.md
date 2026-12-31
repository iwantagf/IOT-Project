```mermaid
flowchart LR
    subgraph LEFT["Khối đấu hàng TRÁI"]
        IR1["IR 1 - Trước barie<br/>(Active-LOW)"]
        IR2["IR 2 - Sau barie<br/>(Active-LOW)"]
        DHT["DHT22 - Nhiệt độ / Độ ẩm<br/>(Cảnh báo cháy >= 50°C)"]
        BTN1["Nút 1 - Bảo vệ<br/>(Mở/Đóng barie khẩn cấp)"]
        SERVO["Servo Barie 360°<br/>(PWM 50Hz)"]
        RELAY1["Relay IN1 - Đèn làn xe<br/>(Active-LOW)"]
        RELAY2["Relay IN2 - Còi/Đèn báo lỗi & Cháy<br/>(Active-LOW)"]
    end

    subgraph ESP32["ESP32 DevKit V1 (30-pin)"]
        direction TB
        P_LEFT["Hàng TRÁI:<br/>D34, D35, D32, D33<br/>D25, D26, D27"]
        P_RIGHT["Hàng PHẢI:<br/>D23, D22, D21, D19, D18<br/>D5, TX2(17), RX2(16), D4"]
        P_PWR["Nguồn:<br/>3V3 | GND"]
    end

    subgraph RIGHT["Khối đấu hàng PHẢI"]
        RC522["RFID RC522<br/>(SPI2 / VSPI)"]
        OLED["OLED SSD1306 0.96 inch<br/>(I2C - 0x3C)"]
        BUZ["Buzzer<br/>(Dự phòng)"]
        BTN2["Nút 2 - Bảo vệ<br/>(Trả chỗ / Giữ 1.5s Reset RAM)"]
    end

    subgraph POWER["Phân phối nguồn Breadboard"]
        RAIL33["Rail +3.3V<br/>(RC522, OLED, IR1, IR2, DHT22)"]
        RAIL5V["Nguồn 5V riêng<br/>(Servo Barie 360°, Module 2 Relay)"]
        RAILGND["Rail GND chung<br/>(ESP32 + Nguồn 5V ngoài)"]
    end

    IR1 -->|"D34"| P_LEFT
    IR2 -->|"D35"| P_LEFT
    DHT <-->|"D32 (1-Wire)"| P_LEFT
    BTN1 -->|"D33 (Pull-up nội)"| P_LEFT
    P_LEFT -->|"D25 (LEDC PWM)"| SERVO
    P_LEFT -->|"D26"| RELAY1
    P_LEFT -->|"D27"| RELAY2

    P_RIGHT <-->|"MOSI:23 | MISO:19 | SCK:18<br/>CS:5 | RST:17(TX2)"| RC522
    P_RIGHT <-->|"SDA:21 | SCL:22"| OLED
    P_RIGHT -->|"RX2 (GPIO16)"| BUZ
    BTN2 -->|"D4 (Pull-up nội)"| P_RIGHT

    P_PWR ---|"3V3"| RAIL33
    P_PWR ---|"GND"| RAILGND
    RAIL5V ---|"5V"| SERVO
    RAIL5V ---|"5V"| RELAY1
    RAIL5V ---|"5V"| RELAY2
    RAIL5V ---|"Chung GND"| RAILGND
```

# Kiến trúc hệ thống & Lưu đồ thuật toán

## 1. Kiến trúc tổng thể (ESP32 Node — MQTT LAN — Admin & User WebApp)

```mermaid
flowchart LR
    subgraph EDGE["ESP32 Edge Node (Smart Gate)"]
        direction TB
        RFID["RFID RC522 (SPI2)<br/>BCC + Retry + Anti-Passback"]
        IR["2x IR Sensor (D34, D35)<br/>Debounce 50ms"]
        DHT["DHT22 (D32)<br/>Fire Monitor >= 50°C"]
        BTNS["2x Guard Buttons (D33, D4)<br/>Direct Override (Offline)"]
        SERVO["Servo 360° (D25)<br/>Barrier Actuator"]
        OLED["OLED SSD1306 (I2C)<br/>Slots (RAM) / Status / Fire"]
        RAM["RAM Live Counter<br/>Slots + Parked Vehicles"]
        NVS["NVS Flash Storage<br/>Offline Queue + Whitelist"]
        WDT["Task Watchdog (24/7)<br/>Auto-Recovery"]
    end

    subgraph BROKER["LAN MQTT Broker (Mosquitto)"]
        TCP["TCP Port 1883<br/>(MQTT / MQTTS TLS)"]
        WS["WebSocket Port 9001<br/>(Browser Realtime)"]
    end

    subgraph CLIENTS["Portal Chọn Role (index.html — HTTP Port 8000)"]
        ADMIN["Admin Ops Console (admin.html)<br/>Kỹ thuật: NFR Telemetry, MQTT Stream, Relay, Whitelist"]
        GUARD["Bảng Bảo vệ (guard.html)<br/>Tối giản: Số chỗ trống, Tính tiền thu, Nút Mở/Đóng khi lỗi"]
        USER["Driver WebApp (user.html)<br/>Khách gửi xe / Vãng lai: Nhập UID thẻ (không cần mật khẩu), Xem phí & Đặt chỗ"]
    end

    RFID --> RAM
    BTNS -->|"Direct Manual Control"| SERVO
    BTNS -->|"Adjust / Reset"| RAM
    IR --> SERVO
    DHT -->|"Fire >= 50°C: Auto-Open"| SERVO
    WDT -.->|"Monitor"| EDGE

    EDGE <-->|"HMAC-SHA256 + LWT<br/>Auto-Sync NVS Offline"| TCP
    TCP <--> WS
    WS <--> ADMIN
    WS <--> GUARD
    WS <--> USER
```

## 2. State Machine điều khiển Barie & Khẩn cấp cháy

```mermaid
stateDiagram-v2
    [*] --> IDLE
    IDLE --> WAIT_CAR_PASS : Quet the hop le (Vao/Ra) / Lenh MQTT
    IDLE --> FIRE_EMERGENCY : DHT22 >= 50°C hoac tang dot ngot >= 5°C
    WAIT_CAR_PASS --> CAR_PASSING : Cam bien IR xac nhan xe vao cong
    WAIT_CAR_PASS --> IDLE : Het timeout 8s (khong doi slot)
    WAIT_CAR_PASS --> FIRE_EMERGENCY : Phat hien chay (DHT22)
    CAR_PASSING --> WAIT_CLOSE_DELAY : Ca 2 cam bien IR trong
    CAR_PASSING --> FIRE_EMERGENCY : Phat hien chay (DHT22)
    WAIT_CLOSE_DELAY --> CAR_PASSING : Phat hien vat can lai
    WAIT_CLOSE_DELAY --> IDLE : Sau 1s an toan (Cap nhat NVS + MQTT)
    FIRE_EMERGENCY --> IDLE : Nhiet do giam an toan
```

## 3. Luồng Store-and-Forward khi mất mạng (Availability NFR)

```mermaid
sequenceDiagram
    participant Car as Xe / The RFID
    participant ESP as ESP32 Node
    participant NVS as NVS Flash (Local)
    participant MQTT as Mosquitto LAN
    participant Web as Admin & User WebApp

    Car->>ESP: Quet the RFID (khi mat Wi-Fi)
    ESP->>NVS: Kiem tra Whitelist & Parked (cuc bo)
    ESP->>Car: Mo barie (< 2s) & hien thi OLED
    ESP->>NVS: Luu su kien vao Offline Ring Buffer
    Note over ESP,MQTT: Mang Wi-Fi / LAN phuc hoi
    ESP->>MQTT: Ket noi lai (MQTT_EVENT_CONNECTED)
    ESP->>NVS: Doc toan bo su kien Offline Queue
    ESP->>MQTT: Publish su kien (offline_sync: true + HMAC)
    MQTT->>Web: Cap nhat lich su & trang thai realtime
```

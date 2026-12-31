```mermaid
flowchart LR
    subgraph BTNS["2 Nút nhấn cứng cho Người trông xe (Active-LOW)"]
        B1["Nút 1: MỞ / ĐÓNG BARIE + HỌC THẺ<br/>(Bấm ngắn: Mở/Đóng cổng<br/>Giữ nút + dí thẻ 5s: Tự thêm vào Whitelist NVS)"]
        B2["Nút 2: CHỈNH CHỖ TRỐNG (RAM)<br/>(Bấm ngắn: +1 chỗ trống / Giữ 1.5s: Reset 0 xe)"]
        BG["Chung chân GND"]
    end

    subgraph ESP["ESP32 DevKit V1 (30-pin)"]
        E_33["D33 (GPIO33 - Internal Pull-up)"]
        E_4["D4 (GPIO4 - Internal Pull-up)"]
        E_GND["GND"]
    end

    B1 ---|"Nối trực tiếp, không cần trở ngoài"| E_33
    B2 ---|"Debounce 50ms"| E_4
    BG --- E_GND
```

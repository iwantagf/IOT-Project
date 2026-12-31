```mermaid
flowchart LR
    subgraph DHT["Cảm biến DHT22 (Cảnh báo cháy)"]
        T_VCC["VCC (3.3V)"]
        T_DATA["DATA (1-Wire)"]
        T_GND["GND"]
    end

    subgraph ESP["ESP32 DevKit V1 (30-pin)"]
        E_3V3["3V3"]
        E_32["D32 (GPIO32 - Open-Drain + Pull-up)"]
        E_GND["GND"]
    end

    T_VCC --- E_3V3
    T_DATA <-->|"1-Wire (4.7kΩ pull-up nếu sensor rời)"| E_32
    T_GND --- E_GND
```

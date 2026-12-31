```mermaid
flowchart LR
    subgraph DISP["OLED SSD1306 0.96 inch (I2C - 0x3C)"]
        D_VCC["VCC (3.3V)"]
        D_GND["GND"]
        D_SDA["SDA"]
        D_SCL["SCL"]
    end

    subgraph ESP["ESP32 DevKit V1 (30-pin)"]
        E_3V3["3V3"]
        E_GND["GND"]
        E_21["D21 (GPIO21 - I2C0 SDA)"]
        E_22["D22 (GPIO22 - I2C0 SCL)"]
    end

    D_VCC ---|"3.3V"| E_3V3
    D_GND --- E_GND
    D_SDA ---|"100kHz"| E_21
    D_SCL ---|"100kHz"| E_22
```

```mermaid
flowchart LR
    subgraph IR1["IR 1 - Trước Barie (Active-LOW)"]
        I1_VCC["VCC (3.3V)"]
        I1_GND["GND"]
        I1_OUT["OUT"]
    end

    subgraph IR2["IR 2 - Sau Barie (Active-LOW)"]
        I2_VCC["VCC (3.3V)"]
        I2_GND["GND"]
        I2_OUT["OUT"]
    end

    subgraph ESP["ESP32 DevKit V1 (30-pin)"]
        E_3V3["3V3"]
        E_GND["GND"]
        E_34["D34 (GPIO34 - Input Only)"]
        E_35["D35 (GPIO35 - Input Only)"]
    end

    I1_VCC --- E_3V3
    I1_GND --- E_GND
    I1_OUT -->|"Debounce 50ms"| E_34

    I2_VCC --- E_3V3
    I2_GND --- E_GND
    I2_OUT -->|"Debounce 50ms"| E_35
```

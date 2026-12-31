```mermaid
flowchart LR
    subgraph RELAY["Module 2 Relay 5V (Active-LOW)"]
        R_VCC["VCC (5V)"]
        R_GND["GND"]
        R_IN1["IN1 (Đèn làn xe)"]
        R_IN2["IN2 (Báo lỗi / Bãi đầy / Cháy)"]
    end

    subgraph ESP["ESP32 DevKit V1 (30-pin)"]
        E_26["D26 (GPIO26)"]
        E_27["D27 (GPIO27)"]
        E_GND["GND"]
    end

    subgraph PWR["Nguồn 5V riêng"]
        P_5V["+5V"]
        P_GND["GND"]
    end

    R_IN1 ---|"Active-LOW"| E_26
    R_IN2 ---|"Active-LOW"| E_27
    R_VCC --- P_5V
    R_GND --- P_GND
    P_GND ---|"Chung GND"| E_GND
```

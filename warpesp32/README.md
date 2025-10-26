# warpesp32 – ESP32 firmware (LAN-first, cloud-second)

Overview
- Two sketches: TopTank (monitor) and SumpTank (motor control)
- Priority: device-to-device on same Wi‑Fi (UDP + HTTP)
- Cloud sync (optional): posts readings/events to your backend URL when online
- Ultrasonic is for reading only; motor decisions come from:
  - Top Tank: manual sensors (level contacts)
  - Sump Tank: float switch for water availability

Files
- config.h.example: copy to config.h and fill in Wi‑Fi, device IDs, pins, IPs, and cloud URL/key
- common.h: shared helpers and data structs
- TopTank.ino: reads ultrasonic + manual sensors; requests sump to start/stop motor; broadcasts status
- SumpTank.ino: reads float switch; controls motor relay; exposes /api/motor; broadcasts status

Build
1) Copy config.h.example to config.h and edit values
2) Open TopTank.ino and SumpTank.ino in Arduino IDE (ESP32 board)
3) Install libs: WiFi, WiFiUdp, HTTPClient, ArduinoJson, WebServer, WiFiClientSecure, Preferences
4) Upload to respective devices

Security
- Optional HMAC header on motor commands (set HMAC_SECRET)
- Cloud HTTPS with WiFiClientSecure; by default setInsecure(); replace with pinned CA in production

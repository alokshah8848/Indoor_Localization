# Hardware tests (ESP32 and Raspberry Pi 5)

Early bench tests made before and during the SecureEdge build. They are kept as they were
written (original file names), except that Wi-Fi names and passwords were replaced with
placeholders. Set your own values before flashing.

## `esp32/`

| Sketch | Board | What it tests |
| --- | --- | --- |
| `indoorlocalizationsample/indoorlocalizationsample.ino` | ESP32 dev board | First RSSI test: joins a Wi-Fi AP, smooths RSSI with a 10-sample moving average and converts it to distance with the log-distance path-loss model (RSSI at 1 m = -45 dBm, n = 3.0). Prints SSID, BSSID, channel/frequency, RSSI and estimated distance on the serial monitor. |
| `esp32_1/esp32_1.ino` | ESP32-S3 WROOM CAM (Freenove / ESP32-S3-EYE pinout) | "ESP2" room node: PIR motion sensor (GPIO 14), HC-SR04 ultrasonic distance (TRIG 21, ECHO 47 through a 1k/2k divider), SSD1306 OLED (SDA 41, SCL 42), camera MJPEG stream on its own soft AP (`/` and `/stream`). Broadcasts a `RoomPacket` (motion, distance, motion count, camera status) over ESP-NOW on channel 1. |
| `esp32_2/esp32_2.ino` | ESP32 (I2C on SDA 8, SCL 9) | "ESP1" wearable node: MAX30102 heart rate / SpO2, MPU6050 activity and step counting, SSD1306 OLED. Sends a `HealthPacket` over ESP-NOW and shows the room data received from ESP2. |

The two ESP-NOW sketches must use the same channel (`ESPNOW_CHANNEL 1`) and identical packet
structs. Open each folder in the Arduino IDE (ESP32 board package) and flash it. Libraries:
Adafruit SSD1306 + GFX, SparkFun MAX3010x, Adafruit MPU6050.

## `raspberry-pi/`

| File | What it does |
| --- | --- |
| `findpi.ps1` | Windows PowerShell 7 script used during the first Pi 5 bring-up to find the headless Pi on the LAN: tries `secureedge.local` over mDNS, scans the /24 for SSH on port 22, and checks the ARP table for Raspberry Pi MAC prefixes. Gives up after 10 minutes. Edit the subnet (`192.168.1.`) to match your network. |

The Pi itself is set up with `scripts/setup_pi.sh` (Mosquitto, Suricata, Cowrie, hostapd,
nftables, Docker). Pi bring-up notes: Raspberry Pi OS Lite 64-bit (Debian 13), hostname
`secureedge`, SSH key login. The Pi 5 has one onboard Wi-Fi radio, so the isolated IoT access
point on `wlan1` needs a USB Wi-Fi adapter.

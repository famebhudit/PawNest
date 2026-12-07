# PawNest
ESP32 #2 measures temperature, humidity, light and sound and sends numbered UART packets to ESP32 #1. The gateway measures motion and weight, controls the fan and LED, and communicates with Firebase.

| Directory | Contribution |
|---|---|
| bench/ | One standalone Arduino sketch per test. Original BH1750, PIR, microphone, LED, fan, Wi-Fi and DHT22 tests. Added load-cell and UART TX/RX tests. Open each matching .ino individually, at 115200 baud. For Wi-Fi copy wifi_local.example.h to wifi_local.h locally. |
| firmware/sensor-node/ | ESP32 #2 PlatformIO project, extracted from the original commented sketch. |
| model/ | Training notebook and synthetic CSV. Run together. Its exported header is included with the gateway. |
| firmware/gateway/ | ESP32 #1 PlatformIO project. Copy src/firebase_config.example.h to src/firebase_config.h and fill local credentials before building. Both boards use the supplied platformio.ini. |
| dashboard/ | Vercel dashboard. Restore your Firebase web configuration in index.html; use dashboard as the deployment root. |
| notifications/ | Gmail Apps Script and setup instructions. |
| firebase/ | Example per-role rules. Merge with the deployed rules to retain existing authorized users. |

Build each board from its own firmware directory using pio run. Flash the matching board using pio run -t upload. UART uses TX25 on #2 to RX26 on #1 and TX25 on #1 to RX26 on #2 for acknowledgements, with common ground. For the load-cell test, verify the empty bed and a known weight before relying on the stored calibration.

Test video : https://drive.google.com/drive/folders/1iqwfrvfVOlO56HLWmhaVN1Mo7m30xC3G?usp=sharing

#include <Arduino.h>

void setup() {
    Serial.begin(115200);
    Serial2.begin(115200, SERIAL_8N1, 26, 25);
}

void loop() {
    while (Serial2.available()) Serial.write(Serial2.read());
}

#include <Arduino.h>

void setup() {
    Serial.begin(115200);
    Serial2.begin(115200, SERIAL_8N1, 26, 25);
}

void loop() {
    static unsigned long count = 0;
    Serial2.println(++count);
    delay(1000);
}

#include <Arduino.h>

const int pirPin = 27;

void setup() {
    Serial.begin(115200);
    pinMode(pirPin, INPUT);

    Serial.println("PIR warming up. Wait 60 seconds.");
    delay(60000);
    Serial.println("PIR ready.");
}

void loop() {
    if (digitalRead(pirPin) == HIGH) {
        Serial.println("Motion detected");
    } else {
        Serial.println("Idle");
    }
    delay(1000);
}

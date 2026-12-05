#include <Arduino.h>

const int micPin = 34;

void setup() {
    Serial.begin(115200);
    analogReadResolution(12);
}

void loop() {
    int lowest = 4095;
    int highest = 0;
    unsigned long start = millis();

    while (millis() - start < 50) {
        int sample = analogRead(micPin);
        if (sample < lowest) lowest = sample;
        if (sample > highest) highest = sample;
    }

    Serial.print("Sound level: ");
    Serial.println(highest - lowest);
}

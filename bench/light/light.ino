#include <Arduino.h>
#include <Wire.h>
#include <BH1750.h>

BH1750 lightSensor;

void setup() {
    Serial.begin(115200);
    Wire.begin(21, 22);  // SDA, SCL

    while (!lightSensor.begin()) {
        Serial.println("BH1750 not detected. Check the wiring.");
        delay(1000);
    }
}

void loop() {
    delay(1000);
    float lux = lightSensor.readLightLevel();
    Serial.print("Brightness: ");
    Serial.print(lux, 1);
    Serial.println(" lux");
}

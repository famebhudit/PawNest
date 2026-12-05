#include <Arduino.h>

constexpr int FAN_PIN = 23;

void setup()
{
    pinMode(FAN_PIN, OUTPUT);
    digitalWrite(FAN_PIN, LOW);

    Serial.begin(115200);
    Serial.println("Send 1 for ON, 0 for OFF");
}

void loop()
{
    if (Serial.available() == 0)
        return;

    const char command = Serial.read();

    if (command == '1')
    {
        digitalWrite(FAN_PIN, HIGH);
        Serial.println("Fan ON command");
    }
    else if (command == '0')
    {
        digitalWrite(FAN_PIN, LOW);
        Serial.println("Fan OFF command");
    }
}

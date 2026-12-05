#include <Arduino.h>

constexpr int LED_PIN = 32;

void setup()
{
    pinMode(LED_PIN, OUTPUT);
    digitalWrite(LED_PIN, LOW);

    Serial.begin(115200);
    Serial.println("Send l to turn the LED on, or d to turn it off.");
}

void loop()
{
    if (Serial.available() == 0)
        return;

    const char command = Serial.read();

    if (command == 'l')
    {
        digitalWrite(LED_PIN, HIGH);
        Serial.println("LED ON");
    }
    else if (command == 'd')
    {
        digitalWrite(LED_PIN, LOW);
        Serial.println("LED OFF");
    }
}

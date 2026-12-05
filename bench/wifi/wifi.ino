#include <Arduino.h>
 #include <WiFi.h>

#include "wifi_local.h"


void setup()
{
    Serial.begin(115200);
    delay(1000);

    Serial.println("ESP32 #1 Wi-Fi test started");
    WiFi.mode(WIFI_STA);
    WiFi.begin(WIFI_NAME, WIFI_PASSWORD);
}

void loop()
{
    if (WiFi.status() == WL_CONNECTED)
    {
        Serial.print("Wi-Fi connected. IP: ");
        Serial.println(WiFi.localIP());
    }
    else
    {
        Serial.print("Waiting for Wi-Fi. Status: ");
        Serial.println(static_cast<int>(WiFi.status()));
    }

    delay(3000);
}

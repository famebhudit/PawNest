#include <Arduino.h>
#include <DHT.h>
#include <Wire.h>
#include <BH1750.h>

constexpr int LIGHT_SDA_PIN = 21;
constexpr int LIGHT_SCL_PIN = 22;

BH1750 lightSensor;
bool lightSensorReady = false;

constexpr int UART_RX_PIN = 26;
constexpr int UART_TX_PIN = 25;
constexpr int PIR_PIN = 27;
constexpr int MIC_PIN = 34;
constexpr int DHT_PIN = 33;

constexpr unsigned long DHT_INTERVAL_MS = 2500;
constexpr unsigned long PACKET_INTERVAL_MS = 1000;

DHT dht(DHT_PIN, DHT22);

unsigned long packetNumber = 0;
unsigned long lastDhtReadMs = 0;
unsigned long lastPacketMs = 0;

float temperatureC = NAN;
float humidity = NAN;

int readSoundLevel()
{
    int lowest = 4095;
    int highest = 0;
    const unsigned long start = millis();

    while (millis() - start < 50UL)
    {
        const int sample = analogRead(MIC_PIN);

        if (sample < lowest)
        {
            lowest = sample;
        }

        if (sample > highest)
        {
            highest = sample;
        }
    }

    return highest - lowest;
}

void setup()
{
    Serial.begin(115200);
    Serial2.begin(115200, SERIAL_8N1, UART_RX_PIN, UART_TX_PIN);

    pinMode(PIR_PIN, INPUT);
    analogReadResolution(12);
    dht.begin();

    Wire.begin(LIGHT_SDA_PIN, LIGHT_SCL_PIN);
    lightSensorReady = lightSensor.begin();

    if (!lightSensorReady)
    {
        Serial.println("BH1750 initialization failed. Check SDA, SCL, and power.");
    }

    Serial.println("PIR warming up. Wait 30 seconds.");
    delay(30000);
    Serial.println("ESP32 #2 Sensor Node ready.");
}

void loop()
{
    const unsigned long now = millis();

    if (now - lastDhtReadMs >= DHT_INTERVAL_MS)
    {
        lastDhtReadMs = now;
        temperatureC = dht.readTemperature();
        humidity = dht.readHumidity();
    }

    if (now - lastPacketMs >= PACKET_INTERVAL_MS)
    {
        lastPacketMs = now;

        const int motion = digitalRead(PIR_PIN) == HIGH ? 1 : 0;
        const int soundLevel = readSoundLevel();
        ++packetNumber;

        float lux = NAN;

        if (lightSensorReady)
        {
            const float reading = lightSensor.readLightLevel();
            if (reading >= 0.0f)
            {
                lux = reading;
            }
        }

        Serial2.printf("%lu,%d,%d,%.1f,%.1f,%.1f\n",
                       packetNumber, motion, soundLevel,
                       temperatureC, humidity, lux);

        Serial.printf("Sent packet: %lu,%d,%d,%.1f,%.1f,%.1f\n",
                      packetNumber, motion, soundLevel,
                      temperatureC, humidity, lux);
    }

    delay(1);
}

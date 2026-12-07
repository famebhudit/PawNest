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
uint32_t sessionId;
char frame[120];
unsigned attempts = 0;
bool pending = false;
unsigned long sentAt = 0;
char ackLine[64];
size_t ackSize = 0;

void serviceAck(unsigned long sequence)
{
    while (Serial2.available()) {
        char c = Serial2.read();
        if (c == '\n') {
            ackLine[ackSize] = 0;
            unsigned long session, seq;
            int used = 0;
            if (pending && sscanf(ackLine, "A,%lu,%lu%n", &session, &seq, &used) == 2 &&
                used == int(ackSize) && session == sessionId && seq == sequence)
                pending = false;
            ackSize = 0;
        } else if (c != '\r') {
            if (ackSize < sizeof(ackLine)-1) ackLine[ackSize++] = c;
            else ackSize = 0;
        }
    }
    if (pending && millis()-sentAt >= 200) {
        if (attempts >= 4) {
            Serial.printf("ACK timeout for %lu\n", sequence);
            pending = false;
        } else {
            ++attempts;
            Serial.printf("Retry %lu attempt %u\n", sequence, attempts);
            Serial2.print(frame);
            sentAt = millis();
        }
    }
}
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

    sessionId = esp_random();
    analogReadResolution(12);
    dht.begin();

    Wire.begin(LIGHT_SDA_PIN, LIGHT_SCL_PIN);
    lightSensorReady = lightSensor.begin();

    if (!lightSensorReady)
    {
        Serial.println("BH1750 initialization failed. Check SDA, SCL, and power.");
    }

    Serial.println("ESP32 #2 Sensor Node ready.");
}

void loop()
{
    serviceAck(packetNumber);
    const unsigned long now = millis();

    if (now - lastDhtReadMs >= DHT_INTERVAL_MS)
    {
        lastDhtReadMs = now;
        temperatureC = dht.readTemperature();
        humidity = dht.readHumidity();
    }

    if (!pending && now - lastPacketMs >= PACKET_INTERVAL_MS)
    {
        lastPacketMs = now;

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

        snprintf(frame, sizeof(frame), "D,%lu,%lu,%d,%.1f,%.1f,%.1f\n",
                 (unsigned long)sessionId, packetNumber, soundLevel, temperatureC, humidity, lux);
        Serial2.print(frame);
        pending = true;
        attempts = 1;
        sentAt = millis();
    }

    delay(1);
}

#include <Arduino.h>
#include <HX711.h>
#include <ArduinoJson.h>
#include <WiFi.h>
#include <cmath>
#include <cstdio>
#include <WiFiClientSecure.h>
#include <time.h>
#include "pawnest_ventilation_model.h"

#define ENABLE_USER_AUTH
#define ENABLE_DATABASE
#include <FirebaseClient.h>

#include "firebase_config.h"

constexpr int UART_RX_PIN = 26;
constexpr int UART_TX_PIN = 25;
constexpr int HX711_DT_PIN = 18;
constexpr int HX711_SCK_PIN = 19;
constexpr int FAN_PIN = 23;

constexpr int LED_PIN = 32;
constexpr float LIGHT_ON_BELOW_LUX = 20.0f;
constexpr float LIGHT_OFF_ABOVE_LUX = 35.0f;

constexpr long EMPTY_OFFSET = -264800;
constexpr float COUNTS_PER_GRAM = 486.6667f;

constexpr float OCCUPIED_THRESHOLD_G = 90.0f;
constexpr float EMPTY_THRESHOLD_G = 60.0f;
constexpr float WARM_THRESHOLD_C = 28.0f;

constexpr unsigned long TEMPERATURE_TIMEOUT_MS = 4000;
constexpr unsigned long WIFI_CHECK_INTERVAL_MS = 5000;
constexpr unsigned long WIFI_RETRY_INTERVAL_MS = 5000;
constexpr unsigned long FIREBASE_REQUEST_TIMEOUT_MS = 20000;
constexpr unsigned long UPLOAD_INTERVAL_MS = 5000;
constexpr unsigned long CONTROL_POLL_INTERVAL_MS = 1500;
constexpr uint64_t CONTROL_DURATION_MS = 60000;
constexpr char CONTROL_PATH[] = "/pawnest/gateway1/control";



HX711 scale;

bool occupied = false;
float demoTemperatureC = NAN; // NAN means use the real DHT22 temperature.
unsigned long lastValidTemperatureMs = 0;
unsigned long lastWifiCheckMs = 0;
unsigned long lastWifiRetryMs = 0;
bool wifiWasConnected = false;
unsigned long lastUploadAttemptMs = 0;

constexpr unsigned long HISTORY_INTERVAL_MS = 30000;
unsigned long lastHistoryAttemptMs = 0;

WiFiClientSecure firebaseTls;
AsyncClientClass firebaseClient(firebaseTls);
UserAuth firebaseAuth(FIREBASE_API_KEY, FIREBASE_EMAIL, FIREBASE_PASSWORD);
FirebaseApp firebaseApp;
RealtimeDatabase database;

bool firebaseStarted = false;
bool uploadRequested = false;
bool uploadInProgress = false;
bool ledOn = false;
bool automaticLedOn = false;
bool controlInProgress = false;
unsigned long lastControlPollMs = 0;
unsigned long lastValidLuxMs = 0;

enum class ControlMode
{
    Automatic,
    On,
    Off
};

struct DeviceControl
{
    ControlMode mode;
    uint64_t updatedAt;
};

DeviceControl fanControl{ControlMode::Automatic, 0};
DeviceControl ledControl{ControlMode::Automatic, 0};

DeviceControl readDeviceControl(JsonVariantConst value)
{
    const uint64_t updatedAt = value["updatedAt"].as<uint64_t>();
    if (value["mode"] == "on")
        return {ControlMode::On, updatedAt};
    if (value["mode"] == "off")
        return {ControlMode::Off, updatedAt};
    return {ControlMode::Automatic, 0};
}

ControlMode activeMode(const DeviceControl &control)
{
    if (WiFi.status() != WL_CONNECTED || control.updatedAt == 0)
        return ControlMode::Automatic;

    const uint64_t nowMs = static_cast<uint64_t>(time(nullptr)) * 1000ULL;
    if (control.updatedAt > nowMs + 2000 || nowMs >= control.updatedAt + CONTROL_DURATION_MS)
        return ControlMode::Automatic;

    return control.mode;
}

bool applyMode(ControlMode mode, bool automaticState)
{
    if (mode == ControlMode::Automatic)
        return automaticState;
    return mode == ControlMode::On;
}

void onFirebaseResult(AsyncResult &result)
{
    if (result.isError())
    {
        Serial.printf("Firebase %s error %d: %s\n",
                      result.uid().c_str(), result.error().code(),
                      result.error().message().c_str());

        if (result.uid() == "upload")
            uploadInProgress = false;
        if (result.uid() == "control")
        {
            controlInProgress = false;
            fanControl = {ControlMode::Automatic, 0};
            ledControl = {ControlMode::Automatic, 0};
        }
    }
    else if (result.uid() == "upload" && result.available())
    {
        uploadInProgress = false;
        Serial.println("Firebase upload OK.");
    }
    else if (result.uid() == "control" && result.available())
    {
        controlInProgress = false;
        JsonDocument document;
        if (deserializeJson(document, result.c_str()))
        {
            fanControl = {ControlMode::Automatic, 0};
            ledControl = {ControlMode::Automatic, 0};
            return;
        }

        fanControl = readDeviceControl(document["fan"].as<JsonVariantConst>());
        ledControl = readDeviceControl(document["led"].as<JsonVariantConst>());
    }
}

void resetFirebaseTransport()
{
    // Discard interrupted reads and writes so their flags cannot block new work.
    firebaseClient.stopAsync(true);
    firebaseTls.stop();
    uploadInProgress = false;
    controlInProgress = false;
    fanControl = {ControlMode::Automatic, 0};
    ledControl = {ControlMode::Automatic, 0};
}

bool maintainWifi(unsigned long now)
{
    const bool connected = WiFi.status() == WL_CONNECTED;

    if (connected && !wifiWasConnected)
    {
        Serial.print("Wi-Fi connected. IP: ");
        Serial.println(WiFi.localIP());
        lastUploadAttemptMs = now - UPLOAD_INTERVAL_MS;
        // Let the next valid sensor packet upload before polling controls.
        lastControlPollMs = now;
    }
    else if (!connected && wifiWasConnected)
    {
        Serial.println("Wi-Fi lost. Clearing interrupted Firebase requests.");
        resetFirebaseTransport();
        lastWifiRetryMs = now;
    }

    wifiWasConnected = connected;
    if (!connected && now - lastWifiRetryMs >= WIFI_RETRY_INTERVAL_MS)
    {
        lastWifiRetryMs = now;
        Serial.println("Retrying Wi-Fi.");
        WiFi.reconnect();
    }
    return connected;
}

void pollDashboardControls()
{
    const unsigned long now = millis();
    if (!firebaseStarted || !firebaseApp.ready() ||
        WiFi.status() != WL_CONNECTED || uploadInProgress || controlInProgress ||
        now - lastControlPollMs < CONTROL_POLL_INTERVAL_MS)
        return;

    lastControlPollMs = now;
    controlInProgress = true;
    database.get(firebaseClient, CONTROL_PATH, onFirebaseResult, false, "control");
}

void setup()
{
    pinMode(FAN_PIN, OUTPUT);
    digitalWrite(FAN_PIN, LOW);

    Serial.begin(115200);
    Serial2.begin(115200, SERIAL_8N1, UART_RX_PIN, UART_TX_PIN);
    Serial2.setTimeout(50);

    scale.begin(HX711_DT_PIN, HX711_SCK_PIN);
    scale.set_offset(EMPTY_OFFSET);
    scale.set_scale(COUNTS_PER_GRAM);

    pinMode(LED_PIN, OUTPUT);
    digitalWrite(LED_PIN, LOW);

    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    WiFi.begin(WIFI_NAME, WIFI_PASSWORD);
    lastWifiRetryMs = millis();
    firebaseTls.setCACert(FIREBASE_ROOT_CA);
    configTime(0, 0, "time.google.com", "pool.ntp.org");

    Serial.println("ESP32 #1 Gateway ready. Waiting for ESP32 #2.");
    Serial.println("w = demo 30 C, n = demo 26 C, a = real DHT22, u = upload now");
}

void loop()
{
    while (Serial.available() > 0)
    {
        const char command = Serial.read();

        if (command == 'w')
        {
            demoTemperatureC = 30.0f;
            Serial.println("Demo temperature set to 30 C.");
        }
        else if (command == 'n')
        {
            demoTemperatureC = 26.0f;
            Serial.println("Demo temperature set to 26 C.");
        }
        else if (command == 'a')
        {
            demoTemperatureC = NAN;
            Serial.println("Using real DHT22 temperature.");
        }
        else if (command == 'u')
        {
            if (uploadInProgress || uploadRequested)
                Serial.println("An upload is already pending.");
            else if (!firebaseStarted || !firebaseApp.ready())
                Serial.println("Firebase is still connecting. Try u again shortly.");
            else
                uploadRequested = true;
        }
    }

    const unsigned long now = millis();

    if (now - lastValidTemperatureMs >= TEMPERATURE_TIMEOUT_MS)
    {
        digitalWrite(FAN_PIN, LOW);
    }

    const bool wifiConnected = maintainWifi(now);

    if (now - lastWifiCheckMs >= WIFI_CHECK_INTERVAL_MS)
    {
        lastWifiCheckMs = now;
        if (wifiConnected)
        {
            Serial.printf("Wi-Fi online | Firebase ready: %s | Upload pending: %s | Control pending: %s\n",
                          firebaseStarted && firebaseApp.ready() ? "yes" : "no",
                          uploadInProgress ? "yes" : "no",
                          controlInProgress ? "yes" : "no");
        }
    }

    if (!firebaseStarted && wifiConnected &&
        time(nullptr) > 1700000000)
    {
        initializeApp(firebaseClient, firebaseApp, getAuth(firebaseAuth),
                      onFirebaseResult, "auth");
        firebaseApp.getApp<RealtimeDatabase>(database);
        database.url(FIREBASE_DATABASE_URL);
        firebaseStarted = true;
    }

    if (firebaseStarted && wifiConnected)
    {
        firebaseApp.loop();
        const unsigned long cloudNow = millis();
        const bool uploadTimedOut = uploadInProgress &&
            cloudNow - lastUploadAttemptMs >= FIREBASE_REQUEST_TIMEOUT_MS;
        const bool controlTimedOut = controlInProgress &&
            cloudNow - lastControlPollMs >= FIREBASE_REQUEST_TIMEOUT_MS;

        if (uploadTimedOut || controlTimedOut)
        {
            Serial.println("Firebase request timed out. Reopening the connection.");
            resetFirebaseTransport();
            lastUploadAttemptMs = cloudNow - UPLOAD_INTERVAL_MS;
            lastControlPollMs = cloudNow;
        }
    }

    if (now - lastValidLuxMs >= TEMPERATURE_TIMEOUT_MS)
    {
        ledOn = false;
        automaticLedOn = false;
        digitalWrite(LED_PIN, LOW);
    }

    if (Serial2.available() == 0)
    {
        pollDashboardControls();
        delay(5);
        return;
    }

    String packet = Serial2.readStringUntil('\n');
    packet.trim();

    unsigned long packetNumber = 0;
    int motion = 0;
    int soundLevel = 0;
    float temperatureC = NAN;
    float humidity = NAN;
    float lux = NAN;
    int charactersRead = 0;

    const int fields = std::sscanf(
        packet.c_str(), "%lu,%d,%d,%f,%f,%f%n",
        &packetNumber, &motion, &soundLevel,
        &temperatureC, &humidity, &lux, &charactersRead);

    const bool completePacket = fields == 6 &&
                                charactersRead == static_cast<int>(packet.length());
    const bool luxValid = completePacket && std::isfinite(lux) && lux >= 0.0f;

    if (luxValid)
    {
        lastValidLuxMs = millis();
        if (lux < LIGHT_ON_BELOW_LUX)
            automaticLedOn = true;
        else if (lux > LIGHT_OFF_ABOVE_LUX)
            automaticLedOn = false;
    }
    else
    {
        automaticLedOn = false;
    }

    ledOn = luxValid && applyMode(activeMode(ledControl), automaticLedOn);
    digitalWrite(LED_PIN, ledOn ? HIGH : LOW);

    if (!completePacket || !std::isfinite(temperatureC))
    {
        digitalWrite(FAN_PIN, LOW);
        Serial.print("Incomplete packet or unavailable temperature: ");
        Serial.println(packet);
        pollDashboardControls();
        return;
    }

    lastValidTemperatureMs = millis();

    if (!scale.wait_ready_timeout(1000))
    {
        digitalWrite(FAN_PIN, LOW);
        Serial.println("HX711 not ready. Fan OFF.");
        pollDashboardControls();
        return;
    }

    const float weightGrams = scale.get_units(10);

    if (weightGrams >= OCCUPIED_THRESHOLD_G)
    {
        occupied = true;
    }
    else if (weightGrams <= EMPTY_THRESHOLD_G)
    {
        occupied = false;
    }

    const bool demoMode = std::isfinite(demoTemperatureC);
    const float controlTemperatureC = demoMode ? demoTemperatureC : temperatureC;
    const bool temperatureFresh =
        millis() - lastValidTemperatureMs < TEMPERATURE_TIMEOUT_MS;

    const ControlMode fanMode = activeMode(fanControl);

    const bool fanRequested =
        occupied && temperatureFresh &&
        applyMode(fanMode, modelNeedsVentilation(controlTemperatureC));

    digitalWrite(FAN_PIN, fanRequested ? HIGH : LOW);
    const unsigned long uploadNow = millis();
    const bool uploadDue =
        uploadNow - lastUploadAttemptMs >= UPLOAD_INTERVAL_MS;

    if ((uploadRequested || uploadDue) &&
        !uploadInProgress && !controlInProgress &&
        firebaseApp.ready() &&
        WiFi.status() == WL_CONNECTED &&
        std::isfinite(humidity) && std::isfinite(lux) && lux >= 0.0f &&
        std::isfinite(weightGrams))
    {
        char json[360];

        std::snprintf(
            json, sizeof(json),
            "{\"packetNumber\":%lu,\"motion\":%d,\"soundLevel\":%d,"
            "\"temperatureC\":%.1f,\"humidity\":%.1f,\"lux\":%.1f,"
            "\"weightGrams\":%.1f,\"occupied\":%s,\"fanOn\":%s,\"ledOn\":%s,"
            "\"demoMode\":%s,\"fanAutomatic\":%s,"
            "\"uploadedAt\":{\".sv\":\"timestamp\"}}",
            packetNumber, motion, soundLevel, temperatureC, humidity, lux,
            weightGrams, occupied ? "true" : "false",
            fanRequested ? "true" : "false",
            ledOn ? "true" : "false",
            demoMode ? "true" : "false",
            fanMode == ControlMode::Automatic ? "true" : "false");

        uploadRequested = false;
        uploadInProgress = true;
        lastUploadAttemptMs = uploadNow;

        Serial.printf("Uploading packet %lu to Firebase.\n", packetNumber);

        const bool historyDue =
            uploadNow - lastHistoryAttemptMs >= HISTORY_INTERVAL_MS;

        if (historyDue)
        {
            char historyId[40];
            std::snprintf(historyId, sizeof(historyId), "%lu-%lu",
                          static_cast<unsigned long>(time(nullptr)), packetNumber);

            char updateJson[800];
            std::snprintf(updateJson, sizeof(updateJson),
                          "{\"latest\":%s,\"history/%s\":%s}",
                          json, historyId, json);

            lastHistoryAttemptMs = uploadNow;
            Serial.printf("Saving history record %s\n", historyId);

            database.update<object_t>(firebaseClient, "/pawnest/gateway1",
                                      object_t(updateJson), onFirebaseResult, "upload");
        }
        else
        {
            database.set<object_t>(firebaseClient, "/pawnest/gateway1/latest",
                                   object_t(json), onFirebaseResult, "upload");
        }
    }

    Serial.printf("Packet %lu | Motion: %d | Sound: %d | Humidity: %.1f %% | Light: %.1f lux\n",
                  packetNumber, motion, soundLevel, humidity, lux);

    Serial.printf("Weight: %.1f g | Bed: %s | DHT: %.1f C | Fan uses: %.1f C (%s) | Fan: %s\n",
                  weightGrams, occupied ? "OCCUPIED" : "EMPTY",
                  temperatureC, controlTemperatureC,
                  demoMode ? "DEMO" : "REAL", fanRequested ? "ON" : "OFF");

    pollDashboardControls();
}

#include <Arduino.h>
#include <HX711.h>
#include <ArduinoJson.h>
#include <WiFi.h>
#include <cmath>
#include <cstdio>
#include <WiFiClientSecure.h>
#include <time.h>
#include <sys/time.h>
#include <esp_timer.h>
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

constexpr int PIR_PIN = 27;
constexpr int LED_PIN = 32;
constexpr float LIGHT_ON_BELOW_LUX = 20.0f;
constexpr float LIGHT_OFF_ABOVE_LUX = 35.0f;

constexpr long EMPTY_OFFSET = -264800;
constexpr float COUNTS_PER_GRAM = 486.6667f;

constexpr float OCCUPIED_THRESHOLD_G = 90.0f;
constexpr float EMPTY_THRESHOLD_G = 60.0f;

constexpr unsigned long TEMPERATURE_TIMEOUT_MS = 4000;
constexpr unsigned long WIFI_RETRY_INTERVAL_MS = 5000;
constexpr unsigned long FIREBASE_REQUEST_TIMEOUT_MS = 20000;
constexpr unsigned long UPLOAD_INTERVAL_MS = 5000;
constexpr unsigned long CONTROL_POLL_INTERVAL_MS = 1500;
constexpr uint64_t CONTROL_DURATION_MS = 60000;
constexpr char CONTROL_PATH[] = "/pawnest/gateway1/control";



HX711 scale;

bool occupied = false;
float demoTemperatureC = NAN; // NAN means use the real DHT22 temperature.
unsigned long lastWifiRetryMs = 0;
bool wifiWasConnected = false;
unsigned long lastUploadAttemptMs = 0;

constexpr unsigned long HISTORY_INTERVAL_MS = 30000;

WiFiClientSecure firebaseTls;
AsyncClientClass firebaseClient(firebaseTls);
UserAuth firebaseAuth(FIREBASE_API_KEY, FIREBASE_EMAIL, FIREBASE_PASSWORD);
FirebaseApp firebaseApp;
RealtimeDatabase database;

bool firebaseStarted = false;
bool uploadRequested = false;
bool uploadInProgress = false;
bool automaticLedOn = false;
bool controlInProgress = false;
unsigned long lastControlPollMs = 0;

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

struct Reading {
    unsigned long session, seq, received;
    int sound;
    float temp, humidity, lux;
};
struct Modes { DeviceControl fan, led; };
struct Snapshot {
    Reading r;
    float weight;
    bool occupied, fan, led, demo, automatic;
    int motion;
    int64_t capturedUs;
};
QueueHandle_t readings, latest, history, modes;
TaskHandle_t localHandle, cloudHandle;
struct Local { float weight; unsigned long measured; int motion; };
QueueHandle_t locals;
unsigned long requestId = 0;
String writeUid, readUid;
bool writingHistory = false;
unsigned long lastHistoryWrite = 0;
unsigned long writeStarted = 0;

void onFirebaseResult(AsyncResult &result)
{
    if (result.isError())
    {
        Serial.printf("Firebase %s error %d: %s\n",
                      result.uid().c_str(), result.error().code(),
                      result.error().message().c_str());

        if (uploadInProgress && result.uid() == writeUid)
            uploadInProgress = false;
        if (controlInProgress && result.uid() == readUid)
        {
            controlInProgress = false;
            fanControl = {ControlMode::Automatic, 0};
            ledControl = {ControlMode::Automatic, 0};
        }
    }
    else if (uploadInProgress && result.uid() == writeUid && result.available())
    {
        uploadInProgress = false;
        if (writingHistory) {
            Snapshot completed;
            xQueueReceive(history, &completed, 0);
            Serial.printf("History saved %lu/%lu\n", completed.r.session, completed.r.seq);
        }
        writeUid = "";
    }
    else if (controlInProgress && result.uid() == readUid && result.available())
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
    writeUid = ""; readUid = "";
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
    readUid = String("control-") + ++requestId;
    database.get(firebaseClient, CONTROL_PATH, onFirebaseResult, false, readUid);
}


void IRAM_ATTR motionEdge()
{
    BaseType_t woke = pdFALSE;
    vTaskNotifyGiveFromISR(localHandle, &woke);
    if (woke) portYIELD_FROM_ISR();
}

void localTask(void *)
{
    // Both startup and the warm-up boundary require a level sample even without an edge.
    const unsigned long start = millis();
    bool warmed = false;
    Local local{NAN, 0, 0};
    float window[10]{}, sum = 0;
    unsigned count = 0, index = 0;
    for (;;) {
        const bool edge = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(10)) > 0;
        if (!warmed && millis()-start >= 60000) {
            warmed = true;
            local.motion = digitalRead(PIR_PIN);
        } else if (warmed && edge) local.motion = digitalRead(PIR_PIN);
        if (scale.is_ready()) {
            sum -= window[index];
            window[index] = scale.get_units(1);
            sum += window[index];
            index = (index+1)%10;
            if (count < 10) ++count;
            local.weight = sum/count;
            local.measured = millis();
        }
        xQueueOverwrite(locals, &local);
    }
}

void uartTask(void *)
{
    char line[128];
    size_t size = 0;
    bool overflow = false, seen = false;
    unsigned long session = 0, last = 0;
    for (;;) {
        while (Serial2.available()) {
            char c = Serial2.read();
            if (c == '\r') continue;
            if (c != '\n') {
                if (size+1 < sizeof(line)) line[size++] = c;
                else overflow = true;
                continue;
            }
            line[size] = 0;
            Reading r{};
            int used = 0;
            if (!overflow && sscanf(line, "D,%lu,%lu,%d,%f,%f,%f%n",
                    &r.session,&r.seq,&r.sound,&r.temp,&r.humidity,&r.lux,&used)==6
                    && used == int(size) && r.sound >= 0 && r.sound <= 4095) {
                if (!seen || r.session != session || static_cast<int32_t>(r.seq-last) > 0) {
                    r.received = millis();
                    xQueueOverwrite(readings,&r);
                    seen = true; session = r.session; last = r.seq;
                }
                Serial2.printf("A,%lu,%lu\n",r.session,r.seq);
            }
            size = 0; overflow = false;
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

void controlTask(void *)
{
    Reading r{};
    Modes m{};
    Local local{NAN,0,0};
    unsigned long savedAt = 0, historyAt = 0;
    bool have = false;
    for (;;) {
        while (Serial.available()) {
            switch (Serial.read()) {
                case 'w': demoTemperatureC = 30; break;
                case 'n': demoTemperatureC = 26; break;
                case 'a': demoTemperatureC = NAN; break;
                case 'u': xTaskNotifyGive(cloudHandle); break;
            }
        }
        if (xQueueReceive(readings,&r,0)) have = true;
        xQueuePeek(locals,&local,0);
        xQueuePeek(modes,&m,0);
        unsigned long now = millis();
        bool fresh = have && now-r.received < TEMPERATURE_TIMEOUT_MS;
        bool weightOk = std::isfinite(local.weight) && now-local.measured < 1500;
        if (!weightOk || local.weight <= EMPTY_THRESHOLD_G) occupied = false;
        else if (local.weight >= OCCUPIED_THRESHOLD_G) occupied = true;
        bool lightOk = fresh && std::isfinite(r.lux) && r.lux >= 0;
        if (!lightOk || r.lux > LIGHT_OFF_ABOVE_LUX) automaticLedOn = false;
        else if (r.lux < LIGHT_ON_BELOW_LUX) automaticLedOn = true;
        bool light = lightOk && applyMode(activeMode(m.led),automaticLedOn);
        bool demo = std::isfinite(demoTemperatureC);
        auto mode = activeMode(m.fan);
        bool fan = occupied && fresh && std::isfinite(r.temp) &&
            applyMode(mode, modelNeedsVentilation(demo ? demoTemperatureC : r.temp));
        digitalWrite(FAN_PIN,fan);
        digitalWrite(LED_PIN,light);
        if (lightOk && weightOk && std::isfinite(r.temp) && std::isfinite(r.humidity)
            && (!savedAt || r.received != savedAt)) {
            savedAt = r.received;
            Snapshot snap{r,local.weight,occupied,fan,light,demo,mode==ControlMode::Automatic,
                          local.motion,esp_timer_get_time()};
            xQueueOverwrite(latest,&snap);
            if (!historyAt || now-historyAt >= HISTORY_INTERVAL_MS) {
                historyAt = now;
                if (!xQueueSend(history,&snap,0)) Serial.println("History full: sample dropped");
            }
            Serial.printf("Packet %lu motion=%d weight=%.1f temp=%.1f demo=%d fan=%d LED=%d\n",
                          r.seq,local.motion,local.weight,r.temp,demo,fan,light);
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

void sendSnapshot(const Snapshot &s, bool historical)
{
    JsonDocument d;
    d["packetNumber"]=s.r.seq; d["motion"]=s.motion; d["soundLevel"]=s.r.sound;
    d["temperatureC"]=s.r.temp; d["humidity"]=s.r.humidity; d["lux"]=s.r.lux;
    d["weightGrams"]=s.weight; d["occupied"]=s.occupied; d["fanOn"]=s.fan;
    d["ledOn"]=s.led; d["demoMode"]=s.demo; d["fanAutomatic"]=s.automatic;
    // Existing dashboard uses uploadedAt as the reading time. Reconstruct capture time
    // from current synced UTC and monotonic age, even for pre-sync buffered samples.
    struct timeval tv;
    gettimeofday(&tv,nullptr);
    int64_t epochMs = int64_t(tv.tv_sec)*1000 + tv.tv_usec/1000;
    d["uploadedAt"]=epochMs-(esp_timer_get_time()-s.capturedUs)/1000;
    String json; serializeJson(d,json);
    String path="/pawnest/gateway1/latest";
    if (historical)
        path=String("/pawnest/gateway1/history/")+s.r.session+"-"+s.r.seq;
    writingHistory=historical;
    writeStarted=millis();
    writeUid=String("write-") + ++requestId;
    uploadInProgress=true;
    database.set<object_t>(firebaseClient,path,object_t(json),onFirebaseResult,writeUid);
}

void cloudTask(void *)
{
    if (!String(FIREBASE_DATABASE_URL).startsWith("https://")) {
        Serial.println("Cloud disabled: set FIREBASE_DATABASE_URL to an https:// URL.");
        for (;;) vTaskDelay(pdMS_TO_TICKS(60000));
    }
    unsigned nextJob = 0;
    for (;;) {
        unsigned long now=millis();
        bool online=maintainWifi(now);
        if (online && !firebaseStarted && time(nullptr)>1700000000) {
            initializeApp(firebaseClient,firebaseApp,getAuth(firebaseAuth),onFirebaseResult,"auth");
            firebaseApp.getApp<RealtimeDatabase>(database);
            database.url(FIREBASE_DATABASE_URL);
            firebaseStarted=true;
        }
        if (ulTaskNotifyTake(pdTRUE,0)) uploadRequested=true;
        if (online && firebaseStarted) {
            firebaseApp.loop();
            now=millis();
            if ((uploadInProgress && now-writeStarted>=FIREBASE_REQUEST_TIMEOUT_MS) ||
                (controlInProgress && now-lastControlPollMs>=FIREBASE_REQUEST_TIMEOUT_MS))
                resetFirebaseTransport();
            if (firebaseApp.ready() && !uploadInProgress && !controlInProgress) {
                Snapshot s;
                // Rotate priority so slow HTTPS responses cannot starve history or controls.
                for (unsigned offset = 0; offset < 3; ++offset) {
                    unsigned job = (nextJob + offset) % 3;
                    if (job == 0 && (uploadRequested || now-lastUploadAttemptMs >= UPLOAD_INTERVAL_MS)
                        && xQueuePeek(latest,&s,0) && now-s.r.received < TEMPERATURE_TIMEOUT_MS) {
                        uploadRequested = false;
                        lastUploadAttemptMs = now;
                        sendSnapshot(s,false);
                    } else if (job == 1 && now-lastControlPollMs >= CONTROL_POLL_INTERVAL_MS) {
                        pollDashboardControls();
                    } else if (job == 2 && now-lastHistoryWrite >= 1000 && xQueuePeek(history,&s,0)) {
                        lastHistoryWrite = now;
                        sendSnapshot(s,true);
                    } else continue;
                    nextJob = (job+1)%3;
                    break;
                }
            }
        }
        Modes current{fanControl,ledControl};
        xQueueOverwrite(modes,&current);
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

void setup()
{
    Serial.begin(115200);
    pinMode(FAN_PIN,OUTPUT); digitalWrite(FAN_PIN,LOW);
    pinMode(LED_PIN,OUTPUT); digitalWrite(LED_PIN,LOW);
    pinMode(PIR_PIN,INPUT);
    Serial2.begin(115200,SERIAL_8N1,UART_RX_PIN,UART_TX_PIN);
    scale.begin(HX711_DT_PIN,HX711_SCK_PIN);
    scale.set_offset(EMPTY_OFFSET); scale.set_scale(COUNTS_PER_GRAM);
    WiFi.mode(WIFI_STA); WiFi.setAutoReconnect(true); WiFi.begin(WIFI_NAME,WIFI_PASSWORD);
    firebaseTls.setCACert(FIREBASE_ROOT_CA);
    configTime(0,0,"time.google.com","pool.ntp.org");
    readings=xQueueCreate(1,sizeof(Reading)); modes=xQueueCreate(1,sizeof(Modes));
    locals=xQueueCreate(1,sizeof(Local)); latest=xQueueCreate(1,sizeof(Snapshot));
    history=xQueueCreate(120,sizeof(Snapshot));
    if (!readings || !modes || !locals || !latest || !history) abort();
    if (xTaskCreate(localTask,"local",3072,nullptr,2,&localHandle)!=pdPASS) abort();
    attachInterrupt(digitalPinToInterrupt(PIR_PIN),motionEdge,CHANGE);
    if (xTaskCreate(uartTask,"uart",4096,nullptr,3,nullptr)!=pdPASS ||
        xTaskCreate(cloudTask,"cloud",12288,nullptr,1,&cloudHandle)!=pdPASS ||
        xTaskCreate(controlTask,"control",4096,nullptr,2,nullptr)!=pdPASS) abort();
}

void loop() { delay(1000); }

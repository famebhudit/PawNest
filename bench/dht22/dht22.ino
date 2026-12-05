#include <Arduino.h>
 #include <DHT.h>

constexpr int DHT_PIN = 33;
DHT dht(DHT_PIN, DHT22);

void setup()
{
    Serial.begin(115200);
    dht.begin();
    Serial.println("PawNest DHT test started");
}

void loop()
{
    delay(2500);

    const float humidity = dht.readHumidity();
    const float temperatureC = dht.readTemperature();

    if (isnan(humidity) || isnan(temperatureC))
    {
        Serial.println("DHT read failed. Check wiring and sensor type.");
        return;
    }

    Serial.printf("Temperature: %.1f C | Humidity: %.1f %%\n",
                  temperatureC, humidity);
}

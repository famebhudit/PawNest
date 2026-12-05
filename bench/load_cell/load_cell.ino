#include <Arduino.h>
#include <HX711.h>
HX711 scale;
void setup() {
    Serial.begin(115200);
    scale.begin(18, 19);
    scale.set_offset(-264800);
    scale.set_scale(486.6667f);
}

void loop() {
    if (scale.wait_ready_timeout(1000)) Serial.printf("%.1f g\n", scale.get_units(10));
    else Serial.println("HX711 unavailable");
    delay(500);
}

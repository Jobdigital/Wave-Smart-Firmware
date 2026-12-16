#include <main.h>
#include "telemetry.h"
#include "wifi_manager.h"

WiFiManager wm;
DHT dht(DHT_PIN, DHT_TYPE);
LiquidCrystal lcd(14, 27, 26, 25, 33, 32);

namespace {
bool s_sensorLoopStarted = false;
uint32_t s_lastSensorRead = 0;

void sensorTick() {
  float humidity = dht.readHumidity();
  float temperature = dht.readTemperature();
  const int soilAdc = analogRead(HW103_PIN);
  uint16_t groundHumidity = map(soilAdc, 4095, 0, 0, 100);

  const bool dhtReadOk = !isnan(humidity) && !isnan(temperature);
  const bool dhtTelemetryOk =
      dhtReadOk && isfinite(humidity) && isfinite(temperature) &&
      humidity >= 0.0f && humidity <= 100.0f && temperature >= -40.0f &&
      temperature <= 80.0f;
  int16_t temperatureTenths = 0;
  int16_t humidityTenths = 0;
  if (dhtTelemetryOk) {
    temperatureTenths = static_cast<int16_t>(lroundf(temperature * 10.0f));
    humidityTenths = static_cast<int16_t>(lroundf(humidity * 10.0f));
  }
  telemetryPublish(dhtTelemetryOk, temperatureTenths, humidityTenths, true,
                   soilAdc, groundHumidity);

  if (!dhtReadOk) {
    Serial.println("Failed to read from DHT sensor!");
    return;
  }

  Serial.print("Humidity: ");
  Serial.print(humidity);
  Serial.println(" %\t");
  Serial.print("Temperature: ");
  Serial.print(temperature);
  Serial.println(" ºC");
  Serial.print("Ground Humidity: ");
  Serial.print(groundHumidity);
  Serial.println(" %");

  if (wm.getConfigPortalActive()) {
    return;
  }
  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.printf("T: %.1fC H: %.1f%%", temperature, humidity);
  lcd.setCursor(0, 1);
  lcd.printf("GH: %d%%", groundHumidity);
}
}  // namespace

void setup() {
  while (!Serial) {
    Serial.begin(BAUD_RATE);
  }

  WiFi.mode(WIFI_STA);  // explicitly set mode, esp defaults to STA+AP
  telemetryBegin();

  dht.begin();
  pinMode(LED_BUILTIN_PIN, OUTPUT);
  digitalWrite(LED_BUILTIN_PIN, HIGH);

  pinMode(HW103_PIN, INPUT_PULLDOWN);

  lcd.begin(16, 2);
  lcd.setCursor(0, 0);
  lcd.print("Bienvenido");
  lcd.setCursor(0, 1);
  lcd.print("a Ecovermic!");
  delay(3000);

  wm.setWebServerCallback([]() {
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print("Conectate a Ecovermic");
    lcd.setCursor(0, 1);
    lcd.print("para configurar WiFi");
  });

  wm.setAPCallback([](WiFiManager *myWiFiManager) {
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print("Conectado a WiFi");
    lcd.setCursor(0, 1);
    lcd.print("SSID: ");
    lcd.print(myWiFiManager->getConfigPortalSSID());
  });

  wm.setSaveConfigCallback([]() {
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print("Guardando WiFi");
    lcd.setCursor(0, 1);
    lcd.print("y reiniciando...");
  });

  wifiManagerBegin();
}

void loop() {
  wifiManagerLoop();

  const uint32_t now = millis();
  if (!s_sensorLoopStarted || now - s_lastSensorRead >= 5000) {
    s_sensorLoopStarted = true;
    s_lastSensorRead = now;
    sensorTick();
  }
  delay(10);
}

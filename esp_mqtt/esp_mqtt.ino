/*
 * Kinetická Dlaždice — ESP8266 (NodeMCU / Wemos D1 Mini)
 *
 * Přijímá JSON z Arduino Nano přes hardware Serial (RX=D9/GPIO3)
 * Odesílá data přes WiFi na MQTT broker
 *
 * Zapojení:
 *   Nano D10 (SoftSerial TX) → ESP8266 RX (GPIO3 / D9)
 *   Nano D11 (SoftSerial RX) ← ESP8266 TX (GPIO1 / D10)
 *   Společná GND
 *
 * Potřebné knihovny:
 *   - ESP8266WiFi       (součást ESP8266 core)
 *   - PubSubClient      (knolleary/pubsubclient)
 *   - ArduinoJson       (v6, blinkinlabs/ArduinoJson)
 */
#include <ESP8266WiFi.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>

// ── KONFIGURACE — upravte dle potřeby ───────────────────────────────────────
const char* WIFI_SSID     = "esp";
const char* WIFI_PASSWORD = "esp12345";

const char* MQTT_BROKER = "58b92a589a2847f2b5ac7947a8177619.s1.eu.hivemq.cloud";
const int   MQTT_PORT   = 8883;
const char* MQTT_USER   = "jurijos";
const char* MQTT_PASS   = "Esp_mqtt1";
const char* MQTT_CLIENT   = "kineticka_dlazdice";

// MQTT topicy
const char* TOPIC_DATA    = "dlazdice/data";
const char* TOPIC_STATUS  = "dlazdice/status";

// Interval reconnect pokusu (ms)
const unsigned long RECONNECT_INTERVAL = 5000;

// ── OBJEKTY ─────────────────────────────────────────────────────────────────
BearSSL::WiFiClientSecure wifiClient;
PubSubClient mqtt(wifiClient);

// ── PROMĚNNÉ ─────────────────────────────────────────────────────────────────
String        serialBuffer = "";
unsigned long lastReconnectAttempt = 0;
#include <WiFiClientSecure.h>
// ── SETUP ────────────────────────────────────────────────────────────────────
void setup() {
  wifiClient.setInsecure();
  Serial.begin(9600);   // Hardware UART — příjem z Nano

  // Krátká pauza, aby se Nano stihlo nastartovat
  delay(2000);

  connectWiFi();

  mqtt.setServer(MQTT_BROKER, MQTT_PORT);
  mqtt.setBufferSize(512);

  connectMQTT();
}

// ── LOOP ─────────────────────────────────────────────────────────────────────
void loop() {
  // Udržení MQTT spojení
  if (!mqtt.connected()) {
    unsigned long now = millis();
    if (now - lastReconnectAttempt > RECONNECT_INTERVAL) {
      lastReconnectAttempt = now;
      connectMQTT();
    }
  } else {
    mqtt.loop();
  }

  // Čtení UART z Nano — čekáme na '\n'
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\n') {
      processLine(serialBuffer);
      serialBuffer = "";
    } else if (c != '\r') {
      serialBuffer += c;
      // Ochrana před přetečením bufferu
      if (serialBuffer.length() > 400) serialBuffer = "";
    }
  }
}

// ── Zpracování přijatého JSON řádku ─────────────────────────────────────────
void processLine(const String& line) {
  if (line.length() < 5) return;

  StaticJsonDocument<256> doc;
  DeserializationError err = deserializeJson(doc, line);

  if (err) {
    publishStatus("json_error");
    return;
  }

  // Validace povinných polí
  if (!doc.containsKey("steps") || !doc.containsKey("energy")) {
    publishStatus("missing_fields");
    return;
  }

  // Sestavení výstupního JSON pro MQTT
  StaticJsonDocument<300> out;
  out["steps"]   = doc["steps"].as<unsigned long>();
  out["energy"]  = doc["energy"].as<float>();
  out["voltage"] = doc["voltage"] | 0.0f;
  out["current"] = doc["current"] | 0.0f;
  out["lux"]     = doc["lux"]     | 0.0f;
  out["led"]     = doc["led"]     | 0;
  out["ts"]      = millis();  // relativní časová značka

  char payload[300];
  serializeJson(out, payload);

  if (mqtt.connected()) {
    mqtt.publish(TOPIC_DATA, payload, true);  // retain = true
  }
}

// ── Odeslání status zprávy ───────────────────────────────────────────────────
void publishStatus(const char* msg) {
  if (mqtt.connected()) {
    mqtt.publish(TOPIC_STATUS, msg, false);
  }
}

// ── WiFi připojení ───────────────────────────────────────────────────────────
void connectWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  int attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts < 20) {
    delay(500);
    attempts++;
  }
}

// ── MQTT připojení ───────────────────────────────────────────────────────────
bool connectMQTT() {
  bool ok;

  if (strlen(MQTT_USER) > 0) {
    ok = mqtt.connect(MQTT_CLIENT, MQTT_USER, MQTT_PASS,
                      TOPIC_STATUS, 0, true, "offline");
  } else {
    ok = mqtt.connect(MQTT_CLIENT, NULL, NULL,
                      TOPIC_STATUS, 0, true, "offline");
  }

  if (ok) {
    mqtt.publish(TOPIC_STATUS, "online", true);
  }

  return ok;
}

/*
 * Kinetická Dlaždice — Arduino Nano
 * 
 * Senzory:
 *   - Piezo/tlačítko (krok)     → D2  (interrupt)
 *   - INA219 (napětí/proud)     → A4 (SDA), A5 (SCL)  [I2C]
 *   - BH1750 (světlo)           → A4 (SDA), A5 (SCL)  [I2C]
 *   - LED pásek (výstup)        → D9  (PWM)
 * 
 * Komunikace s ESP8266:
 *   - Software Serial TX → D10, RX → D11
 *   - Baud rate: 9600
 *   - Formát: JSON přes UART každých 5s
 */

#include <Wire.h>
#include <Adafruit_INA219.h>   // install: Adafruit INA219
#include <BH1750.h>            // install: claws/BH1750
#include <SoftwareSerial.h>

// ── PINY ────────────────────────────────────────────────────────────────────
#define STEP_PIN       2    // piezo / tlačítko (interrupt INT0)
#define LED_PIN        9    // LED pásek (PWM přes MOSFET)
#define ESP_TX         10   // SoftwareSerial TX → ESP8266 RX
#define ESP_RX         11   // SoftwareSerial RX ← ESP8266 TX

// ── OBJEKTY ─────────────────────────────────────────────────────────────────
Adafruit_INA219 ina219;
BH1750 lightMeter;
SoftwareSerial espSerial(ESP_RX, ESP_TX);

// ── PROMĚNNÉ ─────────────────────────────────────────────────────────────────
volatile unsigned long stepCount = 0;
volatile unsigned long lastStepTime = 0;
float totalEnergyWh = 0.0;
unsigned long lastSendTime = 0;
unsigned long lastEnergyTime = 0;

// Práh světla pro přepínání LED (lux)
const float LUX_THRESHOLD = 50.0;
// Interval odesílání dat na ESP (ms)
const unsigned long SEND_INTERVAL = 5000;
// Debounce pro krok (ms)
const unsigned long DEBOUNCE_MS = 300;

// ── INTERRUPT — krok ────────────────────────────────────────────────────────
void IRAM_ATTR onStep() {
  unsigned long now = millis();
  if (now - lastStepTime > DEBOUNCE_MS) {
    stepCount++;
    lastStepTime = now;
  }
}

// ── SETUP ────────────────────────────────────────────────────────────────────
void setup() {
  Serial.begin(9600);         // debug
  espSerial.begin(9600);      // komunikace s ESP8266

  Wire.begin();

  // INA219 — měření výkonu
  if (!ina219.begin()) {
    Serial.println(F("[ERR] INA219 nenalezen!"));
  } else {
    Serial.println(F("[OK]  INA219 OK"));
    ina219.setCalibration_16V_400mA();
  }

  // BH1750 — světelný senzor
  if (!lightMeter.begin(BH1750::CONTINUOUS_HIGH_RES_MODE)) {
    Serial.println(F("[ERR] BH1750 nenalezen!"));
  } else {
    Serial.println(F("[OK]  BH1750 OK"));
  }

  // Krokový senzor
  pinMode(STEP_PIN, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(STEP_PIN), onStep, FALLING);

  // LED výstup
  pinMode(LED_PIN, OUTPUT);
  analogWrite(LED_PIN, 0);

  lastEnergyTime = millis();
  lastSendTime   = millis();

  Serial.println(F("[OK]  Nano připraven"));
}

// ── LOOP ─────────────────────────────────────────────────────────────────────
void loop() {
  unsigned long now = millis();

  // ── Čtení senzorů ──────────────────────────────────────────────────────
  float busVoltage   = ina219.getBusVoltage_V();
  float current_mA   = ina219.getCurrent_mA();
  float power_mW     = ina219.getPower_mW();
  float lux          = lightMeter.readLightLevel();

  // Zabránění záporným hodnotám (šum)
  if (current_mA < 0) current_mA = 0;
  if (power_mW   < 0) power_mW   = 0;

  // ── Akumulace energie (Wh) ─────────────────────────────────────────────
  float dt_h = (now - lastEnergyTime) / 3600000.0;
  totalEnergyWh += (power_mW / 1000.0) * dt_h;  // P[W] * t[h]
  lastEnergyTime = now;

  // ── Ovládání LED podle světla ──────────────────────────────────────────
  if (lux < LUX_THRESHOLD) {
    // Noc — svítit naplno
    analogWrite(LED_PIN, 255);
  } else {
    // Den — LEDky vypnuté, šetříme baterii
    analogWrite(LED_PIN, 0);
  }

  // ── Odeslání dat na ESP8266 každých 5s ────────────────────────────────
  if (now - lastSendTime >= SEND_INTERVAL) {
    sendToESP(stepCount, totalEnergyWh, busVoltage, current_mA, lux);
    lastSendTime = now;
  }

  delay(100);
}

// ── Sestavení a odeslání JSON po UART ───────────────────────────────────────
void sendToESP(unsigned long steps, float energyWh, float voltage,
               float current, float lux) {
  // Jednoduchý JSON bez knihovny
  espSerial.print(F("{\"steps\":"));
  espSerial.print(steps);
  espSerial.print(F(",\"energy\":"));
  espSerial.print(energyWh, 4);
  espSerial.print(F(",\"voltage\":"));
  espSerial.print(voltage, 2);
  espSerial.print(F(",\"current\":"));
  espSerial.print(current, 1);
  espSerial.print(F(",\"lux\":"));
  espSerial.print(lux, 1);
  espSerial.print(F(",\"led\":"));
  espSerial.print(lux < 50.0 ? 1 : 0);
  espSerial.println(F("}"));

  // Debug na Serial monitor
  Serial.print(F("Kroky: ")); Serial.print(steps);
  Serial.print(F(" | Energie: ")); Serial.print(energyWh, 4); Serial.print(F(" Wh"));
  Serial.print(F(" | Napětí: ")); Serial.print(voltage, 2); Serial.print(F(" V"));
  Serial.print(F(" | Proud: ")); Serial.print(current, 1); Serial.print(F(" mA"));
  Serial.print(F(" | Lux: ")); Serial.println(lux, 1);
}

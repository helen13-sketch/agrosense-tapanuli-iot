#define BLYNK_TEMPLATE_ID   "TMPL6hyU2cWUB"
#define BLYNK_TEMPLATE_NAME "AgroSense Tapanuli"
#define BLYNK_AUTH_TOKEN    "bSZAW_9p6i6IPH3HgBRPwQuTF3LG3L8Y"

#include <WiFi.h>
#include <BlynkSimpleEsp32.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <DHT.h>
#include <ESP32Servo.h>

// ================== KONFIGURASI WI-FI & MQTT ==================
const char* WIFI_SSID = "M I C H A E L";
const char* WIFI_PASS = "77777777123";

const char* MQTT_SERVER   = "broker.hivemq.com";
const int   MQTT_PORT     = 1883;
const char* TOPIK_SENSOR  = "iakn/ti/agrosense/sensor";
const char* TOPIK_KONTROL = "iakn/ti/agrosense/kontrol";

// ================== KONFIGURASI LCD & PIN ==================
#define USE_LCD  true
#define LCD_ADDR 0x27
#define LCD_SDA  22
#define LCD_SCL  21

#define PIN_SOIL    34
#define PIN_RAIN    32
#define PIN_LDR     35
#define PIN_DHT     25
#define PIN_RELAY   26
#define PIN_SERVO   33       // 1 Servo saja

#define RELAY_AKTIF_LOW true

// Sudut atap Servo
#define SUDUT_TUTUP 0
#define SUDUT_BUKA  90

// Kalibrasi Sensor
const int SOIL_KERING = 3500;
const int SOIL_BASAH  = 1500;
const int LDR_GELAP   = 4095;
const int LDR_TERANG  = 0;
const int RAIN_KERING = 4095;
const int RAIN_BASAH  = 1500;

// Ambang Logika AUTO
const int   TANAH_KERING_PCT = 40;
const int   TANAH_CUKUP_PCT  = 60;
const int   CAHAYA_TERIK_PCT = 85;
const float SUHU_PANAS_C     = 32.0;
const int   HUJAN_PCT        = 20;
// ===========================================================

#if USE_LCD
  #include <Wire.h>
  #include <LiquidCrystal_I2C.h>
  LiquidCrystal_I2C lcd(LCD_ADDR, 16, 2);
  bool halamanLcd = false;
  unsigned long tLcd = 0;
#endif

DHT dht(PIN_DHT, DHT11);
Servo servo;
WiFiClient wifiClient;
PubSubClient mqtt(wifiClient);

// Status Sistem
bool modeAuto   = true;
bool pompaOn    = false;
bool atapBuka   = true;
bool blynkReady = false;

// Data Sensor
int soilPct = 0, ldrPct = 0, rainPct = 0;
float suhu = 0, lembapUdara = 0;
String statusHujan = "Cerah";
bool soilOk = true, rainOk = true;

unsigned long tSensor = 0, tKirim = 0, tMqtt = 0, tWifi = 0;

// ---------- Aktuator ----------
void setPompa(bool on) {
  pompaOn = on;
  bool level = RELAY_AKTIF_LOW ? !on : on;
  digitalWrite(PIN_RELAY, level ? HIGH : LOW);
  if (blynkReady && Blynk.connected()) Blynk.virtualWrite(V7, pompaOn ? 1 : 0);
}

void setAtap(bool buka) {
  atapBuka = buka;
  servo.write(buka ? SUDUT_BUKA : SUDUT_TUTUP);
  if (blynkReady && Blynk.connected()) Blynk.virtualWrite(V8, atapBuka ? 1 : 0);
}

void setMode(bool autoMode) {
  modeAuto = autoMode;
  if (blynkReady && Blynk.connected()) Blynk.virtualWrite(V6, modeAuto ? 1 : 0);
}

// ---------- Kontrol Masuk dari Blynk ----------
BLYNK_CONNECTED() {
  Serial.println("Blynk Cloud terhubung!");
  Blynk.virtualWrite(V6, modeAuto ? 1 : 0);
  Blynk.virtualWrite(V7, pompaOn ? 1 : 0);
  Blynk.virtualWrite(V8, atapBuka ? 1 : 0);
}

BLYNK_WRITE(V6) {
  setMode(param.asInt() == 1);
  Serial.println(modeAuto ? "Blynk -> Mode: AUTO" : "Blynk -> Mode: MANUAL");
}

BLYNK_WRITE(V7) {
  if (!modeAuto) {
    setPompa(param.asInt() == 1);
    Serial.println(pompaOn ? "Blynk -> Pompa: ON" : "Blynk -> Pompa: OFF");
  } else {
    Blynk.virtualWrite(V7, pompaOn ? 1 : 0);
  }
}

BLYNK_WRITE(V8) {
  if (!modeAuto) {
    setAtap(param.asInt() == 1);
    Serial.println(atapBuka ? "Blynk -> Atap: BUKA" : "Blynk -> Atap: TUTUP");
  } else {
    Blynk.virtualWrite(V8, atapBuka ? 1 : 0);
  }
}

// ---------- Pembacaan Sensor ----------
int bacaRata(int pin) {
  long total = 0;
  for (int i = 0; i < 10; i++) {
    total += analogRead(pin);
    delay(3);
  }
  return total / 10;
}

void bacaSensor() {
  int soilRaw = bacaRata(PIN_SOIL);
  int ldrRaw  = bacaRata(PIN_LDR);
  int rainRaw = bacaRata(PIN_RAIN);

  soilOk = (soilRaw >= 150);
  rainOk = (rainRaw >= 150);

  soilPct = constrain(map(soilRaw, SOIL_KERING, SOIL_BASAH, 0, 100), 0, 100);
  ldrPct  = constrain(map(ldrRaw, LDR_GELAP, LDR_TERANG, 0, 100), 0, 100);
  rainPct = constrain(map(rainRaw, RAIN_KERING, RAIN_BASAH, 0, 100), 0, 100);

  if (rainPct < 20)      statusHujan = "Cerah";
  else if (rainPct < 60) statusHujan = "Gerimis";
  else                   statusHujan = "Hujan Deras";

  float t = dht.readTemperature();
  float h = dht.readHumidity();
  if (!isnan(t)) suhu = t;
  if (!isnan(h)) lembapUdara = h;

  Serial.printf("RAW soil=%d ldr=%d rain=%d | tanah=%d%% cahaya=%d%% hujan=%d%% (%s) "
                "suhu=%.1f udara=%.0f | mode=%s pompa=%s atap=%s\n",
                soilRaw, ldrRaw, rainRaw, soilPct, ldrPct, rainPct,
                statusHujan.c_str(), suhu, lembapUdara,
                modeAuto ? "AUTO" : "MANUAL",
                pompaOn ? "ON" : "OFF",
                atapBuka ? "BUKA" : "TUTUP");
  if (!rainOk) Serial.println("  ! Raindrops ~0: cek kabel VCC/GND/AO->D32");
}

// ---------- Logika AUTO ----------
void jalankanAuto() {
  if (soilOk) {
    if (soilPct < TANAH_KERING_PCT && !pompaOn) setPompa(true);
    else if (soilPct >= TANAH_CUKUP_PCT && pompaOn) setPompa(false);
  } else if (pompaOn) {
    setPompa(false);
  }

  bool hujan = rainOk && (rainPct >= HUJAN_PCT);
  bool terik = (ldrPct > CAHAYA_TERIK_PCT) && (suhu > SUHU_PANAS_C);
  bool harusTutup = hujan || terik;

  if (harusTutup && atapBuka) setAtap(false);
  else if (!harusTutup && !atapBuka) setAtap(true);
}

// ---------- MQTT HiveMQ ----------
void callbackMqtt(char* topic, byte* payload, unsigned int length) {
  String pesan;
  for (unsigned int i = 0; i < length; i++) pesan += (char)payload[i];
  Serial.println("MQTT masuk: " + pesan);

  JsonDocument doc;
  if (deserializeJson(doc, pesan)) return;

  if (doc["mode"].is<const char*>()) {
    String m = doc["mode"].as<String>();
    m.toUpperCase();
    setMode(m == "AUTO");
  }

  if (!modeAuto) {
    if (doc["pompa"].is<const char*>()) {
      String p = doc["pompa"].as<String>();
      p.toUpperCase();
      setPompa(p == "ON");
    }
    if (doc["atap"].is<const char*>()) {
      String a = doc["atap"].as<String>();
      a.toUpperCase();
      setAtap(a == "BUKA");
    }
  }
}

void sambungMqtt() {
  if (mqtt.connected() || WiFi.status() != WL_CONNECTED) return;
  if (millis() - tMqtt < 5000) return;
  tMqtt = millis();
  String id = "agrosense-" + String((uint32_t)ESP.getEfuseMac(), HEX);
  if (mqtt.connect(id.c_str())) {
    mqtt.subscribe(TOPIK_KONTROL);
    Serial.println("MQTT HiveMQ terhubung");
  } else {
    Serial.printf("MQTT gagal, rc=%d\n", mqtt.state());
  }
}

void kirimDataCloud() {
  if (mqtt.connected()) {
    JsonDocument doc;
    doc["tanah"]  = soilPct;
    doc["suhu"]   = suhu;
    doc["udara"]  = lembapUdara;
    doc["cahaya"] = ldrPct;
    doc["hujan"]  = rainPct;
    doc["cuaca"]  = statusHujan;
    doc["mode"]   = modeAuto ? "AUTO" : "MANUAL";
    doc["pompa"]  = pompaOn ? "ON" : "OFF";
    doc["atap"]   = atapBuka ? "BUKA" : "TUTUP";

    char buf[256];
    serializeJson(doc, buf);
    mqtt.publish(TOPIK_SENSOR, buf);
  }

  if (blynkReady && Blynk.connected()) {
    Blynk.virtualWrite(V0, soilPct);
    Blynk.virtualWrite(V1, suhu);
    Blynk.virtualWrite(V2, lembapUdara);
    Blynk.virtualWrite(V3, ldrPct);
    Blynk.virtualWrite(V4, rainPct);
    Blynk.virtualWrite(V5, statusHujan);
  }
}

// ---------- LCD ----------
#if USE_LCD
void tampilLcd() {
  lcd.clear();
  if (!halamanLcd) {
    lcd.setCursor(0, 0);
    lcd.printf("Tnh:%3d%% Cah:%3d%%", soilPct, ldrPct);
    lcd.setCursor(0, 1);
    lcd.printf("Suhu:%2.0fC Ujn:%3d%%", suhu, rainPct);
  } else {
    lcd.setCursor(0, 0);
    lcd.print(modeAuto ? "Mode:AUTO   " : "Mode:MANUAL ");
    lcd.print((mqtt.connected() || (blynkReady && Blynk.connected())) ? "OK" : "--");
    lcd.setCursor(0, 1);
    lcd.print(pompaOn ? "Pmp:ON " : "Pmp:OFF");
    lcd.print(atapBuka ? " Atap:BKA" : " Atap:TTP");
  }
}
#endif

// ---------- Setup & Loop ----------
void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("\n=== AgroSense Tapanuli Booting (1 Servo) ===");

  pinMode(PIN_RELAY, OUTPUT);
  setPompa(false);

  analogReadResolution(12);
  analogSetPinAttenuation(PIN_SOIL, ADC_11db);
  analogSetPinAttenuation(PIN_RAIN, ADC_11db);
  analogSetPinAttenuation(PIN_LDR,  ADC_11db);

  dht.begin();

  // --- Tes gerak awal servo (0° -> 90°) ---
  servo.setPeriodHertz(50);
  servo.attach(PIN_SERVO, 500, 2400);
  Serial.println("Tes Servo: TUTUP (0 derajat)...");
  setAtap(false);
  delay(1000);
  Serial.println("Tes Servo: BUKA (90 derajat)...");
  setAtap(true);
  delay(500);

#if USE_LCD
  Wire.begin(LCD_SDA, LCD_SCL);
  lcd.init();
  lcd.backlight();
  lcd.setCursor(0, 0);
  lcd.print("AgroSense");
  lcd.setCursor(0, 1);
  lcd.print("Tapanuli");
#endif

  Serial.println("Menghubungkan ke Wi-Fi...");
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);

  mqtt.setServer(MQTT_SERVER, MQTT_PORT);
  mqtt.setCallback(callbackMqtt);
  mqtt.setBufferSize(512);
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) {
    if (millis() - tWifi > 15000) {
      tWifi = millis();
      Serial.println("Mencoba sambung Wi-Fi...");
      WiFi.begin(WIFI_SSID, WIFI_PASS);
    }
  } else {
    if (!blynkReady) {
      Serial.println("Wi-Fi terhubung! Memulai Blynk...");
      Blynk.config(BLYNK_AUTH_TOKEN, "blynk.cloud", 80);
      Blynk.connect();
      blynkReady = true;
    }
    Blynk.run();
    sambungMqtt();
    mqtt.loop();
  }

  if (millis() - tSensor >= 2000) {
    tSensor = millis();
    bacaSensor();
    if (modeAuto) jalankanAuto();
  }

  if (millis() - tKirim >= 2000) {
    tKirim = millis();
    kirimDataCloud();
  }

#if USE_LCD
  if (millis() - tLcd >= 3000) {
    tLcd = millis();
    halamanLcd = !halamanLcd;
    tampilLcd();
  }
#endif
}
/*
  VOC Meter - printer-room air monitor: a Sensirion SGP40 VOC sensor on an ESP32
  (Elegoo ESP32 / ESP32-WROOM DevKit). No screen: the readings are on a web page
  (http://voc-meter.local or the board's IP) and as JSON at /api/voc, which DeskCYD's
  Control center can read later.

  It shows how many times more VOCs are in the air than your saved "clean air" baseline,
  plus Sensirion's VOC Index, a 3-hour graph and alert colours.

  Wiring:  SGP40 VIN -> 3V3, GND -> GND, SDA -> GPIO21, SCL -> GPIO22

  Blue LED (GPIO2):  on = Wi-Fi setup open (join "VOC-Meter-Setup" from your phone)
                     off = air is fine, slow blink = elevated, fast blink = high
                     double blink = calibrating, flicker = sensor not found
  BOOT button:       hold 3 s = start (or cancel) the 10-minute "Set clean air"
                     hold 10 s = forget the saved Wi-Fi and restart

  Libraries: ArduinoJson (v7), WiFiManager
*/

#ifndef FW_VERSION
#define FW_VERSION 0
#endif

#include <Wire.h>
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <ArduinoJson.h>
#include <WiFiManager.h>
#include <Preferences.h>
#include <time.h>
#include "sgp40.h"
#include "sensirion_gas_index_algorithm.h"
#include "webpage.h"

#define I2C_SDA 21
#define I2C_SCL 22
#define LED_PIN 2
#define BTN_PIN 0

// ---------- Tuning ----------
const float TICKS_PER_DOUBLING = 870.0f;   // SGP40 datasheet: doubling VOCs lowers SRAW by ~870
const uint32_t WARMUP_S = 3600;            // the sensor meets its specs after about an hour
const uint32_t CALIB_S = 600;              // "Set clean air" averages 10 minutes
const int HIST_N = 360;                    // graph: 360 points x 30 s = 3 hours
const int HIST_STEP_S = 30;
const int BLOCKS_N = 1008;                 // automatic baseline: 10-minute blocks, 7 days
const int BLOCK_S = 600;

// ================================================================
// Meter state
// ================================================================
struct Meter {
  bool sensorOk = false;
  uint32_t lastSensorTry = 0;
  int32_t index = 0;                 // Sensirion VOC Index (0 during its first 45 s)
  float sraw = 0;                    // last 10 s average of the raw signal
  float rawBuf[10] = {0};
  int rawN = 0, rawHead = 0;
  uint32_t uptimeS = 0;              // seconds of good readings since power-on

  // baseline
  bool haveBase = false, manual = false;
  float base = 0;
  uint32_t baseEpoch = 0;            // when it was set (0 = unknown)
  float ratio = 0;                   // x clean air
  int level = 0;                     // 0 good, 1 elevated, 2 high
  bool stale = false;
  uint32_t cleanerFor = 0;           // seconds the air read cleaner than the baseline

  // calibration
  bool calib = false;
  uint32_t calibDone = 0;            // seconds averaged so far
  double calibSum = 0;

  // alert levels (x clean air)
  float yellow = 2.0f, red = 4.0f;

  // graph: raw readings are kept, so the whole graph redraws in "x clean air"
  // as soon as a baseline exists (even for readings taken before it)
  float histS[HIST_N];
  int16_t histI[HIST_N];
  int histN = 0, histHead = 0;
  double accS = 0, accI = 0;
  int accN = 0;

  // automatic baseline: cleanest 10-minute stretch in the last week
  float blocks[BLOCKS_N];
  int blocksN = 0, blocksHead = 0;
  double blkSum = 0;
  int blkN = 0;
  float autoBase = 0;
} m;

GasIndexAlgorithmParams gia;
Preferences prefs;
WiFiManager wm;
WebServer server(80);
bool serverUp = false;
bool portalOpen = false;

uint32_t nowEpoch() {
  time_t t = time(nullptr);
  return t > 1700000000 ? (uint32_t)t : 0;
}

float ratioFor(float sraw) {
  return exp2f((m.base - sraw) / TICKS_PER_DOUBLING);
}

void saveBaseline() {
  prefs.putBool("man", m.manual);
  prefs.putFloat("base", m.base);
  prefs.putUInt("bep", m.baseEpoch);
}

// ================================================================
// Readings: called once a second
// ================================================================
void sampleSensor() {
  uint16_t raw;
  if (!m.sensorOk) {
    if (millis() - m.lastSensorTry < 2000) return;
    m.lastSensorTry = millis();
    m.sensorOk = sgp40::selfTest();
    if (!m.sensorOk) return;
  }
  if (!sgp40::measureRaw(raw)) {
    m.sensorOk = false;
    return;
  }
  m.uptimeS++;
  GasIndexAlgorithm_process(&gia, raw, &m.index);

  m.rawBuf[m.rawHead] = raw;
  m.rawHead = (m.rawHead + 1) % 10;
  if (m.rawN < 10) m.rawN++;
  float s = 0;
  for (int i = 0; i < m.rawN; i++) s += m.rawBuf[i];
  m.sraw = s / m.rawN;
  bool warm = m.uptimeS >= WARMUP_S;

  // calibration: average 10 minutes of raw readings
  if (m.calib) {
    m.calibSum += raw;
    m.calibDone++;
    if (m.calibDone >= CALIB_S) {
      m.calib = false;
      m.base = (float)(m.calibSum / m.calibDone);
      m.manual = true;
      m.haveBase = true;
      m.baseEpoch = nowEpoch();
      m.stale = false;
      m.cleanerFor = 0;
      saveBaseline();
      Serial.printf("clean air baseline saved: %.0f\n", m.base);
    }
  }

  // automatic baseline from 10-minute blocks after warm-up
  if (warm) {
    m.blkSum += raw;
    if (++m.blkN >= BLOCK_S) {
      float avg = (float)(m.blkSum / m.blkN);
      m.blkSum = 0;
      m.blkN = 0;
      m.blocks[m.blocksHead] = avg;
      m.blocksHead = (m.blocksHead + 1) % BLOCKS_N;
      if (m.blocksN < BLOCKS_N) m.blocksN++;
      float best = 0;
      for (int i = 0; i < m.blocksN; i++) if (m.blocks[i] > best) best = m.blocks[i];
      m.autoBase = best;
      prefs.putFloat("abase", m.autoBase);
      if (!m.manual) {
        m.base = m.autoBase;
        m.haveBase = true;
        m.baseEpoch = nowEpoch();
      }
    }
  }

  // x clean air
  if (m.haveBase) {
    m.ratio = ratioFor(m.sraw);
    m.level = m.ratio >= m.red ? 2 : m.ratio >= m.yellow ? 1 : 0;
    // a saved baseline that's dirtier than today's air for 30 min is probably out of date
    if (m.manual && warm && !m.calib) {
      if (m.ratio < 0.8f) m.cleanerFor++;
      else m.cleanerFor = 0;
      if (m.cleanerFor >= 1800) m.stale = true;
    }
  } else {
    m.ratio = 0;
    m.level = m.index > 250 ? 2 : m.index > 150 ? 1 : 0;
  }

  // graph: 30 s averages
  m.accS += raw;
  m.accI += m.index;
  if (++m.accN >= HIST_STEP_S) {
    m.histS[m.histHead] = (float)(m.accS / m.accN);
    m.histI[m.histHead] = (int16_t)(m.accI / m.accN);
    m.histHead = (m.histHead + 1) % HIST_N;
    if (m.histN < HIST_N) m.histN++;
    m.accS = m.accI = 0;
    m.accN = 0;
  }
}

void startCalibration() {
  m.calib = true;
  m.calibDone = 0;
  m.calibSum = 0;
  Serial.println("calibrating clean air (10 min)");
}
void cancelCalibration() { m.calib = false; }

// ================================================================
// LED + BOOT button
// ================================================================
void updateLed(uint32_t now) {
  bool on;
  if (portalOpen) on = true;                                       // Wi-Fi setup
  else if (!m.sensorOk) on = (now / 60) % 2;                       // flicker: no sensor
  else if (m.calib) { uint32_t p = now % 1500; on = p < 120 || (p > 260 && p < 380); }   // double blink
  else if (m.level == 2) on = (now / 150) % 2;                     // fast
  else if (m.level == 1) on = (now / 600) % 2;                     // slow
  else on = false;
  digitalWrite(LED_PIN, on ? HIGH : LOW);
}

void handleButton(uint32_t now) {
  static uint32_t downAt = 0;
  static bool down = false, fired3 = false;
  bool pressed = digitalRead(BTN_PIN) == LOW;
  if (pressed && !down) { down = true; downAt = now; fired3 = false; }
  if (pressed && down && now - downAt >= 10000) {
    Serial.println("forgetting Wi-Fi");
    for (int i = 0; i < 10; i++) { digitalWrite(LED_PIN, i & 1); delay(100); }
    wm.resetSettings();
    ESP.restart();
  }
  if (!pressed && down) {
    down = false;
    uint32_t held = now - downAt;
    if (held >= 3000 && held < 10000 && !fired3) {
      fired3 = true;
      if (m.calib) cancelCalibration();
      else if (m.sensorOk) startCalibration();
    }
  }
}

// ================================================================
// Web page + JSON
// ================================================================
void apiVoc() {
  JsonDocument d;
  d["fw"] = FW_VERSION;
  d["sensor"] = m.sensorOk;
  d["index"] = m.index;
  d["ratio"] = m.haveBase ? roundf(m.ratio * 100) / 100 : 0;
  d["level"] = m.level;
  d["base"] = m.haveBase;
  d["manual"] = m.manual;
  d["baseAge"] = (m.haveBase && m.baseEpoch && nowEpoch()) ? (int32_t)(nowEpoch() - m.baseEpoch) : -1;
  d["warmLeft"] = m.uptimeS < WARMUP_S ? (int32_t)(WARMUP_S - m.uptimeS) : 0;
  d["calib"] = m.calib;
  d["calibLeft"] = m.calib ? (int32_t)(CALIB_S - m.calibDone) : 0;
  d["stale"] = m.stale;
  d["yellow"] = m.yellow;
  d["red"] = m.red;
  d["sraw"] = (int32_t)m.sraw;
  d["rssi"] = WiFi.RSSI();
  if (server.hasArg("hist")) {
    JsonArray r = d["histR"].to<JsonArray>();
    JsonArray i = d["histI"].to<JsonArray>();
    for (int n = 0; n < m.histN; n++) {
      int k = (m.histHead - m.histN + n + HIST_N) % HIST_N;
      r.add(m.haveBase ? roundf(ratioFor(m.histS[k]) * 100) / 100 : 0);
      i.add(m.histI[k]);
    }
  }
  String out;
  serializeJson(d, out);
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.send(200, "application/json", out);
}

void apiCalibrate() {
  String a = server.arg("action");
  if (a == "start" && m.sensorOk) startCalibration();
  else if (a == "cancel") cancelCalibration();
  else if (a == "auto") {                         // go back to the automatic baseline
    m.manual = false;
    m.stale = false;
    m.haveBase = m.autoBase > 0;
    m.base = m.autoBase;
    m.baseEpoch = 0;
    saveBaseline();
  }
  apiVoc();
}

void apiSettings() {
  float y = server.arg("yellow").toFloat(), r = server.arg("red").toFloat();
  if (y >= 1.1f && y <= 50 && r > y && r <= 100) {
    m.yellow = y;
    m.red = r;
    prefs.putFloat("yel", y);
    prefs.putFloat("red", r);
  }
  apiVoc();
}

void startServer() {
  server.on("/", HTTP_GET, []() { server.send_P(200, "text/html", PAGE_HTML); });
  server.on("/api/voc", HTTP_GET, apiVoc);
  server.on("/api/calibrate", HTTP_POST, apiCalibrate);
  server.on("/api/settings", HTTP_POST, apiSettings);
  server.onNotFound([]() { server.send(404, "text/plain", "Not found"); });
  server.begin();
  MDNS.begin("voc-meter");
  MDNS.addService("http", "tcp", 80);
  configTime(0, 0, "pool.ntp.org", "time.google.com");
  serverUp = true;
  Serial.printf("web page: http://voc-meter.local  or  http://%s\n", WiFi.localIP().toString().c_str());
}

// ================================================================
// Setup / loop
// ================================================================
void setup() {
  Serial.begin(115200);
  Serial.printf("\nVOC Meter firmware v%d\n", FW_VERSION);
  pinMode(LED_PIN, OUTPUT);
  pinMode(BTN_PIN, INPUT_PULLUP);

  prefs.begin("vocmeter", false);
  m.manual = prefs.getBool("man", false);
  m.base = prefs.getFloat("base", 0);
  m.baseEpoch = prefs.getUInt("bep", 0);
  m.yellow = prefs.getFloat("yel", 2.0f);
  m.red = prefs.getFloat("red", 4.0f);
  m.autoBase = prefs.getFloat("abase", 0);
  if (m.manual && m.base > 0) m.haveBase = true;
  else if (m.autoBase > 0) { m.base = m.autoBase; m.haveBase = true; m.manual = false; }

  Wire.begin(I2C_SDA, I2C_SCL, 100000);
  GasIndexAlgorithm_init(&gia, GasIndexAlgorithm_ALGORITHM_TYPE_VOC);
  // remember the room for 3 days instead of 12 h, so long prints don't become "normal" as fast
  GasIndexAlgorithm_set_tuning_parameters(&gia, 100, 72, 12, 180, 50, 230);
  m.sensorOk = sgp40::selfTest();
  m.lastSensorTry = millis();
  Serial.println(m.sensorOk ? "SGP40 found" : "SGP40 not found - check SDA 21 / SCL 22 / 3V3 / GND");

  WiFi.mode(WIFI_STA);
  wm.setTitle("VOC Meter");
  wm.setConnectTimeout(20);
  wm.setConfigPortalBlocking(false);              // keep measuring while Wi-Fi is set up
  digitalWrite(LED_PIN, HIGH);
  if (!wm.autoConnect("VOC-Meter-Setup")) portalOpen = true;
  WiFi.setAutoReconnect(true);
}

void loop() {
  static uint32_t nextSample = 0;
  uint32_t now = millis();
  if ((int32_t)(now - nextSample) >= 0) {
    nextSample = now + 1000;
    sampleSensor();
  }
  if (portalOpen) {
    wm.process();
    if (WiFi.status() == WL_CONNECTED) portalOpen = false;
  }
  if (!portalOpen && WiFi.status() == WL_CONNECTED && !serverUp) startServer();
  if (serverUp) server.handleClient();
  handleButton(now);
  updateLed(now);
  delay(5);
}

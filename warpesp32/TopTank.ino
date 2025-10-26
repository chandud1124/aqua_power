#include <WiFi.h>
#include <WiFiUdp.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include "config.h"
#include "common.h"

WiFiUDP udp;
Preferences prefs;
WiFiClientSecure https;

IPAddress sumpIP;
unsigned long lastBroadcast = 0;
unsigned long lastCloudPost = 0;
bool sumpHasWater = false; // from UDP
bool motorRunningRemote = false; // from UDP

// Read manual contacts
ManualLevels readManual() {
  ManualLevels m;
  m.lvl25 = digitalRead(TOP_LVL_25_PIN) == HIGH;
  m.lvl50 = digitalRead(TOP_LVL_50_PIN) == HIGH;
  m.lvl75 = digitalRead(TOP_LVL_75_PIN) == HIGH;
  m.lvl90 = digitalRead(TOP_LVL_90_PIN) == HIGH;
  return m;
}

void postToSump(const char* action, const char* reason) {
  WiFiClient client;
  HTTPClient http;
  String url = String("http://") + SUMP_DEVICE_IP + "/api/motor";
  if (!http.begin(client, url)) return;
  http.addHeader("Content-Type", "application/json");
  http.addHeader("X-Device-Id", DEVICE_ID);
  http.addHeader("X-Api-Key", API_KEY);
  http.addHeader("X-Hmac", HMAC_SECRET);
  StaticJsonDocument<256> doc;
  doc["action"] = action; // start/stop
  doc["reason"] = reason;
  doc["top_manual_level"] = estimateTopPercentage(readManual());
  String body; serializeJson(doc, body);
  int code = http.POST(body);
  http.end();
}

void broadcastStatus(int topManualPct, float ultrasonicPct) {
  StaticJsonDocument<256> doc;
  doc["type"] = "top_status";
  doc["device_id"] = DEVICE_ID;
  doc["mac"] = getMac();
  doc["manual_pct"] = topManualPct;
  doc["ultra_pct"] = ultrasonicPct;
  doc["sump_has_water"] = sumpHasWater;
  String payload; serializeJson(doc, payload);
  udp.beginPacket(IPAddress(255,255,255,255), UDP_PORT);
  udp.print(payload);
  udp.endPacket();
}

void handleUdpRecv() {
  int packetSize = udp.parsePacket();
  if (packetSize <= 0) return;
  String msg; msg.reserve(packetSize);
  while (udp.available()) msg += (char)udp.read();
  StaticJsonDocument<256> doc; DeserializationError err = deserializeJson(doc, msg);
  if (err) return;
  if (doc["type"] == "sump_status") {
    sumpHasWater = doc["float_ok"] | false;
    motorRunningRemote = doc["motor_running"] | false;
  }
}

void postToCloud(int manualPct, float ultraPct) {
  if (String(CLOUD_URL).length() < 8) return;
  https.setInsecure();
  HTTPClient http; if (!http.begin(https, String(CLOUD_URL))) return;
  http.addHeader("Content-Type", "application/json");
  http.addHeader("Authorization", String("Bearer ") + API_KEY);
  http.addHeader("X-Endpoint", "sensor-data");
  StaticJsonDocument<384> doc;
  doc["esp32_id"] = DEVICE_ID;
  doc["device_type"] = "top_tank";
  doc["level_percentage"] = manualPct; // authoritative for control
  doc["sensors"]["ultrasonic_pct"] = ultraPct;
  doc["timestamp"] = millis();
  String body; serializeJson(doc, body);
  http.POST(body); http.end();
}

void setup() {
  Serial.begin(115200);
  pinMode(TOP_TRIG_PIN, OUTPUT);
  pinMode(TOP_ECHO_PIN, INPUT);
  pinMode(TOP_LVL_25_PIN, INPUT_PULLUP);
  pinMode(TOP_LVL_50_PIN, INPUT_PULLUP);
  pinMode(TOP_LVL_75_PIN, INPUT_PULLUP);
  pinMode(TOP_LVL_90_PIN, INPUT_PULLUP);

  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.print("Connecting to WiFi");
  int tries=0; while (WiFi.status()!=WL_CONNECTED && tries<60){ delay(500); Serial.print("."); tries++; }
  Serial.println();
  Serial.println(WiFi.status()==WL_CONNECTED?"WiFi connected":"WiFi failed");
  udp.begin(UDP_PORT);
}

void loop() {
  handleUdpRecv();

  ManualLevels m = readManual();
  int manualPct = estimateTopPercentage(m);
  float dist = ultrasonicDistanceCM(TOP_TRIG_PIN, TOP_ECHO_PIN);
  // Derive ultrasonic percentage roughly if needed (optional)
  float ultraPct = -1;
  if (dist > 0) {
    // example: assume tankHeight 200cm; sensorOffset 20cm
    const float tankHeight = 200.0f, sensorOffset = 20.0f;
    float waterLevel = tankHeight - dist - sensorOffset;
    ultraPct = max(0.0f, min(100.0f, (waterLevel / tankHeight)*100.0f));
  }

  // Motor control decision (manual sensors only)
  // Start if below AUTO_START_LEVEL_MANUAL and sump has water
  // Stop if at/above AUTO_STOP_LEVEL_MANUAL
  static bool lastRequestedRun = false;
  bool wantRun = lastRequestedRun;
  if (manualPct < AUTO_START_LEVEL_MANUAL && sumpHasWater) wantRun = true;
  if (manualPct >= AUTO_STOP_LEVEL_MANUAL) wantRun = false;

  if (wantRun != lastRequestedRun) {
    if (wantRun) postToSump("start", "top_manual_low");
    else postToSump("stop", "top_manual_high");
    lastRequestedRun = wantRun;
  }

  unsigned long now = millis();
  if (now - lastBroadcast > 2000) { // 2s broadcast
    broadcastStatus(manualPct, ultraPct);
    lastBroadcast = now;
  }
  if (now - lastCloudPost > 10000) { // 10s cloud
    postToCloud(manualPct, ultraPct);
    lastCloudPost = now;
  }

  delay(200);
}

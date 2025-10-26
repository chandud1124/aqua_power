#include <WiFi.h>
#include <WiFiUdp.h>
#include <WebServer.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include "config.h"
#include "common.h"

WiFiUDP udp;
WebServer server(COMMAND_PORT_HTTP);
WiFiClientSecure https;
Preferences prefs;

bool motorRunning = false;
bool floatOk = false;
unsigned long motorStartMs = 0;
unsigned long lastBroadcast = 0;
unsigned long lastCloudPost = 0;

void setMotor(bool on) {
  if (on && !floatOk) on = false; // safety
  if (on == motorRunning) return;
  digitalWrite(SUMP_RELAY_PIN, on ? HIGH : LOW);
  motorRunning = on;
  if (on) motorStartMs = millis();
}

void broadcastStatus() {
  StaticJsonDocument<256> doc;
  doc["type"] = "sump_status";
  doc["device_id"] = DEVICE_ID;
  doc["mac"] = getMac();
  doc["float_ok"] = floatOk;
  doc["motor_running"] = motorRunning;
  String payload; serializeJson(doc, payload);
  udp.beginPacket(IPAddress(255,255,255,255), UDP_PORT);
  udp.print(payload);
  udp.endPacket();
}

void postToCloud() {
  if (String(CLOUD_URL).length() < 8) return;
  https.setInsecure();
  HTTPClient http; if (!http.begin(https, String(CLOUD_URL))) return;
  http.addHeader("Content-Type", "application/json");
  http.addHeader("Authorization", String("Bearer ") + API_KEY);
  http.addHeader("X-Endpoint", "sensor-data");
  StaticJsonDocument<384> doc;
  doc["esp32_id"] = DEVICE_ID;
  doc["device_type"] = "sump_tank";
  doc["float_switch"] = floatOk;
  doc["motor_running"] = motorRunning;
  doc["timestamp"] = millis();
  String body; serializeJson(doc, body);
  http.POST(body); http.end();
}

// Simple auth check (optionally extend with HMAC validation)
bool authorize(WebServer &srv) {
  String api = srv.header("X-Api-Key");
  if (api.length() == 0) return false;
  if (api != String(API_KEY)) return false;
  return true;
}

void handleMotorApi() {
  if (!authorize(server)) { server.send(401, "application/json", "{\"error\":\"unauthorized\"}"); return; }
  if (server.method() != HTTP_POST) { server.send(405, "application/json", "{}" ); return; }
  StaticJsonDocument<256> doc; DeserializationError err = deserializeJson(doc, server.arg("plain"));
  if (err) { server.send(400, "application/json", "{\"error\":\"bad_request\"}"); return; }
  const char* action = doc["action"] | "";
  if (strcmp(action, "start")==0) {
    setMotor(true);
  } else if (strcmp(action, "stop")==0) {
    setMotor(false);
  }
  StaticJsonDocument<128> res; res["ok"] = true; res["motor_running"] = motorRunning;
  String out; serializeJson(res, out);
  server.send(200, "application/json", out);
}

void handleStatus() {
  StaticJsonDocument<256> res;
  res["device_id"] = DEVICE_ID;
  res["float_ok"] = floatOk;
  res["motor_running"] = motorRunning;
  String out; serializeJson(res, out);
  server.send(200, "application/json", out);
}

void setup() {
  Serial.begin(115200);
  pinMode(SUMP_FLOAT_PIN, INPUT_PULLUP);
  pinMode(SUMP_RELAY_PIN, OUTPUT);
  pinMode(SUMP_BUZZER_PIN, OUTPUT);
  digitalWrite(SUMP_RELAY_PIN, LOW);
  digitalWrite(SUMP_BUZZER_PIN, LOW);

  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.print("Connecting to WiFi");
  int tries=0; while (WiFi.status()!=WL_CONNECTED && tries<60){ delay(500); Serial.print("."); tries++; }
  Serial.println();
  Serial.println(WiFi.status()==WL_CONNECTED?"WiFi connected":"WiFi failed");

  udp.begin(UDP_PORT);

  server.on("/api/motor", HTTP_POST, handleMotorApi);
  server.on("/status", HTTP_GET, handleStatus);
  server.begin();
}

void loop() {
  server.handleClient();

  floatOk = (digitalRead(SUMP_FLOAT_PIN) == HIGH);
  if (motorRunning) {
    if (!floatOk) setMotor(false); // immediate safety stop
    if (millis() - motorStartMs > (MAX_MOTOR_RUNTIME_SEC*1000UL)) setMotor(false); // max runtime
  }

  unsigned long now = millis();
  if (now - lastBroadcast > 2000) { broadcastStatus(); lastBroadcast = now; }
  if (now - lastCloudPost > 10000) { postToCloud(); lastCloudPost = now; }

  delay(50);
}

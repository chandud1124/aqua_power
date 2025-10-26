#pragma once
#include <Arduino.h>

struct ManualLevels {
  bool lvl25;
  bool lvl50;
  bool lvl75;
  bool lvl90;
};

static inline String getMac() {
  uint8_t mac[6];
  WiFi.macAddress(mac);
  char macStr[18];
  sprintf(macStr, "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  return String(macStr);
}

static inline int estimateTopPercentage(const ManualLevels &m) {
  // Map discrete contacts to buckets (fallback order)
  if (m.lvl90) return 90;
  if (m.lvl75) return 75;
  if (m.lvl50) return 50;
  if (m.lvl25) return 25;
  return 0;
}

static inline float ultrasonicDistanceCM(uint8_t trigPin, uint8_t echoPin) {
  digitalWrite(trigPin, LOW);
  delayMicroseconds(2);
  digitalWrite(trigPin, HIGH);
  delayMicroseconds(10);
  digitalWrite(trigPin, LOW);
  long duration = pulseIn(echoPin, HIGH, 30000);
  if (duration == 0) return -1.0;
  return duration * 0.034f / 2.0f;
}

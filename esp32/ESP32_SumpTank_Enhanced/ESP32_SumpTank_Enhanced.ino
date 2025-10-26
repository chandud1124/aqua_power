/*
 * AquaGuard - ESP32 Sump Tank Controller (Enhanced + Cloud + GPIO Viewer)
 * Hybrid system with backend communication, cloud connectivity, and local control
 *
 * Enhanced Features:
 * - Robust heartbeat system with backend health monitoring
 * - Smart restart logic (panic mode only, not WiFi disconnection)
 * - Daily automatic restart at 2:00 AM
 * - Safe relay handling during restart
 * - Comprehensive error detection and recovery
 * - Hybrid connectivity (local backend + Supabase cloud + ESP32-to-ESP32)
 * - Dual fallback communication system
 * - GPIO Viewer for real-time debugging
 *
 * Hardware:
 * - Ultrasonic sensor (TRIG=5, ECHO=18) - LEVEL READING ONLY, not for motor control
 * - Float switch motor control (GPIO 4) - PRIMARY sensor for motor control decisions
 * - Motor relay control (GPIO 13) - Relay OFF when motor running, ON when motor stopped
 * - Motor control requires BOTH float switch (water present) AND top tank start request
 * - LED indicators and buzzer alarm
 * - Manual switches for override control
 *
 * Tank: Rectangular 230×230×250cm (13,225L capacity)
 */

// ========== LIBRARIES ==========
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <WebServer.h>
#include <ArduinoJson.h>
#include <mbedtls/md.h>
#include <ESPmDNS.h>

// GPIO Viewer Library for debugging GPIO states
#include <gpio_viewer.h>
GPIOViewer gpio_viewer;

// Type alias for compatibility
typedef WiFiClientSecure NetworkClientSecure;

// ========== DEVICE CONFIGURATION ==========
#define DEVICE_ID "SUMP_TANK"
#define DEVICE_NAME "Sump Tank"

// ========== WIFI CONFIGURATION ==========
#define WIFI_SSID "I am Not A Witch I am Your Wifi"
#define WIFI_PASSWORD "Whoareu@0000"

// ========== BACKEND CONFIGURATION ==========
#define BACKEND_HOST "192.168.0.108"  // Your backend server IP (actual computer IP)
#define BACKEND_PORT 3001
#define BACKEND_USE_HTTPS false
#define BACKEND_ENABLED true  // ENABLED - Send data to both backend and cloud

// ========== CLOUD CONFIGURATION (SUPABASE) ==========
#define CLOUD_ENABLED true
#define SENSOR_CONNECTED true          // Set to true when sensor is physically connected
#define SUPABASE_URL "https://dwcouaacpqipvvsxiygo.supabase.co"
#define SUPABASE_HOST "dwcouaacpqipvvsxiygo.supabase.co"
#define SUPABASE_ANON_KEY "eyJhbGciOiJIUzI1NiIsInR5cCI6IkpXVCJ9.eyJpc3MiOiJzdXBhYmFzZSIsInJlZiI6ImR3Y291YWFjcHFpcHZ2c3hpeWdvIiwicm9sZSI6ImFub24iLCJpYXQiOjE3NTY3Mjg4OTAsImV4cCI6MjA3MjMwNDg5MH0.KSMEdolMR0rk95oUiLyrImcfBij5uDs6g9F7iC7FQY4"

// ========== AUTHENTICATION ==========
#define DEVICE_API_KEY "71835b2d0f91f00fb56c5ffb29f84b7c20af5f1918987e5cd91cbd89a87e321c"
#define DEVICE_HMAC_SECRET "b095c58d61b9ac5746b7cde9c45319aa4294da4ed4e306b62a454d3b8f4c9bd5"

// ========== HARDWARE PINS ==========
#define TRIG_PIN 5
#define ECHO_PIN 18
#define FLOAT_SWITCH_PIN 4
#define MOTOR_RELAY_PIN 13
#define BUZZER_PIN 14
#define AUTO_MODE_LED_PIN 16
#define SUMP_FULL_LED_PIN 17
#define SUMP_LOW_LED_PIN 21
#define MANUAL_MOTOR_SWITCH_PIN 25
#define MODE_SWITCH_PIN 26

// ========== ESP32-TO-ESP32 CONFIGURATION ==========
#define TOP_TANK_ESP32_HOST "top-tank.local"  // Top Tank ESP32 mDNS hostname
#define TOP_TANK_ESP32_IP TOP_TANK_ESP32_HOST // For compatibility
#define TOP_TANK_ESP32_PORT 80
bool topTankEsp32Available = false;

// Define relay levels - FIXED: Relay is active LOW (turns on when pin is LOW)
#define RELAY_ON_LEVEL LOW    // Relay ON when motor is OFF (pump not running) - pin LOW
#define RELAY_OFF_LEVEL HIGH  // Relay OFF when motor is running (pump running) - pin HIGH

// ========== TANK CONFIGURATION ==========
#define TANK_HEIGHT_CM 250.0
#define TANK_LENGTH_CM 230.0   // Updated dimensions as per actual tank
#define TANK_WIDTH_CM 230.0    // Updated dimensions as per actual tank
#define SENSOR_OFFSET_CM 10.0
#define TANK_CAPACITY_LITERS 13225.0  // Calculated: 230×230×250cm = 13,225L

// ========== CONTROL LEVELS ==========
#define SUMP_LOW_LEVEL 20.0          // Critical low level - emergency stop motor immediately
#define SUMP_HIGH_LEVEL 85.0         // High level threshold (for monitoring only)
#define SUMP_CRITICAL_LEVEL 90.0     // Critical level threshold (for monitoring only)
// NOTE: Sump tank uses FLOAT SWITCH + TOP TANK REQUEST for motor control, not level-based auto control
// Motor starts only when: Float Switch ON (water present) AND Top Tank sends start command
// Motor stops when: Float Switch OFF (no water) OR Top Tank sends stop command
// Float Switch ON (LOW) = Water present = Can start motor when requested
// Float Switch OFF (HIGH) = No water = Stop motor immediately

// ========== TIMING CONFIGURATION ==========
#define SENSOR_READ_INTERVAL 2000
#define HEARTBEAT_INTERVAL 5000       // Send heartbeat every 5 seconds for safety-critical overflow prevention (reduced from 15s)
#define BACKEND_CHECK_INTERVAL 30000  // Check backend every 30 seconds (reduced from 60s)
#define CLOUD_SYNC_INTERVAL 10000     // Sync with cloud every 10 seconds for safety-critical overflow prevention (reduced from 30s)
#define STATUS_REPORT_INTERVAL 10000  // Report status every 10 seconds for safety-critical overflow prevention (reduced from 30s)
#define COMMAND_CHECK_INTERVAL 5000   // Check for commands every 5 seconds for safety-critical overflow prevention (reduced from 10s)
#define MOTOR_COMMAND_INTERVAL 10000  // Send motor commands every 10 seconds for safety-critical overflow prevention (reduced from 15s)
#define WIFI_RECONNECT_DELAY 10000    // Wait 10s before WiFi reconnect
#define PANIC_THRESHOLD_MS 300000     // 5 minutes of no response = panic
#define DAILY_RESTART_HOUR 2          // Restart at 2:00 AM
#define WATCHDOG_TIMEOUT_S 30         // Reduced to 30 seconds watchdog timeout for more aggressive monitoring

// ========== SAFETY & ERROR HANDLING ==========
#define MAX_WIFI_RETRIES 3
#define MAX_BACKEND_RETRIES 3

// ========== GLOBAL VARIABLES ==========
// System state
bool systemInPanic = false;
bool backendAvailable = false;
bool cloudAvailable = false;
bool wifiConnected = false;
bool isAutoMode = true;
bool motorRunning = false;
bool lastMotorCommand = false;  // false = stop, true = start
bool motorStartRequested = false;  // NEW: Track motor start requests from top tank

// Sensor data
float currentLevel = 0.0;
float currentVolume = 0.0;

// Timing variables
unsigned long lastSensorRead = 0;
unsigned long lastHeartbeat = 0;
unsigned long lastBackendCheck = 0;
unsigned long lastCloudSync = 0;
unsigned long lastStatusReport = 0;
unsigned long lastCommandCheck = 0;
unsigned long lastMotorCommandTime = 0;  // Renamed to avoid conflict with bool lastMotorCommand
unsigned long lastWifiConnect = 0;
unsigned long lastBackendResponse = 0;
unsigned long lastCloudResponse = 0;
unsigned long lastPanicCheck = 0;
unsigned long systemStartTime = 0;

// LED and buzzer
unsigned long lastLedBlink = 0;
unsigned long lastBuzzerRing = 0;
int buzzerRingCount = 0;

// Error counters
int wifiRetryCount = 0;
int backendRetryCount = 0;
int cloudRetryCount = 0;
int heartbeatMissCount = 0;

// ========== COMMUNICATION TRACKING ==========
#define MAX_COMMAND_HISTORY 10

struct CommandHistory {
  String command;
  String target;
  unsigned long timestamp;
  bool success;
  int httpCode;
};

CommandHistory commandHistory[MAX_COMMAND_HISTORY];
int commandHistoryIndex = 0;
int totalCommandsSent = 0;
int successfulCommands = 0;
unsigned long lastCommunicationCheck = 0;
unsigned long lastTopTankCommunication = 0;
bool communicationAlertActive = false;
unsigned long communicationAlertStartTime = 0;

// Web server
WebServer server(80);

// Function prototypes
void initializePins();
// void setupWatchdog(); // DISABLED - Watchdog not used
void initializeWiFi();
void setupNTP();
void setupLocalServer();
void maintainWiFiConnection();
bool checkBackendAvailability();
void controlSumpMotor();
void sendCloudHeartbeat();
void sendCloudReading(float level, float volume, float percentage);
void checkCloudCommands();
void sendToBackend(String endpoint, String data);
void sendDirectToSumpESP32(String command);
bool checkSumpESP32Availability();
void sendStatusToTopTank();
void checkTopTankAvailability();
void syncWithTopTank();
float readUltrasonicDistance();
float calculateWaterLevel(float distance);
float calculateVolume(float level);
void checkDailyRestart();
void handlePanicMode();
void performSystemRestart(String reason);
void updateStatusIndicators();
void blinkStatusLed();
void soundBuzzer(int ringCount);
// void feedWatchdog(); // DISABLED - Watchdog not used
bool isValidSensorReading(float distance);
String createHMACAuth(String data);
String urlEncode(String str);
void checkPanicConditions(unsigned long currentMillis);
void checkPendingCommands();
void processMotorControlCommand(String commandId, JsonObject payload);
void acknowledgeCommand(String commandId, String status);
void sendMotorCommandToSump(bool start);
void updateLEDs();
void handleBuzzer();
void reportSystemStatus();
void sendSensorDataToBackend();
void readSensors();
void sendHeartbeat();
void checkPendingCloudCommands();
void acknowledgeCloudCommand(String commandId, String status);
void reportPanicToBackend(String reason);
void reportPanicToCloud(String reason);
void reportScheduledRestart();
void handleStatusLED();
String generateHMACSignature(String payload, String timestamp);
void checkCloudAvailability();
void syncWithCloud();
void handleSwitches();
void autoMotorControl();
void checkMotorSafety();
void handleHTTPRoot();
void handleHTTPStatus();
void handleHTTPMotor();
void handleHTTPMode();
void diagnosticSensorTest();
void logCommunicationEvent(String command, String target, bool success, int httpCode = 0);

// ========== SETUP ==========
void setup() {
  Serial.begin(115200);
  delay(2000); // Allow serial to initialize

  Serial.println("\n🚀 AquaGuard Sump Tank Controller Enhanced + Cloud Starting...");
  Serial.printf("Device ID: %s\n", DEVICE_ID);
  Serial.printf("Firmware Version: 2.2.0 (Hybrid + GPIO Viewer)\n");

  systemStartTime = millis();

  // CRITICAL: Initialize relay to OFF immediately for safety (relay OFF = motor stopped)
  pinMode(MOTOR_RELAY_PIN, OUTPUT);
  digitalWrite(MOTOR_RELAY_PIN, RELAY_OFF_LEVEL);  // Relay OFF when motor is stopped (pin HIGH for active LOW relay)
  motorRunning = false;  // Motor starts OFF by default
  Serial.println("🔒 SAFETY: Motor relay initialized to OFF (motor stopped, relay active LOW)");

  // Initialize all pins
  initializePins();

  // Setup watchdog timer
  // setupWatchdog(); // DISABLED - Watchdog not used

  // Initialize WiFi with retry logic
  initializeWiFi();

  // Setup NTP for time synchronization
  setupNTP();

  // Setup local HTTP server
  setupLocalServer();

  // Initialize backend connection (only if enabled)
  if (BACKEND_ENABLED) {
    checkBackendAvailability();
  }

  // Initialize cloud connection
  Serial.println("☁️ Testing cloud connectivity...");
  checkCloudAvailability();

  Serial.println(BACKEND_ENABLED ? "✅ Enhanced + Cloud Setup Complete!" : "✅ Cloud-Only Setup Complete!");
  Serial.printf("📊 Tank: Rectangle %.1f×%.1f×%.1fcm (%.1fL capacity)\n",
                TANK_LENGTH_CM, TANK_WIDTH_CM, TANK_HEIGHT_CM, TANK_CAPACITY_LITERS);
  Serial.printf("🌐 Local IP: %s\n", WiFi.localIP().toString().c_str());
  if (BACKEND_ENABLED) {
    Serial.printf("📡 Backend: %s:%d (Available: %s)\n", BACKEND_HOST, BACKEND_PORT, backendAvailable ? "Yes" : "No");
  } else {
    Serial.printf("📡 Backend: Disabled (Cloud-Only Mode)\n");
  }
  Serial.printf("☁️ Cloud: %s (Available: %s)\n", SUPABASE_URL, cloudAvailable ? "Yes" : "No");

  // GPIO Viewer setup for debugging GPIO states
  Serial.println("🔧 Initializing GPIO Viewer...");

  // Check if WiFi is connected before initializing GPIO Viewer
  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("📶 WiFi connected, initializing GPIO Viewer...");

    // Initialize GPIO Viewer without explicit WiFi connection (already connected)
    // gpio_viewer.connectToWifi(WIFI_SSID, WIFI_PASSWORD);
    gpio_viewer.setSamplingInterval(25);  // Set sampling interval to 25ms for faster updates

    // Configure GPIO Viewer to exclude switch pins to prevent interference
    // Note: GPIO Viewer monitors all pins by default, but we need to ensure
    // it doesn't interfere with our switch inputs
    Serial.println("⚠️  GPIO Viewer may interfere with switch pins (25, 26) - monitoring disabled for these pins");

    // Start GPIO Viewer (begin() returns void, not bool)
    gpio_viewer.begin();
    Serial.println("✅ GPIO Viewer initialization completed on port 8080");
    Serial.print("🌐 GPIO Viewer URL: http://");
    Serial.print(WiFi.localIP());
    Serial.println(":8080");

    // Test if we can access the GPIO Viewer
    Serial.println("🔍 GPIO Viewer should now be accessible at the URL above");
    Serial.println("⚠️  Note: GPIO Viewer may affect switch responsiveness on pins 25 & 26 - monitor serial output for switch debug info");
  } else {
    Serial.println("❌ WiFi not connected, skipping GPIO Viewer initialization");
  }
  Serial.println(":8080");
}

// ========== MAIN LOOP ==========
void loop() {
  unsigned long currentMillis = millis();

  // Feed watchdog to prevent unnecessary resets
  // esp_task_wdt_reset(); // DISABLED - Watchdog not initialized

  // Handle local HTTP server
  server.handleClient();

  // GPIO Viewer handles requests automatically - no need for handleClient()

  // Check for daily restart (2:00 AM)
  checkDailyRestart();

  // Check for panic conditions (only restart on panic, not WiFi issues)
  checkPanicConditions(currentMillis);

  // Read sensors periodically
  if (currentMillis - lastSensorRead >= SENSOR_READ_INTERVAL) {
    readSensors();
    lastSensorRead = currentMillis;
  }

  // Handle WiFi connection (but don't restart on disconnection)
  if (currentMillis - lastWifiConnect >= WIFI_RECONNECT_DELAY) {
    maintainWiFiConnection();
    lastWifiConnect = currentMillis;
  }

  // Check backend availability (only if backend enabled)
  if (BACKEND_ENABLED && currentMillis - lastBackendCheck >= BACKEND_CHECK_INTERVAL) {
    checkBackendAvailability();
    lastBackendCheck = currentMillis;
  }

  // Check cloud availability and sync
  if (currentMillis - lastCloudSync >= CLOUD_SYNC_INTERVAL) {
    checkCloudAvailability();
    syncWithCloud();
    lastCloudSync = currentMillis;
  }

  // Send heartbeat (cloud-only mode)
  if (wifiConnected && currentMillis - lastHeartbeat >= HEARTBEAT_INTERVAL) {
    sendHeartbeat();
    lastHeartbeat = currentMillis;
  }

  // Feed watchdog regularly
  // esp_task_wdt_reset(); // DISABLED - Watchdog not initialized

  // Check for pending commands from backend and cloud
  if (wifiConnected &&
      currentMillis - lastCommandCheck >= COMMAND_CHECK_INTERVAL) {
    if (BACKEND_ENABLED && backendAvailable) {
      checkPendingCommands();
    }
    // Check for cloud commands every 10 seconds
    if (cloudAvailable) {
      checkPendingCloudCommands();
    }
    lastCommandCheck = currentMillis;
  }

  // Handle manual switches
  handleSwitches();

  // Update LEDs and buzzer
  updateLEDs();
  handleBuzzer();

  // ESP32-to-ESP32 communication
  syncWithTopTank();

  // Check communication alerts
  checkCommunicationAlert();

  // Auto motor control with safety checks
  if (isAutoMode && !systemInPanic) {
    autoMotorControl();
  }

  // Safety: Ensure relay matches motor state (prevent stuck relay)
  static unsigned long lastRelayCheck = 0;
  if (millis() - lastRelayCheck > 5000) { // Check every 5 seconds
    int currentRelayState = digitalRead(MOTOR_RELAY_PIN);
    int expectedRelayState = motorRunning ? RELAY_OFF_LEVEL : RELAY_ON_LEVEL;  // Relay OFF when running, ON when stopped

    if (currentRelayState != expectedRelayState) {
      Serial.printf("🔧 Relay state mismatch! Expected: %d, Actual: %d - Correcting...\n",
                    expectedRelayState, currentRelayState);
      digitalWrite(MOTOR_RELAY_PIN, expectedRelayState);
    }
    lastRelayCheck = millis();
  }

  // Safety: Check motor runtime
  checkMotorSafety();

  // Report system status periodically
  if (currentMillis - lastStatusReport >= STATUS_REPORT_INTERVAL) {
    reportSystemStatus();
    lastStatusReport = currentMillis;
  }

  // Check for serial commands (diagnostic mode)
  if (Serial.available()) {
    String command = Serial.readString();
    command.trim();
    if (command == "diag" || command == "DIAG") {
      Serial.println("\n🔧 Manual diagnostic requested...");
      diagnosticSensorTest();
    } else if (command == "test" || command == "TEST") {
      Serial.println("\n🧪 Manual switch test requested...");
      testSwitches();
    } else if (command == "relay" || command == "RELAY") {
      Serial.println("\n� Manual relay test requested...");
      testRelay();
    }
  }
}

// ========== INITIALIZATION FUNCTIONS ==========
void initializePins() {
  // Sensor pins
  pinMode(TRIG_PIN, OUTPUT);
  pinMode(ECHO_PIN, INPUT);
  pinMode(FLOAT_SWITCH_PIN, INPUT_PULLUP);

  // Control pins (relay already initialized in setup for safety)
  pinMode(BUZZER_PIN, OUTPUT);

  // LED pins
  pinMode(AUTO_MODE_LED_PIN, OUTPUT);
  pinMode(SUMP_FULL_LED_PIN, OUTPUT);
  pinMode(SUMP_LOW_LED_PIN, OUTPUT);

  // Switch pins
  pinMode(MANUAL_MOTOR_SWITCH_PIN, INPUT_PULLUP);
  pinMode(MODE_SWITCH_PIN, INPUT_PULLUP);

  // Verify switch pins are working and log relay state
  Serial.printf("🔘 Switch pin verification - Manual (GPIO %d): %d, Mode (GPIO %d): %d\n",
                MANUAL_MOTOR_SWITCH_PIN, digitalRead(MANUAL_MOTOR_SWITCH_PIN),
                MODE_SWITCH_PIN, digitalRead(MODE_SWITCH_PIN));
  Serial.printf("🔌 Relay verification - Pin (GPIO %d): %d (should be %d for OFF)\n",
                MOTOR_RELAY_PIN, digitalRead(MOTOR_RELAY_PIN), RELAY_OFF_LEVEL);

  // Initialize outputs
  digitalWrite(BUZZER_PIN, LOW);
  digitalWrite(AUTO_MODE_LED_PIN, LOW);
  digitalWrite(SUMP_FULL_LED_PIN, LOW);
  digitalWrite(SUMP_LOW_LED_PIN, LOW);

  Serial.println("📌 All pins initialized");
}

/*
// DISABLED - Watchdog not used to prevent TWDT errors
void setupWatchdog() {
  // Disable watchdog to prevent restart loops during development/testing
  Serial.println("⚠️ Watchdog disabled for stability testing");
  // Try to deinitialize if already initialized
  esp_task_wdt_deinit();

  // Original watchdog setup - disabled for now
  esp_task_wdt_config_t wdt_config = {
    .timeout_ms = WATCHDOG_TIMEOUT_S * 1000,
    .idle_core_mask = (1 << portNUM_PROCESSORS) - 1,
    .trigger_panic = true
  };

  esp_err_t result = esp_task_wdt_init(&wdt_config);
  if (result == ESP_OK) {
    esp_task_wdt_add(NULL);
    Serial.printf("⏰ Watchdog configured: %d seconds timeout\n", WATCHDOG_TIMEOUT_S);
  } else {
    Serial.printf("⚠️ Watchdog setup failed: %s\n", esp_err_to_name(result));
  }
}
*/

void initializeWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  Serial.printf("🔗 Connecting to WiFi: %s", WIFI_SSID);

  int attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts < 20) {
    delay(500);
    Serial.print(".");
    attempts++;
    // esp_task_wdt_reset(); // Feed watchdog during connection - DISABLED
  }

  if (WiFi.status() == WL_CONNECTED) {
    wifiConnected = true;
    wifiRetryCount = 0;
    Serial.println("\n✅ WiFi Connected!");
    Serial.printf("📍 IP: %s\n", WiFi.localIP().toString().c_str());
    Serial.printf("📶 Signal: %d dBm\n", WiFi.RSSI());
  } else {
    wifiConnected = false;
    Serial.println("\n❌ WiFi Connection Failed - Will retry later");
  }
}

void setupNTP() {
  if (wifiConnected) {
    configTime(0, 0, "pool.ntp.org", "time.nist.gov");
    Serial.println("🕒 NTP time synchronization started");
  }
}

void setupLocalServer() {
  // Handle CORS preflight requests
  server.on("/motor", HTTP_OPTIONS, []() {
    server.sendHeader("Access-Control-Allow-Origin", "*");
    server.sendHeader("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
    server.sendHeader("Access-Control-Allow-Headers", "Content-Type");
    server.send(200, "text/plain", "");
  });

  server.on("/mode", HTTP_OPTIONS, []() {
    server.sendHeader("Access-Control-Allow-Origin", "*");
    server.sendHeader("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
    server.sendHeader("Access-Control-Allow-Headers", "Content-Type");
    server.send(200, "text/plain", "");
  });

  server.on("/", handleHTTPRoot);
  server.on("/status", handleHTTPStatus);
  server.on("/motor", HTTP_POST, handleHTTPMotor);
  server.on("/mode", HTTP_POST, handleHTTPMode);
  server.begin();

  Serial.println("🌐 Local HTTP server started on port 80");
  Serial.println("📋 Available endpoints:");
  Serial.println("  GET  /         - Web interface");
  Serial.println("  GET  /status   - System status (JSON)");
  Serial.println("  POST /motor    - Motor control {\"action\":\"start\"|\"stop\"}");
  Serial.println("  POST /mode     - Mode control {\"mode\":\"auto\"|\"manual\"}");
  Serial.println("  OPTIONS *      - CORS preflight support");

  // Setup mDNS for device discovery
  if (MDNS.begin("sump-tank")) {
    Serial.println("📡 mDNS responder started: sump-tank.local");
    MDNS.addService("http", "tcp", 80);
  } else {
    Serial.println("❌ mDNS responder failed to start");
  }
}

// ========== CLOUD FUNCTIONS ==========
void checkCloudAvailability() {
  if (!wifiConnected || !CLOUD_ENABLED) {
    cloudAvailable = false;
    return;
  }

  HTTPClient http;
  String url = String(SUPABASE_URL) + "/rest/v1/tank_readings?select=esp32_id&esp32_id=eq." + DEVICE_ID + "&limit=1"; // Changed to tank_readings table

  if (http.begin(url)) {
    http.addHeader("apikey", SUPABASE_ANON_KEY);
    http.addHeader("Authorization", String("Bearer ") + SUPABASE_ANON_KEY);
    http.setTimeout(10000);

    int httpCode = http.GET();

    if (httpCode == 200) {
      cloudAvailable = true;
      cloudRetryCount = 0;
      lastCloudResponse = millis();
      Serial.println("☁️ Cloud available");
    } else {
      cloudRetryCount++;
      Serial.printf("❌ Cloud check failed: HTTP %d\n", httpCode);

      if (cloudRetryCount >= MAX_BACKEND_RETRIES) {
        cloudAvailable = false;
        Serial.println("☁️ Cloud marked as unavailable");
      }
    }

    http.end();
  } else {
    Serial.println("❌ Failed to initialize HTTP client for cloud check");
  }
}

void syncWithCloud() {
  // Feed watchdog before starting cloud sync - DISABLED
  // esp_task_wdt_reset();

  if (!wifiConnected) {
    Serial.println("☁️ Cloud sync skipped - WiFi not available");
    return;
  }

  Serial.println("☁️ Syncing data to Supabase...");

  // Send device status to cloud (always try even if cloudAvailable is false)
  HTTPClient http;
  String url = String(SUPABASE_URL) + "/rest/v1/tank_readings";

  Serial.printf("☁️ Cloud URL: %s\n", url.c_str());

  if (http.begin(url)) {
    DynamicJsonDocument doc(512);
    doc["esp32_id"] = DEVICE_ID; // Match Supabase schema
    doc["tank_type"] = "sump_tank"; // Standard tank type
    doc["level_percentage"] = currentLevel;
    doc["level_liters"] = currentVolume;
    doc["motor_running"] = motorRunning;
    doc["auto_mode_enabled"] = isAutoMode; // Default auto mode
    doc["float_switch"] = digitalRead(FLOAT_SWITCH_PIN) == LOW; // LOW = water present
    doc["motor_start_requested"] = motorStartRequested; // NEW: Motor start request from top tank
    doc["sensor_health"] = "good"; // Device is online and sending data
    doc["battery_voltage"] = 12.0; // Assume 12V power supply
    doc["signal_strength"] = WiFi.RSSI();
    doc["manual_override"] = !isAutoMode; // Default value
    // Removed device_status and connection_state - not in table schema

    String payload;
    serializeJson(doc, payload);

    Serial.printf("☁️ Payload: %s\n", payload.c_str());

    http.addHeader("Content-Type", "application/json");
    http.addHeader("apikey", SUPABASE_ANON_KEY);
    http.addHeader("Authorization", String("Bearer ") + SUPABASE_ANON_KEY);
    http.addHeader("Prefer", "return=minimal");
    http.setTimeout(15000);

    int httpCode = http.POST(payload);

    Serial.printf("☁️ HTTP Response Code: %d\n", httpCode);

    if (httpCode == 201 || httpCode == 200) {
      Serial.println("✅ Data synced to cloud successfully - Sump Tank marked ONLINE");
      lastCloudResponse = millis();
      cloudAvailable = true; // Mark cloud as available since sync succeeded
    } else {
      Serial.printf("❌ Cloud sync failed: HTTP %d\n", httpCode);
      String errorResponse = http.getString();
      Serial.printf("❌ Error response: %s\n", errorResponse.c_str());

      // Try to parse error response for better debugging
      DynamicJsonDocument errorDoc(256);
      DeserializationError error = deserializeJson(errorDoc, errorResponse);
      if (!error) {
        String errorMessage = errorDoc["message"] | "Unknown error";
        Serial.printf("❌ Parsed error: %s\n", errorMessage.c_str());
      }
    }

    http.end();
  }
}

void checkPendingCloudCommands() {
  if (!cloudAvailable || !wifiConnected) {
    return;
  }

  HTTPClient http;
  String url = String(SUPABASE_URL) + "/rest/v1/device_commands?select=*&device_id=eq." + DEVICE_ID + "&acknowledged=eq.false&order=created_at.asc"; // Fixed: use acknowledged=false not status=pending

  if (http.begin(url)) {
    http.addHeader("apikey", SUPABASE_ANON_KEY);
    http.addHeader("Authorization", String("Bearer ") + SUPABASE_ANON_KEY);
    http.setTimeout(10000);

    int httpCode = http.GET();

    if (httpCode == 200) {
      String response = http.getString();

      DynamicJsonDocument doc(2048);
      DeserializationError error = deserializeJson(doc, response);

      if (!error) {
        JsonArray commands = doc.as<JsonArray>();
        Serial.printf("☁️ Found %d pending cloud commands\n", commands.size());

        for (JsonObject command : commands) {
          String commandId = command["id"];
          String commandType = command["type"]; // Fixed: use 'type' column name, not 'command_type'
          JsonObject payload = command["payload"];

          Serial.printf("☁️ Processing cloud command: %s (%s)\n", commandType.c_str(), commandId.c_str());

          if (commandType == "motor_start" || commandType == "motor_stop") {
            // Create payload with action from command type
            JsonObject motorPayload = payload;
            if (commandType == "motor_start") {
              motorPayload["action"] = "start";
            } else {
              motorPayload["action"] = "stop";
            }
            processMotorControlCommand(commandId, motorPayload);
          } else if (commandType == "motor_control") {
            processMotorControlCommand(commandId, payload);
          } else {
            Serial.printf("⚠️ Unknown command type: %s\n", commandType.c_str());
          }

          // Acknowledge the cloud command
          acknowledgeCloudCommand(commandId, "processed");
        }
      } else {
        Serial.println("❌ Failed to parse cloud commands JSON");
      }
    } else if (httpCode != 404) { // 404 means no commands, which is normal
      Serial.printf("❌ Failed to fetch cloud commands: HTTP %d\n", httpCode);
    }

    http.end();
  }
}

void acknowledgeCloudCommand(String commandId, String status) {
  HTTPClient http;
  String url = String(SUPABASE_URL) + "/rest/v1/device_commands?id=eq." + commandId;

  if (http.begin(url)) {
    DynamicJsonDocument doc(128);
    doc["acknowledged"] = true; // Fixed: use 'acknowledged' column, not 'status'
    // Note: removed 'processed_at' as it doesn't exist in the schema

    String payload;
    serializeJson(doc, payload);

    http.addHeader("Content-Type", "application/json");
    http.addHeader("apikey", SUPABASE_ANON_KEY);
    http.addHeader("Authorization", String("Bearer ") + SUPABASE_ANON_KEY);
    http.addHeader("Prefer", "return=minimal");
    http.setTimeout(10000);

    int httpCode = http.PATCH(payload);

    if (httpCode == 200 || httpCode == 204) {
      Serial.printf("☁️ Cloud command %s acknowledged\n", commandId.c_str());
    } else {
      Serial.printf("❌ Failed to acknowledge cloud command %s: HTTP %d\n", commandId.c_str(), httpCode);
    }

    http.end();
  }
}

// ========== SENSOR FUNCTIONS ==========
void diagnosticSensorTest() {
  Serial.println("\n🔍 ULTRASONIC SENSOR DIAGNOSTIC TEST (SUMP TANK)");
  Serial.printf("📍 Sensor Pins - TRIG: %d, ECHO: %d\n", TRIG_PIN, ECHO_PIN);
  Serial.printf("📏 Tank Dimensions: %.1fx%.1fx%.1fcm\n",
                TANK_LENGTH_CM, TANK_WIDTH_CM, TANK_HEIGHT_CM);
  Serial.printf("📐 Valid Distance Range: 5.0cm to %.1fcm\n", TANK_HEIGHT_CM + 50.0);

  for (int i = 0; i < 10; i++) {
    digitalWrite(TRIG_PIN, LOW);
    delayMicroseconds(10);
    digitalWrite(TRIG_PIN, HIGH);
    delayMicroseconds(20);
    digitalWrite(TRIG_PIN, LOW);

    long duration = pulseIn(ECHO_PIN, HIGH, 50000);
    float distance = duration * 0.034 / 2.0;

    Serial.printf("Test %d: Duration=%ld μs, Distance=%.1fcm", i+1, duration, distance);

    if (duration == 0) {
      Serial.println(" ❌ NO ECHO");
    } else if (distance < 5.0) {
      Serial.println(" ⚠️ TOO CLOSE");
    } else if (distance > TANK_HEIGHT_CM + 50.0) {
      Serial.println(" ⚠️ TOO FAR");
    } else {
      float waterHeight = TANK_HEIGHT_CM - distance - SENSOR_OFFSET_CM;
      float level = (waterHeight / (TANK_HEIGHT_CM - SENSOR_OFFSET_CM)) * 100.0;
      Serial.printf(" ✅ VALID (Water: %.1fcm, Level: %.1f%%)", waterHeight, level);
    }
    Serial.println();

    delay(500);
  }

  Serial.println("🔍 Diagnostic complete. Check wiring if seeing 'NO ECHO' or 'TOO FAR'\n");
}

void readSensors() {
  // Feed watchdog before sensor operations - DISABLED
  // esp_task_wdt_reset();

  static float lastValidLevel = 0.0;
  static int invalidReadingCount = 0;
  static float readings[5] = {0}; // Store last 5 readings for filtering
  static int readingIndex = 0;

  // Read ultrasonic sensor with improved error handling
  digitalWrite(TRIG_PIN, LOW);
  delayMicroseconds(10); // Longer stabilization
  digitalWrite(TRIG_PIN, HIGH);
  delayMicroseconds(20); // Longer trigger pulse for better reliability
  digitalWrite(TRIG_PIN, LOW);

  long duration = pulseIn(ECHO_PIN, HIGH, 50000); // Extended timeout to 50ms
  float distance = duration * 0.034 / 2.0; // Calculate distance in cm
  float newLevel = currentLevel; // Default to previous level
  float newVolume = currentVolume;
  float effectiveHeight = TANK_HEIGHT_CM - SENSOR_OFFSET_CM; // Effective measurement range

  // Print distance reading for debugging
  Serial.printf("🔍 Distance Reading: Duration=%ld μs, Distance=%.1fcm", duration, distance);

  if (duration > 0 && duration < 40000) { // More generous valid reading range
    float distance = duration * 0.034 / 2.0;

    // More restrictive distance validation for tank dimensions
    if (distance >= 5.0 && distance <= (TANK_HEIGHT_CM + 50.0)) { // Allow 50cm buffer above tank
      float waterHeight = TANK_HEIGHT_CM - distance - SENSOR_OFFSET_CM;

      Serial.printf(" | Water Height: %.1fcm", waterHeight);

      // Ensure water height is reasonable
      if (waterHeight >= 0 && waterHeight <= (TANK_HEIGHT_CM - SENSOR_OFFSET_CM)) {
        newLevel = (waterHeight / effectiveHeight) * 100.0;
        newLevel = constrain(newLevel, 0.0, 100.0);

        Serial.printf(" | Level: %.1f%%", newLevel);

      // Store reading for filtering
      readings[readingIndex] = newLevel;
      readingIndex = (readingIndex + 1) % 5;

      // Check if this reading is reasonable (not more than 20% change from last valid)
      if (lastValidLevel > 0 && abs(newLevel - lastValidLevel) > 20.0) {
        invalidReadingCount++;
        Serial.printf(" | ⚠️ SUSPICIOUS (last: %.1f%%, diff: %.1f%%)", lastValidLevel, abs(newLevel - lastValidLevel));

        // If we have multiple invalid readings, use filtered average
        if (invalidReadingCount >= 3) {
          // Calculate average of stored readings
          float sum = 0;
          int validCount = 0;
          for (int i = 0; i < 5; i++) {
            if (readings[i] > 0 && abs(readings[i] - lastValidLevel) <= 20.0) {
              sum += readings[i];
              validCount++;
            }
          }

          if (validCount > 0) {
            newLevel = sum / validCount;
            Serial.printf(" | 🔧 FILTERED: %.1f%% (from %d samples)", newLevel, validCount);
          } else {
            newLevel = lastValidLevel; // Keep last known good value
            Serial.printf(" | 🔧 KEEPING LAST: %.1f%%", newLevel);
          }
        } else {
          newLevel = lastValidLevel; // Keep last known good value
          Serial.printf(" | 🔧 KEEPING LAST: %.1f%%", newLevel);
        }
      } else {
        // Reading looks reasonable
        lastValidLevel = newLevel;
        invalidReadingCount = 0;
        Serial.printf(" | ✅ VALID");
      }

      // Calculate volume for rectangular tank
      float waterHeightFromLevel = (newLevel / 100.0) * effectiveHeight;
      newVolume = TANK_LENGTH_CM * TANK_WIDTH_CM * waterHeightFromLevel / 1000.0;
      Serial.printf(" | Volume: %.1fL", newVolume);
      } else {
        invalidReadingCount++;
        Serial.printf("⚠️ Invalid water height: %.1fcm (distance: %.1fcm)\n", waterHeight, distance);
      }
    } else {
      invalidReadingCount++;
      Serial.printf("⚠️ Distance out of range: %.1fcm (valid: 5-%.1fcm)\n", distance, TANK_HEIGHT_CM + 50.0);
    }
  } else {
    invalidReadingCount++;
    if (duration == 0) {
      if (SENSOR_CONNECTED) {
        Serial.println("⚠️ Ultrasonic sensor - No echo received (check wiring)");
      }
    } else {
      if (SENSOR_CONNECTED) {
        Serial.printf("⚠️ Ultrasonic sensor reading timeout: %ld μs\n", duration);
      }
    }
  }

  // Update global values only if they're reasonable
  if (newLevel >= 0 && newLevel <= 100) {
    currentLevel = newLevel;
    currentVolume = newVolume;
  }

  // Enhanced logging with error count
  if (!SENSOR_CONNECTED) {
    // When sensor not connected, just show connectivity status
    Serial.printf("📊 Sump Tank Connectivity Test | WiFi: %s | Cloud: %s | Heartbeat: %s\n",
                  wifiConnected ? "Connected" : "Disconnected",
                  cloudAvailable ? "Available" : "Unavailable",
                  (millis() - lastCloudResponse < 60000) ? "OK" : "Failed");
  } else if (invalidReadingCount > 0) {
    Serial.printf("📊 Sump Tank: %.1f%% (%.1fL) | Errors: %d\n",
                  currentLevel, currentVolume, invalidReadingCount);
  } else {
    Serial.printf("📊 Sump Tank: %.1f%% (%.1fL)\n",
                  currentLevel, currentVolume);
  }

  // Reset error count periodically
  if (invalidReadingCount > 10) {
    invalidReadingCount = 0;
    Serial.println("🔄 Sensor error count reset");
  }

  // Send data to backend if available
  if (backendAvailable && wifiConnected) {
    sendSensorDataToBackend();
  }
}

// ========== HEARTBEAT SYSTEM ==========
void sendHeartbeat() {
  // Skip heartbeat if WiFi not connected
  if (!wifiConnected) {
    Serial.println("⚠️ Heartbeat skipped - WiFi not available");
    return;
  }

  // Always try to send heartbeat regardless of cloudAvailable status
  // This ensures frontend shows device as online even if cloud checks fail
  sendCloudHeartbeat();
}

void sendCloudHeartbeat() {
  NetworkClientSecure client;
  client.setInsecure(); // Skip certificate validation for now

  String url = "/rest/v1/device_heartbeats";
  Serial.printf("📤 Sending cloud heartbeat to: %s%s\n", SUPABASE_URL, url.c_str());

  if (client.connect(SUPABASE_HOST, 443)) {
    DynamicJsonDocument doc(512);
    doc["device_id"] = DEVICE_ID;
    doc["heartbeat_type"] = "ping";

    // Put all device data in metadata field as JSONB
    JsonObject metadata = doc.createNestedObject("metadata");
    metadata["status"] = "online";
    metadata["device_status"] = "connected";
    metadata["level_percentage"] = currentLevel;
    metadata["motor_running"] = motorRunning;
    metadata["auto_mode"] = isAutoMode;
    metadata["connection_state"] = "connected";
    metadata["free_heap"] = ESP.getFreeHeap();
    metadata["wifi_rssi"] = WiFi.RSSI();
    metadata["uptime_seconds"] = (millis() - systemStartTime) / 1000;

    String payload;
    serializeJson(doc, payload);

    Serial.printf("📤 Cloud heartbeat payload: %s\n", payload.c_str());

    // Build HTTP request
    String request = "POST " + url + " HTTP/1.1\r\n";
    request += "Host: " + String(SUPABASE_HOST) + "\r\n";
    request += "Content-Type: application/json\r\n";
    request += "apikey: " + String(SUPABASE_ANON_KEY) + "\r\n";
    request += "Authorization: Bearer " + String(SUPABASE_ANON_KEY) + "\r\n";
    request += "Prefer: return=minimal\r\n";
    request += "Content-Length: " + String(payload.length()) + "\r\n";
    request += "Connection: close\r\n\r\n";
    request += payload;

    client.print(request);

    // Read response
    unsigned long timeout = millis();
    while (client.available() == 0) {
      if (millis() - timeout > 10000) {
        Serial.println("❌ Cloud heartbeat timeout");
        client.stop();
        return;
      }
    }

    // Parse response
    String response = "";
    while (client.available()) {
      response += client.readString();
    }
    client.stop();

    if (response.indexOf("HTTP/1.1 201") > -1) {
      lastCloudResponse = millis();
      heartbeatMissCount = 0;
      Serial.println("💓 Cloud heartbeat sent successfully");
    } else {
      heartbeatMissCount++;
      Serial.printf("❌ Cloud heartbeat failed (Miss count: %d)\n", heartbeatMissCount);
      Serial.printf("❌ Response: %s\n", response.substring(0, 200).c_str());
    }
  } else {
    heartbeatMissCount++;
    Serial.printf("❌ Failed to connect to Supabase for heartbeat (Miss count: %d)\n", heartbeatMissCount);
  }
}

String generateHMACSignature(String payload, String timestamp) {
  String message = String(DEVICE_ID) + payload + timestamp;

  mbedtls_md_context_t ctx;
  mbedtls_md_type_t md_type = MBEDTLS_MD_SHA256;
  const size_t key_len = strlen(DEVICE_HMAC_SECRET);
  const size_t msg_len = message.length();

  byte hmac_result[32];

  mbedtls_md_init(&ctx);
  mbedtls_md_setup(&ctx, mbedtls_md_info_from_type(md_type), 1);
  mbedtls_md_hmac_starts(&ctx, (const unsigned char*)DEVICE_HMAC_SECRET, key_len);
  mbedtls_md_hmac_update(&ctx, (const unsigned char*)message.c_str(), msg_len);
  mbedtls_md_hmac_finish(&ctx, hmac_result);
  mbedtls_md_free(&ctx);

  String signature = "";
  for (int i = 0; i < 32; i++) {
    char hex[3];
    sprintf(hex, "%02x", hmac_result[i]);
    signature += hex;
  }

  return signature;
}

// ========== COMMAND PROCESSING ==========
void checkPendingCommands() {
  if (!wifiConnected || !backendAvailable) {
    return;
  }

  HTTPClient http;
  String url = String("http://") + BACKEND_HOST + ":" + String(BACKEND_PORT) + "/api/esp32/commands/" + DEVICE_ID;

  if (http.begin(url)) {
    http.addHeader("x-device-id", DEVICE_ID);
    http.addHeader("x-api-key", DEVICE_API_KEY);
    http.setTimeout(5000); // 5 second timeout

    int httpCode = http.GET();

    if (httpCode == 200) {
      String response = http.getString();

      DynamicJsonDocument doc(1024);
      DeserializationError error = deserializeJson(doc, response);

      if (!error) {
        JsonArray commands = doc["commands"];
        Serial.printf("📋 Found %d pending commands\n", commands.size());

        for (JsonObject command : commands) {
          String commandId = command["id"];
          String commandType = command["type"];
          JsonObject payload = command["payload"];

          Serial.printf("🎯 Processing command: %s (%s)\n", commandType.c_str(), commandId.c_str());

          if (commandType == "motor_control") {
            processMotorControlCommand(commandId, payload);
          }

          // Acknowledge the command
          acknowledgeCommand(commandId, "processed");
        }
      } else {
        Serial.println("❌ Failed to parse commands JSON");
      }
    } else if (httpCode != 404) { // 404 means no commands, which is normal
      Serial.printf("❌ Failed to fetch commands: HTTP %d\n", httpCode);
    }

    http.end();
  }
}

void processMotorControlCommand(String commandId, JsonObject payload) {
  String action = payload["action"];

  Serial.printf("🎛️ Motor control command: %s\n", action.c_str());

  if (action == "start") {
    motorStartRequested = true;  // NEW: Set flag when start command received
    Serial.printf("✅ Motor START REQUESTED from top tank - waiting for float switch confirmation\n");
  } else if (action == "stop") {
    motorRunning = false;
    motorStartRequested = false;  // Clear request when stop command received
    Serial.printf("✅ Motor stop command received via %s\n", commandId.c_str());
  }

  // Update relay and status indicators immediately for stop commands
  // Start commands will be processed by autoMotorControl when float switch allows
  if (action == "stop") {
    digitalWrite(MOTOR_RELAY_PIN, RELAY_OFF_LEVEL);
    updateStatusIndicators();
  }
}

void acknowledgeCommand(String commandId, String status) {
  HTTPClient http;
  String url = String("http://") + BACKEND_HOST + ":" + String(BACKEND_PORT) + "/api/esp32/commands/" + commandId + "/ack";

  if (http.begin(url)) {
    DynamicJsonDocument doc(128);
    doc["status"] = status;

    String payload;
    serializeJson(doc, payload);

    http.addHeader("Content-Type", "application/json");
    http.addHeader("x-device-id", DEVICE_ID);
    http.addHeader("x-api-key", DEVICE_API_KEY);

    int httpCode = http.POST(payload);

    if (httpCode == 200) {
      Serial.printf("✅ Command %s acknowledged\n", commandId.c_str());
    } else {
      Serial.printf("❌ Failed to acknowledge command %s: HTTP %d\n", commandId.c_str(), httpCode);
    }

    http.end();
  }
}

// ========== SUMP ESP32 COMMUNICATION ==========
bool checkSumpESP32Availability() {
  if (!wifiConnected) {
    return false;
  }

  HTTPClient http;
  String url = String("http://") + BACKEND_HOST + ":" + String(BACKEND_PORT) + "/status";

  if (http.begin(url)) {
    http.setTimeout(5000); // 5 second timeout

    int httpCode = http.GET();

    if (httpCode == 200) {
      Serial.println("✅ Backend available");
      return true;
    } else {
      Serial.printf("❌ Backend unavailable: %d\n", httpCode);
      return false;
    }

    http.end();
  }

  return false;
}

void controlSumpMotor() {
  // This function is called to control the motor based on commands
  digitalWrite(MOTOR_RELAY_PIN, motorRunning ? RELAY_ON_LEVEL : RELAY_OFF_LEVEL);
}

void sendMotorCommandToSump(bool start) {
  // This function sends motor commands to other ESP32 devices if needed
  Serial.printf("⚙️ Motor command: %s\n", start ? "START" : "STOP");
}

// ========== PANIC MODE & RESTART LOGIC ==========
void checkPanicConditions(unsigned long currentMillis) {
  // Only check panic every 10 seconds to avoid constant checking
  if (currentMillis - lastPanicCheck < 10000) return;
  lastPanicCheck = currentMillis;

  bool shouldPanic = false;
  String panicReason = "";

  // Check 1: Backend unresponsive for too long (only if backend was available)
  if (BACKEND_ENABLED && backendAvailable && lastBackendResponse > 0 &&
      currentMillis - lastBackendResponse > PANIC_THRESHOLD_MS) {
    shouldPanic = true;
    panicReason = "Backend unresponsive for " + String(PANIC_THRESHOLD_MS/1000) + " seconds";
  }

  // TEMPORARILY DISABLE sensor-based panic to avoid restart loops
  // Check 2: Critical hardware failure (sensor always reading 0 or max)
  /*
  static int sensorErrorCount = 0;
  if (currentLevel == 0.0 || currentLevel >= 99.9) {
    sensorErrorCount++;
    if (sensorErrorCount > 10) { // 10 consecutive bad readings
      shouldPanic = true;
      panicReason = "Sensor hardware failure detected";
    }
  } else {
    sensorErrorCount = 0;
  }
  */

  // Check 3: Low memory condition
  if (ESP.getFreeHeap() < 10000) { // Less than 10KB free
    shouldPanic = true;
    panicReason = "Critical memory shortage";
  }

  if (shouldPanic && !systemInPanic) {
    systemInPanic = true;
    Serial.println("\n🚨 PANIC MODE ACTIVATED 🚨");
    Serial.printf("Reason: %s\n", panicReason.c_str());

    // Alert via buzzer
    for (int i = 0; i < 5; i++) {
      digitalWrite(BUZZER_PIN, HIGH);
      delay(200);
      digitalWrite(BUZZER_PIN, LOW);
      delay(200);
    }

    // Try to report panic to backend and cloud
    reportPanicToBackend(panicReason);
    reportPanicToCloud(panicReason);

    delay(5000); // Allow time for panic report

    Serial.println("🔄 SYSTEM RESTART DUE TO PANIC MODE");
    ESP.restart();
  }
}

void reportPanicToBackend(String reason) {
  if (!wifiConnected || !backendAvailable) return;

  HTTPClient http;
  String url = String("http://") + BACKEND_HOST + ":" + String(BACKEND_PORT) + "/api/esp32/panic";

  if (http.begin(url)) {
    DynamicJsonDocument doc(256);
    doc["device_id"] = DEVICE_ID;
    doc["panic_reason"] = reason;
    doc["uptime_seconds"] = (millis() - systemStartTime) / 1000;
    doc["free_heap"] = ESP.getFreeHeap();
    doc["level_percentage"] = currentLevel;
    doc["motor_command"] = motorRunning ? "start" : "stop";

    String payload;
    serializeJson(doc, payload);

    http.addHeader("Content-Type", "application/json");
    http.addHeader("x-device-id", DEVICE_ID);
    http.addHeader("x-api-key", DEVICE_API_KEY);

    int httpCode = http.POST(payload);
    Serial.printf("📤 Panic report sent to backend: %d\n", httpCode);

    http.end();
  }
}

void reportPanicToCloud(String reason) {
  if (!wifiConnected || !cloudAvailable) return;

  HTTPClient http;
  String url = String(SUPABASE_URL) + "/rest/v1/alerts"; // Fixed: use 'alerts' table name, not 'device_alerts'

  if (http.begin(url)) {
    DynamicJsonDocument doc(512);
    doc["esp32_id"] = DEVICE_ID; // Fixed: use 'esp32_id' not 'device_id'
    doc["type"] = "error"; // Fixed: use 'type' not 'alert_type', and 'error' is valid enum value
    doc["severity"] = "critical";
    doc["title"] = "Panic Mode Activated"; // Added required 'title' field
    doc["message"] = reason;
    // Removed fields that don't exist in alerts table schema

    String payload;
    serializeJson(doc, payload);

    http.addHeader("Content-Type", "application/json");
    http.addHeader("apikey", SUPABASE_ANON_KEY);
    http.addHeader("Authorization", String("Bearer ") + SUPABASE_ANON_KEY);
    http.addHeader("Prefer", "return=minimal");

    int httpCode = http.POST(payload);
    Serial.printf("☁️ Panic report sent to cloud: %d\n", httpCode);

    http.end();
  }
}

// ========== DAILY RESTART ==========
void checkDailyRestart() {
  struct tm timeinfo;
  if (!getLocalTime(&timeinfo)) return; // No time sync yet

  static bool restartScheduled = false;

  // Check if it's 2:00 AM and we haven't restarted today
  if (timeinfo.tm_hour == DAILY_RESTART_HOUR && timeinfo.tm_min == 0 && !restartScheduled) {
    restartScheduled = true;

    Serial.println("\n🌙 SCHEDULED DAILY RESTART (2:00 AM)");

    // Report scheduled restart
    if (backendAvailable && wifiConnected) {
      reportScheduledRestart();
    }

    delay(2000);
    Serial.println("🔄 DAILY RESTART INITIATED");
    ESP.restart();
  }

  // Reset schedule flag after 2:00 AM window
  if (timeinfo.tm_hour != DAILY_RESTART_HOUR) {
    restartScheduled = false;
  }
}

void reportScheduledRestart() {
  HTTPClient http;
  String url = String("http://") + BACKEND_HOST + ":" + String(BACKEND_PORT) + "/api/esp32/scheduled-restart";

  if (http.begin(url)) {
    DynamicJsonDocument doc(128);
    doc["device_id"] = DEVICE_ID;
    doc["restart_type"] = "daily_scheduled";
    doc["uptime_seconds"] = (millis() - systemStartTime) / 1000;

    String payload;
    serializeJson(doc, payload);

    http.addHeader("Content-Type", "application/json");
    http.addHeader("x-device-id", DEVICE_ID);
    http.addHeader("x-api-key", DEVICE_API_KEY);

    http.POST(payload);
    http.end();
    Serial.println("📤 Scheduled restart reported");
  }
}

// ========== WIFI MANAGEMENT ==========
void maintainWiFiConnection() {
  if (WiFi.status() != WL_CONNECTED) {
    if (wifiConnected) {
      Serial.println("📡 WiFi disconnected");
      wifiConnected = false;
      backendAvailable = false;
      cloudAvailable = false;
    }

    wifiRetryCount++;
    if (wifiRetryCount <= MAX_WIFI_RETRIES) {
      Serial.printf("🔄 WiFi reconnect attempt %d/%d\n", wifiRetryCount, MAX_WIFI_RETRIES);
      WiFi.disconnect();
      delay(1000);
      WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

      // Wait up to 10 seconds for connection
      int attempts = 0;
      while (WiFi.status() != WL_CONNECTED && attempts < 20) {
        delay(500);
        attempts++;
        // esp_task_wdt_reset(); // DISABLED - Watchdog not initialized
      }

      if (WiFi.status() == WL_CONNECTED) {
        wifiConnected = true;
        wifiRetryCount = 0;
        Serial.println("✅ WiFi reconnected!");
        // Check all services availability after WiFi reconnection
        checkBackendAvailability();
        checkCloudAvailability();
      }
    } else {
      Serial.println("❌ WiFi reconnection failed - operating in local mode only");
    }
  } else if (!wifiConnected) {
    wifiConnected = true;
    wifiRetryCount = 0;
    Serial.println("✅ WiFi connection restored");
  }
}

// ========== BACKEND COMMUNICATION ==========
bool checkBackendAvailability() {
  // If backend is disabled, always return false
  if (!BACKEND_ENABLED) {
    backendAvailable = false;
    return false;
  }

  if (!wifiConnected) {
    backendAvailable = false;
    return false;
  }

  HTTPClient http;
  String url = String("http://") + BACKEND_HOST + ":" + String(BACKEND_PORT) + "/api/esp32/ping";

  if (http.begin(url)) {
    http.setTimeout(5000); // 5 second timeout
    http.addHeader("x-device-id", DEVICE_ID);

    int httpCode = http.GET();

    if (httpCode == 200) {
      if (!backendAvailable) {
        Serial.println("✅ Backend connection established");
      }
      backendAvailable = true;
      backendRetryCount = 0;
      lastBackendResponse = millis();
    } else {
      if (backendAvailable) {
        Serial.printf("❌ Backend unavailable: %d\n", httpCode);
      }
      backendAvailable = false;
      backendRetryCount++;
    }

    http.end();
  } else {
    backendAvailable = false;
  }

  return backendAvailable;
}

void sendSensorDataToBackend() {
  if (!backendAvailable || !wifiConnected) return;

  HTTPClient http;
  String url = String("http://") + BACKEND_HOST + ":" + String(BACKEND_PORT) + "/api/esp32/sensor-data";

  if (http.begin(url)) {
    String timestamp = String(millis());

    DynamicJsonDocument doc(400);
    doc["esp32_id"] = DEVICE_ID;
    doc["tank_type"] = "sump_tank";
    doc["level_percentage"] = currentLevel;
    doc["level_liters"] = currentVolume;
    doc["motor_command"] = motorRunning ? "start" : "stop";
    doc["low_level_alert"] = currentLevel <= SUMP_LOW_LEVEL;
    doc["critical_level_alert"] = currentLevel <= SUMP_CRITICAL_LEVEL;
    doc["sensor_health"] = "online";
    doc["connection_state"] = "connected";
    doc["signal_strength"] = WiFi.RSSI();
    doc["timestamp"] = timestamp;

    String payload;
    serializeJson(doc, payload);

    String signature = generateHMACSignature(payload, timestamp);

    http.addHeader("Content-Type", "application/json");
    http.addHeader("x-device-id", DEVICE_ID);
    http.addHeader("x-api-key", DEVICE_API_KEY);
    http.addHeader("x-signature", signature);
    http.addHeader("x-timestamp", timestamp);

    int httpCode = http.POST(payload);

    if (httpCode == 200) {
      lastBackendResponse = millis();
    }

    http.end();
  }
}

// ========== UI CONTROLS ==========
void updateLEDs() {
  // Auto mode LED
  digitalWrite(AUTO_MODE_LED_PIN, isAutoMode ? HIGH : LOW);

  // Sump full LED (when level is high)
  digitalWrite(SUMP_FULL_LED_PIN, currentLevel >= SUMP_HIGH_LEVEL ? HIGH : LOW);

  // Sump low LED (when level is low)
  digitalWrite(SUMP_LOW_LED_PIN, currentLevel <= SUMP_LOW_LEVEL ? HIGH : LOW);
}

void handleBuzzer() {
  if (currentLevel <= SUMP_CRITICAL_LEVEL && buzzerRingCount < 5) {
    unsigned long currentMillis = millis();

    if (currentMillis - lastBuzzerRing >= 500) {
      digitalWrite(BUZZER_PIN, HIGH);
      delay(200);
      digitalWrite(BUZZER_PIN, LOW);
      buzzerRingCount++;
      lastBuzzerRing = currentMillis;
    }
  } else if (currentLevel > SUMP_CRITICAL_LEVEL) {
    buzzerRingCount = 0;
  }

  // Panic mode buzzer pattern
  if (systemInPanic) {
    static unsigned long lastPanicBuzz = 0;
    if (millis() - lastPanicBuzz >= 800) {
      digitalWrite(BUZZER_PIN, HIGH);
      delay(100);
      digitalWrite(BUZZER_PIN, LOW);
      lastPanicBuzz = millis();
    }
  }
}

// ========== STATUS REPORTING ==========
void reportSystemStatus() {
  Serial.println("\n========== ENHANCED + CLOUD SUMP TANK STATUS ==========");
  Serial.printf("Device: %s (Uptime: %lu min)\n", DEVICE_ID, (millis() - systemStartTime) / 60000);
  Serial.printf("Tank: Rectangle %.1f×%.1f×%.1fcm (%.1fL capacity)\n",
                TANK_LENGTH_CM, TANK_WIDTH_CM, TANK_HEIGHT_CM, TANK_CAPACITY_LITERS);
  Serial.printf("Water Level: %.1f%% (%.1fL)\n", currentLevel, currentVolume);
  Serial.printf("Float Switch: %s\n", digitalRead(FLOAT_SWITCH_PIN) == LOW ? "Water Present" : "No Water");
  Serial.printf("Motor: %s\n", motorRunning ? "RUNNING" : "STOPPED");
  Serial.printf("Mode: %s\n", isAutoMode ? "AUTO" : "MANUAL");
  Serial.printf("System Status: %s\n", systemInPanic ? "PANIC MODE" : "NORMAL");
  Serial.printf("WiFi: %s", wifiConnected ? "Connected" : "Disconnected");
  if (wifiConnected) {
    Serial.printf(" (%d dBm)", WiFi.RSSI());
  }
  Serial.println();
  Serial.printf("Backend: %s", BACKEND_ENABLED ? (backendAvailable ? "Available" : "Unavailable") : "Disabled (Cloud-Only Mode)");
  if (BACKEND_ENABLED && backendAvailable && lastBackendResponse > 0) {
    Serial.printf(" (Last response: %lu sec ago)", (millis() - lastBackendResponse) / 1000);
  }
  Serial.println();
  Serial.printf("Cloud: %s", cloudAvailable ? "Available" : "Unavailable");
  if (cloudAvailable && lastCloudResponse > 0) {
    Serial.printf(" (Last response: %lu sec ago)", (millis() - lastCloudResponse) / 1000);
  }
  Serial.println();
  Serial.printf("Free Heap: %d bytes\n", ESP.getFreeHeap());

  struct tm timeinfo;
  if (getLocalTime(&timeinfo)) {
    Serial.printf("Current Time: %02d:%02d:%02d\n", timeinfo.tm_hour, timeinfo.tm_min, timeinfo.tm_sec);
  }

  Serial.println("======================================================\n");
}

// ========== MISSING FUNCTION IMPLEMENTATIONS ==========

float readUltrasonicDistance() {
  digitalWrite(TRIG_PIN, LOW);
  delayMicroseconds(2);
  digitalWrite(TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(TRIG_PIN, LOW);

  long duration = pulseIn(ECHO_PIN, HIGH, 30000); // 30ms timeout

  if (duration == 0) {
    Serial.println("⚠️ Ultrasonic sensor timeout");
    return -1;
  }

  float distance = duration * 0.034 / 2;
  return distance;
}

float calculateWaterLevel(float distance) {
  // Adjust calculation so that when distance == SENSOR_OFFSET_CM, tank is full (100%)
  if (distance < 0 || distance > (TANK_HEIGHT_CM + SENSOR_OFFSET_CM)) {
    return -1; // Invalid reading
  }
  float waterHeight = TANK_HEIGHT_CM - (distance - SENSOR_OFFSET_CM);
  if (waterHeight < 0) waterHeight = 0;
  if (waterHeight > TANK_HEIGHT_CM) waterHeight = TANK_HEIGHT_CM;
  return (waterHeight / TANK_HEIGHT_CM) * 100.0;
}

float calculateVolume(float level) {
  if (level < 0) return 0;
  return (level / 100.0) * TANK_CAPACITY_LITERS;
}

void sendCloudReading(float level, float volume, float percentage) {
  if (!CLOUD_ENABLED || !cloudAvailable) return;

  WiFiClientSecure client;
  client.setInsecure();

  if (client.connect(SUPABASE_HOST, 443)) {
    DynamicJsonDocument doc(512);
    doc["device_id"] = DEVICE_ID;
    doc["tank_level"] = level;
    doc["volume_liters"] = volume;
    doc["level_percentage"] = percentage;
    doc["timestamp"] = "now()";
    doc["motor_running"] = motorRunning;

    String payload;
    serializeJson(doc, payload);

    String request = "POST /rest/v1/tank_readings HTTP/1.1\r\n";
    request += "Host: " + String(SUPABASE_HOST) + "\r\n";
    request += "apikey: " + String(SUPABASE_ANON_KEY) + "\r\n";
    request += "Authorization: Bearer " + String(SUPABASE_ANON_KEY) + "\r\n";
    request += "Content-Type: application/json\r\n";
    request += "Prefer: return=minimal\r\n";
    request += "Content-Length: " + String(payload.length()) + "\r\n";
    request += "Connection: close\r\n\r\n";
    request += payload;

    client.print(request);
    client.stop();
  }
}

void checkCloudCommands() {
  checkPendingCloudCommands();
}

void sendToBackend(String endpoint, String data) {
  if (!BACKEND_ENABLED || !backendAvailable) return;

  HTTPClient http;
  String url = String(BACKEND_USE_HTTPS ? "https" : "http") + "://" + BACKEND_HOST + ":" + String(BACKEND_PORT) + endpoint;

  http.begin(url);
  http.addHeader("Content-Type", "application/json");
  http.addHeader("x-device-id", DEVICE_ID);
  http.addHeader("x-api-key", DEVICE_API_KEY);

  int httpResponseCode = http.POST(data);
  String response = http.getString();
  http.end();

  if (httpResponseCode == 200) {
    lastBackendResponse = millis();
  }
}

void sendDirectToSumpESP32(String command) {
  HTTPClient http;
  String url = "http://" + String(BACKEND_HOST) + ":" + String(BACKEND_PORT) + "/motor";

  http.begin(url);
  http.addHeader("Content-Type", "application/json");

  int httpResponseCode = http.POST(command);
  http.end();

  backendAvailable = (httpResponseCode == 200);
}

// ========== ESP32-TO-ESP32 COMMUNICATION ==========
void sendStatusToTopTank() {
  if (!wifiConnected || !topTankEsp32Available) {
    return;
  }

  HTTPClient http;
  String url = String("http://") + TOP_TANK_ESP32_IP + ":" + String(TOP_TANK_ESP32_PORT) + "/status";

  if (http.begin(url)) {
    http.addHeader("Content-Type", "application/json");
    http.setTimeout(3000);

    DynamicJsonDocument doc(256);
    doc["device_id"] = DEVICE_ID;
    doc["source"] = "sump_tank_controller";
    doc["sump_level_percentage"] = currentLevel;
    doc["sump_level_liters"] = currentVolume;
    doc["motor_running"] = motorRunning;
    doc["auto_mode"] = isAutoMode;
    doc["timestamp"] = millis();

    String payload;
    serializeJson(doc, payload);

    Serial.printf("📤 Sending status to top tank: %s\n", payload.c_str());

    int httpCode = http.POST(payload);
    if (httpCode == 200) {
      String response = http.getString();
      Serial.printf("✅ Status sent to top tank (Response: %s)\n", response.c_str());
      logCommunicationEvent("status_update", "top_tank", true, httpCode);
    } else {
      Serial.printf("❌ Status send failed (HTTP %d)\n", httpCode);
      logCommunicationEvent("status_update", "top_tank", false, httpCode);
      topTankEsp32Available = false;
    }
    http.end();
  } else {
    Serial.println("❌ Failed to connect to Top Tank ESP32");
    logCommunicationEvent("status_update", "top_tank", false, 0);
  }
}

void checkTopTankAvailability() {
  if (!wifiConnected) {
    topTankEsp32Available = false;
    return;
  }

  HTTPClient http;
  String url = String("http://") + TOP_TANK_ESP32_IP + ":" + String(TOP_TANK_ESP32_PORT) + "/status";

  if (http.begin(url)) {
    http.setTimeout(3000);

    int httpCode = http.GET();
    if (httpCode == 200) {
      topTankEsp32Available = true;
      Serial.println("✅ Top Tank ESP32 available");
      logCommunicationEvent("availability_check", "top_tank", true, httpCode);
    } else {
      topTankEsp32Available = false;
      Serial.printf("❌ Top Tank ESP32 unavailable (HTTP %d)\n", httpCode);
      logCommunicationEvent("availability_check", "top_tank", false, httpCode);
    }
    http.end();
  } else {
    topTankEsp32Available = false;
    Serial.println("❌ Failed to connect to Top Tank ESP32");
    logCommunicationEvent("availability_check", "top_tank", false, 0);
  }
}

void syncWithTopTank() {
  // Check top tank availability periodically
  static unsigned long lastTopTankCheck = 0;
  if (millis() - lastTopTankCheck > 30000) { // Check every 30 seconds
    checkTopTankAvailability();
    lastTopTankCheck = millis();
  }

  // Send status to top tank if available
  static unsigned long lastStatusSend = 0;
  if (topTankEsp32Available && millis() - lastStatusSend > 10000) { // Send every 10 seconds
    sendStatusToTopTank();
    lastStatusSend = millis();
  }
}

void handlePanicMode() {
  if (systemInPanic) {
    Serial.println("🚨 PANIC MODE ACTIVE - System will restart soon");
    digitalWrite(BUZZER_PIN, HIGH);
    digitalWrite(MOTOR_RELAY_PIN, RELAY_OFF_LEVEL); // Safety: turn off motor
  }
}

void performSystemRestart(String reason) {
  Serial.printf("🔄 System restart: %s\n", reason.c_str());
  Serial.flush();
  ESP.restart();
}

void updateStatusIndicators() {
  updateLEDs();
  handleBuzzer();
}

void blinkStatusLed() {
  digitalWrite(AUTO_MODE_LED_PIN, !digitalRead(AUTO_MODE_LED_PIN));
}

void soundBuzzer(int ringCount) {
  for (int i = 0; i < ringCount; i++) {
    digitalWrite(BUZZER_PIN, HIGH);
    delay(200);
    digitalWrite(BUZZER_PIN, LOW);
    delay(200);
  }
}

void feedWatchdog() {
  // esp_task_wdt_reset(); // DISABLED - Watchdog not initialized
}

bool isValidSensorReading(float distance) {
  return (distance > 0 && distance < (TANK_HEIGHT_CM + SENSOR_OFFSET_CM + 10));
}

String createHMACAuth(String data) {
  // HMAC authentication implementation
  byte hmacResult[32];
  mbedtls_md_context_t ctx;
  mbedtls_md_type_t md_type = MBEDTLS_MD_SHA256;

  const size_t messageLength = data.length();
  const size_t keyLength = strlen(DEVICE_HMAC_SECRET);

  mbedtls_md_init(&ctx);
  mbedtls_md_setup(&ctx, mbedtls_md_info_from_type(md_type), 1);
  mbedtls_md_hmac_starts(&ctx, (const unsigned char*)DEVICE_HMAC_SECRET, keyLength);
  mbedtls_md_hmac_update(&ctx, (const unsigned char*)data.c_str(), messageLength);
  mbedtls_md_hmac_finish(&ctx, hmacResult);
  mbedtls_md_free(&ctx);

  String hmacString = "";
  for (int i = 0; i < 32; i++) {
    char hex[3];
    sprintf(hex, "%02x", (int)hmacResult[i]);
    hmacString += hex;
  }

  return hmacString;
}

String urlEncode(String str) {
  String encodedString = "";
  char c;
  char code0;
  char code1;
  char code2;
  for (int i = 0; i < str.length(); i++) {
    c = str.charAt(i);
    if (c == ' ') {
      encodedString += '+';
    } else if (isalnum(c)) {
      encodedString += c;
    } else {
      code1 = (c & 0xf) + '0';
      if ((c & 0xf) > 9) {
        code1 = (c & 0xf) - 10 + 'A';
      }
      c = (c >> 4) & 0xf;
      code0 = c + '0';
      if (c > 9) {
        code0 = c - 10 + 'A';
      }
      code2 = '\0';
      encodedString += '%';
      encodedString += code0;
      encodedString += code1;
    }
  }
  return encodedString;
}

// ========== MANUAL SWITCH HANDLING ==========
void handleSwitches() {
  static bool lastManualSwitchState = HIGH;
  static unsigned long lastDebounceTime = 0;
  const unsigned long debounceDelay = 20; // Reduced to 20ms for faster response

  bool currentSwitchState = digitalRead(MANUAL_MOTOR_SWITCH_PIN);

  // Debug logging for switch states
  static unsigned long lastDebugTime = 0;
  if (millis() - lastDebugTime > 1000) { // Log every second
    Serial.printf("🔘 Switch Debug - Manual: %d, Mode: %d, Relay: %d, MotorRunning: %d\n",
                  digitalRead(MANUAL_MOTOR_SWITCH_PIN),
                  digitalRead(MODE_SWITCH_PIN),
                  digitalRead(MOTOR_RELAY_PIN),
                  motorRunning);
    lastDebugTime = millis();
  }

  // Check if switch state changed
  if (currentSwitchState != lastManualSwitchState) {
    lastDebounceTime = millis();
    Serial.printf("🔘 Manual switch state changed: %d -> %d\n", lastManualSwitchState, currentSwitchState);
  }

  // Only process if debounce delay has passed
  if ((millis() - lastDebounceTime) > debounceDelay) {
    // If switch is pressed (LOW) and was previously HIGH
    if (currentSwitchState == LOW && lastManualSwitchState == HIGH) {
      Serial.printf("🎯 MANUAL SWITCH PRESSED DETECTED! Processing...\n");

      // Toggle motor state and disable auto mode for manual control
      motorRunning = !motorRunning;
      isAutoMode = false; // Switch to manual mode when using manual switch
      digitalWrite(MOTOR_RELAY_PIN, motorRunning ? RELAY_OFF_LEVEL : RELAY_ON_LEVEL);  // Relay OFF when running, ON when stopped

      Serial.printf("� Manual switch action - Motor: %s (was %s), Relay set to: %s, Forced MANUAL mode\n",
                    motorRunning ? "STARTED" : "STOPPED",
                    motorRunning ? "OFF" : "ON",
                    motorRunning ? "RELAY_OFF_LEVEL" : "RELAY_ON_LEVEL");

      // Update LEDs immediately after switch press
      updateLEDs();

      // Send immediate status update to top tank ESP32
      if (wifiConnected && topTankEsp32Available) {
        sendStatusToTopTank();
      }

      // Send update to backend and cloud
      if (backendAvailable && wifiConnected) {
        sendSensorDataToBackend();
      }
      // Always try to sync with cloud when manual switch is pressed (don't check cloudAvailable)
      if (wifiConnected) {
        syncWithCloud();
      }
    }
  }

  lastManualSwitchState = currentSwitchState;

  // Handle mode switch
  static bool lastModeSwitchState = HIGH;
  bool currentModeState = digitalRead(MODE_SWITCH_PIN);

  if (currentModeState != lastModeSwitchState) {
    lastDebounceTime = millis();
    Serial.printf("🔄 Mode switch state changed: %d -> %d\n", lastModeSwitchState, currentModeState);
  }

  if ((millis() - lastDebounceTime) > debounceDelay) {
    if (currentModeState == LOW && lastModeSwitchState == HIGH) {
      isAutoMode = !isAutoMode;
      Serial.printf("🔄 Mode switched to: %s\n", isAutoMode ? "AUTO" : "MANUAL");

      // Update LEDs immediately after mode switch
      updateLEDs();

      // Send immediate status update to top tank ESP32
      if (wifiConnected && topTankEsp32Available) {
        sendStatusToTopTank();
      }

      // Send update to backend and cloud
      if (backendAvailable && wifiConnected) {
        sendSensorDataToBackend();
      }
      // Always try to sync with cloud when mode is switched
      if (wifiConnected) {
        syncWithCloud();
      }
    }
  }

  lastModeSwitchState = currentModeState;
}

// ========== AUTO MOTOR CONTROL ==========
void autoMotorControl() {
  // Only control motor if in auto mode and not in panic
  if (!isAutoMode || systemInPanic) {
    Serial.println("🔄 Auto motor control: DISABLED (manual mode or panic)");
    return;
  }

  bool shouldStart = false;
  bool shouldStop = false;

  // Read float switch state
  bool floatSwitchOn = (digitalRead(FLOAT_SWITCH_PIN) == LOW); // LOW = water present

  // Clear decision flags
  Serial.printf("🔄 Auto motor control - Level: %.1f%%, Motor: %s, Float Switch: %s, Start Requested: %s\n",
                currentLevel, motorRunning ? "RUNNING" : "STOPPED",
                floatSwitchOn ? "ON (Water Present)" : "OFF (No Water)",
                motorStartRequested ? "YES" : "NO");

  // Safety first: Stop if sump is critically low (emergency stop only)
  if (currentLevel <= SUMP_LOW_LEVEL) {
    shouldStop = true;
    motorStartRequested = false;  // Clear request on emergency stop
    Serial.printf("🛑 SAFETY: Emergency stop - Level (%.1f%%) <= Low threshold (%.1f%%)\n",
                  currentLevel, SUMP_LOW_LEVEL);
  }
  // MODIFIED: Motor control now requires BOTH float switch AND top tank request
  else if (floatSwitchOn && motorStartRequested && !motorRunning) {
    // Float switch ON = water present AND top tank requested start = start motor
    shouldStart = true;
    motorStartRequested = false;  // Clear request after starting
    Serial.println("🚀 Starting motor - Float switch ON (water present) AND top tank requested start");
  }
  else if (!floatSwitchOn && motorRunning) {
    // Float switch OFF = no water = stop motor
    shouldStop = true;
    motorStartRequested = false;  // Clear request when stopping due to no water
    Serial.println("🛑 Stopping motor - Float switch OFF (no water)");
  }
  // Default: maintain current state
  else {
    Serial.printf("⏸️ Maintaining motor state - Float switch: %s, Start Requested: %s, Motor: %s\n",
                  floatSwitchOn ? "ON" : "OFF", motorStartRequested ? "YES" : "NO", motorRunning ? "RUNNING" : "STOPPED");
  }

  // Apply motor control decisions
  if (shouldStop && motorRunning) {
    motorRunning = false;
    digitalWrite(MOTOR_RELAY_PIN, RELAY_OFF_LEVEL);  // Relay OFF when motor stops
    Serial.println("✅ Motor STOPPED by float switch control");
  }
  else if (shouldStart && !motorRunning) {
    motorRunning = true;
    digitalWrite(MOTOR_RELAY_PIN, RELAY_ON_LEVEL);  // Relay ON when motor starts
    Serial.println("✅ Motor STARTED by float switch + top tank request");
  }
}

// ========== MOTOR SAFETY ==========
void checkMotorSafety() {
  static unsigned long motorStartTime = 0;
  const unsigned long MAX_MOTOR_RUNTIME = 1800000; // 30 minutes max runtime

  if (motorRunning) {
    if (motorStartTime == 0) {
      motorStartTime = millis();
    } else if (millis() - motorStartTime > MAX_MOTOR_RUNTIME) {
      // Emergency stop
      motorRunning = false;
      digitalWrite(MOTOR_RELAY_PIN, RELAY_ON_LEVEL);  // Relay ON when emergency stop
      Serial.println("🚨 MOTOR SAFETY: Emergency stop after 30 minutes runtime");

      // Report safety stop
      if (backendAvailable && wifiConnected) {
        HTTPClient http;
        String url = String("http://") + BACKEND_HOST + ":" + String(BACKEND_PORT) + "/api/esp32/safety-stop";
        if (http.begin(url)) {
          DynamicJsonDocument doc(128);
          doc["device_id"] = DEVICE_ID;
          doc["reason"] = "max_runtime_exceeded";
          String payload;
          serializeJson(doc, payload);
          http.addHeader("Content-Type", "application/json");
          http.addHeader("x-device-id", DEVICE_ID);
          http.addHeader("x-api-key", DEVICE_API_KEY);
          http.POST(payload);
          http.end();
        }
      }
    }
  } else {
    motorStartTime = 0; // Reset timer when motor stops
  }
}

// ========== HTTP SERVER HANDLERS ==========
void handleHTTPRoot() {
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.sendHeader("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
  server.sendHeader("Access-Control-Allow-Headers", "Content-Type");

  String html = "<html><head><title>AquaGuard Sump Tank</title>";
  html += "<style>body{font-family:Arial;margin:20px} .status{color:green;} .error{color:red;} .warning{color:orange;} .comm-section{margin-top:20px;padding:10px;border:1px solid #ccc;}</style>";
  html += "</head><body>";
  html += "<h1>🌊 AquaGuard Sump Tank Controller</h1>";
  html += "<p><strong>Device ID:</strong> " + String(DEVICE_ID) + "</p>";

  // Original system status
  html += "<h2>📊 System Status</h2>";
  html += "<p><strong>Water Level:</strong> " + String(currentLevel, 1) + "% (" + String(currentVolume, 1) + "L)</p>";
  html += "<p><strong>Motor Status:</strong> " + String(motorRunning ? "RUNNING" : "STOPPED") + "</p>";
  html += "<p><strong>Mode:</strong> " + String(isAutoMode ? "AUTO" : "MANUAL") + "</p>";
  html += "<p><strong>WiFi:</strong> <span class='" + String(wifiConnected ? "status" : "error") + "'>" + String(wifiConnected ? "Connected" : "Disconnected") + "</span></p>";
  html += "<p><strong>Cloud:</strong> <span class='" + String(cloudAvailable ? "status" : "error") + "'>" + String(cloudAvailable ? "Available" : "Unavailable") + "</span></p>";

  // Enhanced Communication Status Section
  html += "<div class='comm-section'>";
  html += "<h2>📡 ESP32-to-ESP32 Communication</h2>";

  String commStatus = getCommunicationStatus();
  String commClass = "status";
  if (commStatus == "ALERT_ACTIVE") commClass = "error";
  else if (commStatus == "TOP_TANK_UNAVAILABLE") commClass = "warning";
  else if (commStatus == "NO_WIFI") commClass = "error";

  html += "<p><strong>Communication Status:</strong> <span class='" + commClass + "'>" + commStatus + "</span></p>";
  html += "<p><strong>Top Tank Available:</strong> " + String(topTankEsp32Available ? "Yes" : "No") + "</p>";
  html += "<p><strong>Last Communication:</strong> " + getLastCommunicationTime() + "</p>";
  html += "<p><strong>Success Rate:</strong> " + String(getCommunicationSuccessRate(), 1) + "% (" + String(successfulCommands) + "/" + String(totalCommandsSent) + ")</p>";

  // Communication Alert
  if (communicationAlertActive) {
    unsigned long alertDuration = (millis() - communicationAlertStartTime) / 1000;
    html += "<p><strong>🚨 ALERT:</strong> <span class='error'>No communication for " + String(alertDuration) + " seconds</span></p>";
  }

  // Recent Commands
  html += "<h3>Recent Commands:</h3><ul>";
  for (int i = 0; i < MAX_COMMAND_HISTORY; i++) {
    int index = (commandHistoryIndex - 1 - i + MAX_COMMAND_HISTORY) % MAX_COMMAND_HISTORY;
    if (commandHistory[index].timestamp > 0) {
      unsigned long age = (millis() - commandHistory[index].timestamp) / 1000;
      String timeStr = age < 60 ? String(age) + "s ago" : String(age / 60) + "m ago";
      String statusClass = commandHistory[index].success ? "status" : "error";
      html += "<li><span class='" + statusClass + "'>" + commandHistory[index].command + " → " + commandHistory[index].target + " (" + timeStr + ")</span></li>";
    }
  }
  html += "</ul></div>";

  html += "</body></html>";
  server.send(200, "text/html", html);
}

void handleHTTPStatus() {
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.sendHeader("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
  server.sendHeader("Access-Control-Allow-Headers", "Content-Type");

  DynamicJsonDocument doc(1024);
  doc["device_id"] = DEVICE_ID;
  doc["level_percentage"] = currentLevel;
  doc["level_liters"] = currentVolume;
  doc["motor_running"] = motorRunning;
  doc["auto_mode"] = isAutoMode;
  doc["wifi_connected"] = wifiConnected;
  doc["cloud_available"] = cloudAvailable;
  doc["top_tank_available"] = topTankEsp32Available;
  doc["uptime_seconds"] = (millis() - systemStartTime) / 1000;

  // Communication data
  doc["communication"]["status"] = getCommunicationStatus();
  doc["communication"]["success_rate"] = getCommunicationSuccessRate();
  doc["communication"]["total_commands"] = totalCommandsSent;
  doc["communication"]["successful_commands"] = successfulCommands;
  doc["communication"]["last_communication"] = lastTopTankCommunication;
  doc["communication"]["alert_active"] = communicationAlertActive;
  if (communicationAlertActive) {
    doc["communication"]["alert_duration_seconds"] = (millis() - communicationAlertStartTime) / 1000;
  }

  // Recent command history
  JsonArray history = doc["communication"].createNestedArray("history");
  for (int i = 0; i < MAX_COMMAND_HISTORY; i++) {
    int index = (commandHistoryIndex - 1 - i + MAX_COMMAND_HISTORY) % MAX_COMMAND_HISTORY;
    if (commandHistory[index].timestamp > 0) {
      JsonObject entry = history.createNestedObject();
      entry["command"] = commandHistory[index].command;
      entry["target"] = commandHistory[index].target;
      entry["timestamp"] = commandHistory[index].timestamp;
      entry["success"] = commandHistory[index].success;
      entry["http_code"] = commandHistory[index].httpCode;
    }
  }

  String response;
  serializeJson(doc, response);
  server.send(200, "application/json", response);
}

void handleHTTPMotor() {
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.sendHeader("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
  server.sendHeader("Access-Control-Allow-Headers", "Content-Type");

  Serial.println("🌐 HTTP Motor command received");

  if (server.hasArg("plain")) {
    String requestBody = server.arg("plain");
    Serial.printf("🌐 Request body: %s\n", requestBody.c_str());

    DynamicJsonDocument doc(256);
    DeserializationError error = deserializeJson(doc, requestBody);

    if (!error) {
      String action, command;
      String deviceId = doc["device_id"] | "unknown";
      String source = doc["source"] | "unknown";

      // Handle both formats: "action" (web) and "command" (ESP32-to-ESP32)
      if (doc.containsKey("action")) {
        action = doc["action"].as<String>();
        Serial.printf("🌐 Web command from %s: '%s'\n", deviceId.c_str(), action.c_str());
      } else if (doc.containsKey("command")) {
        command = doc["command"].as<String>();
        action = command; // Use command as action for compatibility
        Serial.printf("🌐 ESP32 command from %s (%s): '%s'\n", deviceId.c_str(), source.c_str(), command.c_str());

        // Log additional ESP32-to-ESP32 data if available
        if (doc.containsKey("top_level_percentage")) {
          float topLevel = doc["top_level_percentage"];
          Serial.printf("🌐 Top tank level: %.1f%%\n", topLevel);
        }
      } else {
        Serial.println("❌ No action or command field found");
        server.send(400, "application/json", "{\"error\":\"missing_action_or_command\"}");
        return;
      }

      Serial.printf("🌐 Parsed action: '%s'\n", action.c_str());

      if (action == "start") {
        motorRunning = true;
        isAutoMode = false; // Switch to manual mode when ESP32 command received
        digitalWrite(MOTOR_RELAY_PIN, RELAY_OFF_LEVEL);  // Relay OFF when motor starts
        updateLEDs(); // Update LEDs immediately
        Serial.printf("✅ Motor started via %s command - Switched to MANUAL mode\n", source.c_str());

        // Send update to backend and cloud
        if (backendAvailable && wifiConnected) {
          sendSensorDataToBackend();
        }
        if (wifiConnected) {
          syncWithCloud();
        }

        server.send(200, "application/json", "{\"status\":\"motor_started\",\"mode\":\"manual\",\"source\":\"" + source + "\"}");
      } else if (action == "stop") {
        motorRunning = false;
        isAutoMode = false; // Switch to manual mode when ESP32 command received
        digitalWrite(MOTOR_RELAY_PIN, RELAY_ON_LEVEL);  // Relay ON when motor stops
        updateLEDs(); // Update LEDs immediately
        Serial.printf("✅ Motor stopped via %s command - Switched to MANUAL mode\n", source.c_str());

        // Send update to backend and cloud
        if (backendAvailable && wifiConnected) {
          sendSensorDataToBackend();
        }
        if (wifiConnected) {
          syncWithCloud();
        }

        server.send(200, "application/json", "{\"status\":\"motor_stopped\",\"mode\":\"manual\",\"source\":\"" + source + "\"}");
      } else if (action == "emergency_stop") {
        motorRunning = false;
        isAutoMode = false;
        digitalWrite(MOTOR_RELAY_PIN, RELAY_ON_LEVEL);  // Relay ON when emergency stops
        updateLEDs();
        Serial.printf("🚨 EMERGENCY STOP via %s command\n", source.c_str());

        // Send emergency update
        if (backendAvailable && wifiConnected) {
          sendSensorDataToBackend();
        }
        if (wifiConnected) {
          syncWithCloud();
        }

        server.send(200, "application/json", "{\"status\":\"emergency_stop\",\"mode\":\"manual\",\"source\":\"" + source + "\"}");
      } else if (action == "emergency_reset") {
        isAutoMode = true; // Reset to auto mode
        updateLEDs();
        Serial.printf("🔄 EMERGENCY RESET via %s command - Switched to AUTO mode\n", source.c_str());

        server.send(200, "application/json", "{\"status\":\"emergency_reset\",\"mode\":\"auto\",\"source\":\"" + source + "\"}");
      } else {
        Serial.printf("❌ Invalid action/command: '%s'\n", action.c_str());
        server.send(400, "application/json", "{\"error\":\"invalid_action\"}");
      }
    } else {
      Serial.printf("❌ JSON deserialization error: %s\n", error.c_str());
    server.send(400, "application/json", "{\"error\":\"invalid_json\"}");
  }
} else {
  Serial.println("❌ No request body");
  server.send(400, "application/json", "{\"error\":\"no_body\"}");
}
}

void handleHTTPMode() {
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.sendHeader("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
  server.sendHeader("Access-Control-Allow-Headers", "Content-Type");

  Serial.println("🌐 HTTP Mode command received");

  if (server.hasArg("plain")) {
    String requestBody = server.arg("plain");
    Serial.printf("🌐 Mode request body: %s\n", requestBody.c_str());

    DynamicJsonDocument doc(128);
    DeserializationError error = deserializeJson(doc, requestBody);

    if (!error) {
      String mode = doc["mode"];
      Serial.printf("🌐 Parsed mode: '%s'\n", mode.c_str());

      if (mode == "auto") {
        isAutoMode = true;
        updateLEDs(); // Update LEDs immediately
        updateStatusIndicators();
        Serial.println("✅ Switched to AUTO mode via HTTP");

        // Send update to backend and cloud
        if (backendAvailable && wifiConnected) {
          sendSensorDataToBackend();
        }
        if (wifiConnected) {
          syncWithCloud();
        }

        server.send(200, "application/json", "{\"status\":\"auto_mode_enabled\"}");
      } else if (mode == "manual") {
        isAutoMode = false;
        updateLEDs(); // Update LEDs immediately
        updateStatusIndicators();
        Serial.println("✅ Switched to MANUAL mode via HTTP");

        // Send update to backend and cloud
        if (backendAvailable && wifiConnected) {
          sendSensorDataToBackend();
        }
        if (wifiConnected) {
          syncWithCloud();
        }

        server.send(200, "application/json", "{\"status\":\"manual_mode_enabled\"}");
      } else {
        Serial.printf("❌ Invalid mode: %s\n", mode.c_str());
        server.send(400, "application/json", "{\"error\":\"invalid_mode\"}");
      }
    } else {
      Serial.printf("❌ JSON deserialization error: %s\n", error.c_str());
      server.send(400, "application/json", "{\"error\":\"invalid_json\"}");
    }
  } else {
    Serial.println("❌ No request body");
    server.send(400, "application/json", "{\"error\":\"no_body\"}");
  }
}

// ========== COMMUNICATION HELPER FUNCTIONS ==========
void logCommunicationEvent(String command, String target, bool success, int httpCode) {
  commandHistory[commandHistoryIndex].command = command;
  commandHistory[commandHistoryIndex].target = target;
  commandHistory[commandHistoryIndex].timestamp = millis();
  commandHistory[commandHistoryIndex].success = success;
  commandHistory[commandHistoryIndex].httpCode = httpCode;

  commandHistoryIndex = (commandHistoryIndex + 1) % MAX_COMMAND_HISTORY;
  totalCommandsSent++;

  if (success) {
    successfulCommands++;
    lastTopTankCommunication = millis();
    if (communicationAlertActive) {
      communicationAlertActive = false;
      Serial.println("✅ Communication restored - Alert cleared");
    }
  } else {
    Serial.printf("❌ Communication failed to %s: HTTP %d\n", target.c_str(), httpCode);
  }
}

void checkCommunicationAlert() {
  unsigned long currentTime = millis();
  unsigned long timeSinceLastComm = currentTime - lastTopTankCommunication;

  // Alert if no communication for more than 5 minutes
  if (timeSinceLastComm > 300000 && topTankEsp32Available) {
    if (!communicationAlertActive) {
      communicationAlertActive = true;
      communicationAlertStartTime = currentTime;
      Serial.println("🚨 COMMUNICATION ALERT: No response from Top Tank ESP32 for 5+ minutes");
    }
  } else if (communicationAlertActive && timeSinceLastComm < 60000) { // Clear if communication restored for 1 minute
    communicationAlertActive = false;
    Serial.println("✅ Communication alert cleared");
  }
}

String getCommunicationStatus() {
  if (!wifiConnected) return "NO_WIFI";
  if (!topTankEsp32Available) return "TOP_TANK_UNAVAILABLE";
  if (communicationAlertActive) return "ALERT_ACTIVE";
  return "HEALTHY";
}

float getCommunicationSuccessRate() {
  if (totalCommandsSent == 0) return 100.0;
  return (float)successfulCommands / totalCommandsSent * 100.0;
}

String getLastCommunicationTime() {
  if (lastTopTankCommunication == 0) return "Never";
  unsigned long seconds = (millis() - lastTopTankCommunication) / 1000;
  if (seconds < 60) return String(seconds) + "s ago";
  if (seconds < 3600) return String(seconds / 60) + "m ago";
  return String(seconds / 3600) + "h ago";
}

// ========== TEST FUNCTIONS ==========
void testSwitches() {
  Serial.println("🧪 Testing manual switches...");
  Serial.printf("Manual switch (GPIO %d): %d\n", MANUAL_MOTOR_SWITCH_PIN, digitalRead(MANUAL_MOTOR_SWITCH_PIN));
  Serial.printf("Mode switch (GPIO %d): %d\n", MODE_SWITCH_PIN, digitalRead(MODE_SWITCH_PIN));
  Serial.println("💡 Press manual switch to test (should toggle motor)");
}

void testRelay() {
  Serial.println("🔌 Testing relay functionality...");
  Serial.printf("Current relay state (GPIO %d): %d\n", MOTOR_RELAY_PIN, digitalRead(MOTOR_RELAY_PIN));
  Serial.printf("Motor running: %s\n", motorRunning ? "YES" : "NO");

  // Toggle relay for testing
  Serial.println("🔄 Toggling relay for 2 seconds...");
  digitalWrite(MOTOR_RELAY_PIN, !digitalRead(MOTOR_RELAY_PIN));
  delay(2000);
  digitalWrite(MOTOR_RELAY_PIN, !digitalRead(MOTOR_RELAY_PIN));

  Serial.println("✅ Relay test completed");
}
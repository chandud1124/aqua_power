/*
 * AquaGuard - ESP32 Top Tank Monitor (Enhanced & Corrected)
 * Complete hybrid system with backend communication and local control
 * Fixed for ESP32 Arduino Core 3.3.0 compilation
 *
 * Enhanced Features:
 * - Robust heartbeat system with backend health monitoring
 * - Smart restart logic (panic mode only, not WiFi disconnection)
 * - Daily automatic restart at 2:00 AM
 * - Emergency stop/reset command support
 * - Comprehensive error detection and recovery
 * - Hybrid connectivity (backend + local ESP32-to-ESP32)
 * - Fixed ESP32 3.3.0 watchdog compatibility
 * - Corrected string operations for Arduino compatibility
 *
 * Hardware:
 * - Ultrasonic sensor (TRIG=5, ECHO=18) - LEVEL READING ONLY, not for motor control
 * - High sensitivity analog water level sensors (pins 32-35) - PRIMARY sensors for motor control
 * - Status LED and buzzer for alerts
 * - Monitor-only device (no motor control, sends commands to sump)
 *
 * Tank: Cylindrical Ø103cm × 120cm (1000L capacity)
 */

// ========== LIBRARIES ==========
#include <WiFi.h>
#include <HTTPClient.h>
#include <WebServer.h>
#include <ArduinoJson.h>
#include <mbedtls/md.h>
#include <ArduinoOTA.h>
#include <esp_system.h>
#include <ESPmDNS.h>
#include <esp_task_wdt.h>
#include <time.h>

// ========== DEVICE CONFIGURATION ==========
#define DEVICE_ID "TOP_TANK"
#define DEVICE_NAME "Top Tank"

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
#define SUPABASE_URL "https://dwcouaacpqipvvsxiygo.supabase.co"
#define SUPABASE_HOST "dwcouaacpqipvvsxiygo.supabase.co"
#define SUPABASE_ANON_KEY "eyJhbGciOiJIUzI1NiIsInR5cCI6IkpXVCJ9.eyJpc3MiOiJzdXBhYmFzZSIsInJlZiI6ImR3Y291YWFjcHFpcHZ2c3hpeWdvIiwicm9sZSI6ImFub24iLCJpYXQiOjE3NTY3Mjg4OTAsImV4cCI6MjA3MjMwNDg5MH0.KSMEdolMR0rk95oUiLyrImcfBij5uDs6g9F7iC7FQY4"

// ========== SUMP ESP32 CONFIGURATION ==========
#define SUMP_ESP32_HOST "sump-tank.local"  // Sump ESP32 mDNS hostname
#define SUMP_ESP32_IP SUMP_ESP32_HOST      // For compatibility
#define SUMP_ESP32_PORT 80

// ========== AUTHENTICATION ==========
#define DEVICE_API_KEY "6430b7793d967236315e67f0f05654e873feddaaf63f6771b3b72a09e483e198"
#define DEVICE_HMAC_SECRET "97cf9d3ebd75009d1b4377cf1b766ac8618e2bbb1d41ca7e918679568407b390"

// ========== ULTRASONIC SENSOR CONFIGURATION ==========
#define TRIG_PIN 5
#define ECHO_PIN 18
#define ULTRASONIC_TIMEOUT_MS 10000  // 10ms timeout (covers 120cm + margin)

// ========== HIGH SENSITIVITY WATER LEVEL SENSORS ==========
// PRIMARY SENSORS for motor control decisions
// Sensor positioning from tank bottom (120cm total height):
// Sensor1 (pin 32): 30cm from bottom (25% level) - Low level detection
// Sensor2 (pin 33): 60cm from bottom (50% level) - Mid level detection
// Sensor3 (pin 34): 90cm from bottom (75% level) - High level detection
// Sensor4 (pin 35): 108cm from bottom (90% level) - Full level detection
#define SENSOR1_PIN 32    // 25% level (30cm from bottom) - Critical low warning
#define SENSOR2_PIN 33    // 50% level (60cm from bottom) - Half tank level
#define SENSOR3_PIN 34    // 75% level (90cm from bottom) - High level warning
#define SENSOR4_PIN 35    // 90% level (108cm from bottom) - Near full detection

// ========== STATUS LED, ALERT LED, BUZZER PIN DEFINITIONS ==========
#define STATUS_LED_PIN 2      // Example: GPIO2 (change as per your wiring)
#define ALERT_LED_PIN 4       // Example: GPIO4 (change as per your wiring)
#define BUZZER_PIN 15         // Example: GPIO15 (change as per your wiring)

// ========== MOTOR COMMAND TIMEOUT ==========
#define MOTOR_COMMAND_TIMEOUT 5000 // 5 seconds

// ========== SENSOR CONFIGURATION ==========
#define NUM_HIGH_SENSITIVITY_SENSORS 4
#define ULTRASONIC_WEIGHT 0.3    // Reduced weight for ultrasonic in fusion (30%) - backup only
#define ANALOG_WEIGHT 0.7        // Increased weight for analog sensors in fusion (70%) - primary for control
#define SENSOR_READINGS_BUFFER 10 // Number of readings to average for stability

// ========== TANK CONFIGURATION ==========
#define TANK_HEIGHT_CM 120.0
#define TANK_RADIUS_CM 51.5
#define TANK_DIAMETER_CM 103.0
#define TANK_CAPACITY_LITERS 1000.0
#define SENSOR_OFFSET_CM 5.0

// ========== CONTROL LEVELS ==========
#define TOP_LOW_LEVEL 30.0        // Alert level (below this = low water warning)
#define TOP_CRITICAL_LEVEL 10.0   // Critical level (below this = emergency)
#define MOTOR_START_LEVEL 30.0    // Motor ON when water drops below this level
#define MOTOR_STOP_LEVEL 90.0     // Motor OFF when water reaches this level

// ========== COMMUNICATION TRACKING ==========
#define MAX_COMMAND_HISTORY 10

// ========== TIMING CONFIGURATION ==========
#define SENSOR_READ_INTERVAL 2000
#define HEARTBEAT_INTERVAL 30000      // Send heartbeat every 30 seconds
#define BACKEND_CHECK_INTERVAL 60000  // Check backend every 60 seconds
#define CLOUD_CHECK_INTERVAL 30000    // Check cloud every 30 seconds
#define STATUS_REPORT_INTERVAL 30000  // Report status every 30 seconds
#define COMMAND_CHECK_INTERVAL 10000  // Check for commands every 10 seconds
#define WIFI_RECONNECT_DELAY 10000    // Wait 10s before WiFi reconnect
#define PANIC_THRESHOLD_MS 300000     // 5 minutes of no response = panic
#define DAILY_RESTART_HOUR 2          // Restart at 2:00 AM
#define WATCHDOG_TIMEOUT_S 30         // Watchdog timeout
#define LOCAL_SERVER_PORT 80

// ========== GLOBAL VARIABLES ==========
WebServer server(LOCAL_SERVER_PORT);

// System state
bool emergencyStopActive = false;
bool systemInPanic = false;
bool systemHealthy = true;
bool motorCommandSent = false;
String lastMotorCommand = "";
unsigned long lastMotorCommandTime = 0;

// Connection state
bool wifiConnected = false;
bool backendAvailable = false;
bool cloudAvailable = false;
bool sumpEsp32Available = false;
float sumpLevelPercentage = 0.0;
bool sumpMotorRunning = false;
bool sumpAutoMode = true;
unsigned long lastWifiConnect = 0;
unsigned long lastBackendCheck = 0;
unsigned long lastCloudCheck = 0;
unsigned long lastHeartbeat = 0;
unsigned long lastSumpCheck = 0;
unsigned long lastCommandCheck = 0;
unsigned long lastStatusReport = 0;
unsigned long bootTime = 0;
String lastError = "";
unsigned long errorCount = 0;

// Sensor data
float currentLevel = 0.0;
float currentPercentage = 0.0;
float currentVolume = 0.0;
unsigned long lastSensorRead = 0;

// ========== HIGH SENSITIVITY SENSOR DATA ==========
struct HighSensitivitySensor {
  int pin;
  String name;
  float rawValue;
  float percentage;
  float filteredValue;
  bool isConnected;
  unsigned long lastReadTime;
};

HighSensitivitySensor sensors[NUM_HIGH_SENSITIVITY_SENSORS] = {
  {SENSOR1_PIN, "Low_Level_25%", 0.0, 0.0, 0.0, false, 0},     // 30cm from bottom
  {SENSOR2_PIN, "Mid_Level_50%", 0.0, 0.0, 0.0, false, 0},     // 60cm from bottom
  {SENSOR3_PIN, "High_Level_75%", 0.0, 0.0, 0.0, false, 0},    // 90cm from bottom
  {SENSOR4_PIN, "Full_Level_90%", 0.0, 0.0, 0.0, false, 0}     // 108cm from bottom
};

// Ultrasonic sensor data
float ultrasonicLevel = 0.0;
float ultrasonicPercentage = 0.0;
bool ultrasonicValid = false;
float ultrasonicSensorReliability = 1.0; // Track ultrasonic sensor reliability (0.0 to 1.0)

// Sensor fusion data
float fusedLevel = 0.0;
float fusedPercentage = 0.0;
float sensorReliability = 0.0; // 0.0 to 1.0 (higher = more reliable)

// Alert system
bool alertActive = false;
unsigned long lastAlertToggle = 0;
bool alertLedState = false;

// Timing variables
unsigned long previousMillis = 0;
unsigned long currentMillis = 0;

// ========== COMMUNICATION TRACKING ==========
struct CommandHistory {
  String command;
  unsigned long timestamp;
  bool success;
  int httpCode;
};

CommandHistory commandHistory[MAX_COMMAND_HISTORY];
int commandHistoryIndex = 0;
int totalCommandsSent = 0;
int successfulCommands = 0;
unsigned long lastSuccessfulCommunication = 0;
unsigned long lastCommunicationAttempt = 0;
bool communicationAlertActive = false;

// ========== UTILITY FUNCTIONS ==========
String repeatString(String str, int count) {
  String result = "";
  for (int i = 0; i < count; i++) {
    result += str;
  }
  return result;
}

// ========== FUNCTION DECLARATIONS ==========
void updateStatusIndicators();
void reportSystemStatus();
void checkDailyRestart();
void handleEmergencyConditions();

// ========== SETUP ==========
void setup() {
  Serial.begin(115200);
  delay(1000);
  
  Serial.println("\n" + repeatString("=", 60));
  Serial.println("🌊 AquaGuard Top Tank Monitor (Enhanced) v2.0");
  Serial.println("📱 Device: " + String(DEVICE_ID));
  Serial.println(repeatString("=", 60));
  
  // Record boot time
  bootTime = millis();
  
  // Initialize pins
  initializePins();
  
  // Setup watchdog (must be early in setup for safety)
  setupWatchdog();
  
  // Initialize WiFi
  initializeWiFi();
  
  // Setup local web server for status and commands
  setupWebServer();
  
  // Setup OTA (Over-The-Air) updates
  setupOTA();
  
  // Initialize time (needed for daily restart)
  configTime(0, 0, "pool.ntp.org", "time.nist.gov");
  
  Serial.println("✅ Top Tank Monitor Ready - Enhanced Mode");
  Serial.println("🔍 Monitoring: Cylindrical tank, 1000L capacity");
  Serial.println("📡 Backend: " + String(BACKEND_HOST) + ":" + BACKEND_PORT);
  Serial.printf("☁️ Cloud: %s (Available: %s)\n", SUPABASE_URL, cloudAvailable ? "Yes" : "No");
  Serial.println("🎛️ Sump ESP32: " + String(SUMP_ESP32_IP) + ":" + SUMP_ESP32_PORT);
}

// ========== MAIN LOOP ==========
void loop() {
  currentMillis = millis();
  
  // Feed watchdog regularly
  esp_task_wdt_reset();
  
  // Handle OTA updates
  ArduinoOTA.handle();
  
  // Handle web server requests
  server.handleClient();
  
  // Read sensor data
  if (currentMillis - lastSensorRead >= SENSOR_READ_INTERVAL) {
    readSensorData();
    lastSensorRead = currentMillis;
  }
  
  // Handle WiFi connection (but don't restart on disconnection)
  if (currentMillis - lastWifiConnect >= WIFI_RECONNECT_DELAY) {
    maintainWiFiConnection();
    lastWifiConnect = currentMillis;
  }
  
  // Check backend availability
  if (currentMillis - lastBackendCheck >= BACKEND_CHECK_INTERVAL) {
    checkBackendAvailability();
    lastBackendCheck = currentMillis;
  }

  // Check cloud availability
  if (currentMillis - lastCloudCheck >= CLOUD_CHECK_INTERVAL) {
    checkCloudAvailability();
    lastCloudCheck = currentMillis;
  }

  // Send heartbeat to backend
  if (wifiConnected && backendAvailable && 
      currentMillis - lastHeartbeat >= HEARTBEAT_INTERVAL) {
    sendHeartbeat();
    lastHeartbeat = currentMillis;
  }

  // Send data to cloud
  if (wifiConnected && cloudAvailable && CLOUD_ENABLED &&
      currentMillis - lastHeartbeat >= HEARTBEAT_INTERVAL) {
    sendDataToCloud();
  }

  // Check for pending commands from backend
  if (wifiConnected && backendAvailable && 
      currentMillis - lastCommandCheck >= COMMAND_CHECK_INTERVAL) {
    checkPendingCommands();
    lastCommandCheck = currentMillis;
  }

  // Check for pending commands from cloud
  if (wifiConnected && cloudAvailable && CLOUD_ENABLED &&
      currentMillis - lastCommandCheck >= COMMAND_CHECK_INTERVAL) {
    checkCloudCommands();
  }
  
  // Update status LEDs and buzzer
  updateStatusIndicators();
  
  // Auto motor control commands to sump ESP32
  if (!systemInPanic && !emergencyStopActive) {
    autoMotorControl();
  }
  
  // Report system status periodically
  if (currentMillis - lastStatusReport >= STATUS_REPORT_INTERVAL) {
    reportSystemStatus();
    lastStatusReport = currentMillis;
  }
  
  // Check for daily restart
  checkDailyRestart();
  
  // Handle emergency conditions
  handleEmergencyConditions();
}

// ========== INITIALIZATION FUNCTIONS ==========
void initializePins() {
  // ⚠️  ULTRASONIC SENSOR WIRE INTERFERENCE WARNING:
  // The ultrasonic sensor emits a cone-shaped sound wave (15-25° beam angle)
  // ANY wires, cables, or objects in the beam path will cause false readings!
  // Ensure the area directly below the sensor is COMPLETELY CLEAR

  // Sensor pins
  pinMode(TRIG_PIN, OUTPUT);
  pinMode(ECHO_PIN, INPUT);

  // High-sensitivity analog sensor pins (no pinMode needed for analog inputs)
  Serial.println("🔍 Initializing high-sensitivity water level sensors...");

  // Output pins
  pinMode(BUZZER_PIN, OUTPUT);
  pinMode(STATUS_LED_PIN, OUTPUT);
  pinMode(ALERT_LED_PIN, OUTPUT);

  // Initialize outputs to safe state
  digitalWrite(BUZZER_PIN, LOW);
  digitalWrite(STATUS_LED_PIN, LOW);
  digitalWrite(ALERT_LED_PIN, LOW);

  Serial.println("📌 All pins initialized safely");
  Serial.printf("🎯 Sensor Configuration: %d high-sensitivity + 1 ultrasonic\n", NUM_HIGH_SENSITIVITY_SENSORS);
}

void setupWatchdog() {
  // Fixed for ESP32 3.3.0 - use proper config structure
  esp_task_wdt_config_t wdt_config = {
    .timeout_ms = WATCHDOG_TIMEOUT_S * 1000,
    .idle_core_mask = (1 << portNUM_PROCESSORS) - 1,
    .trigger_panic = true
  };
  esp_task_wdt_init(&wdt_config);
  esp_task_wdt_add(NULL);
  Serial.printf("⏰ Watchdog configured: %d seconds timeout\n", WATCHDOG_TIMEOUT_S);
}

void initializeWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  
  Serial.printf("🔗 Connecting to WiFi: %s", WIFI_SSID);
  
  int attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts < 20) {
    delay(500);
    Serial.print(".");
    attempts++;
  }
  
  if (WiFi.status() == WL_CONNECTED) {
    wifiConnected = true;
    Serial.println("\n✅ WiFi Connected!");
    Serial.println("📶 IP Address: " + WiFi.localIP().toString());
    Serial.println("📶 Signal Strength: " + String(WiFi.RSSI()) + " dBm");
    digitalWrite(STATUS_LED_PIN, HIGH);
  } else {
    wifiConnected = false;
    Serial.println("\n❌ WiFi Connection Failed");
    digitalWrite(STATUS_LED_PIN, LOW);
  }
}

void setupWebServer() {
  // Status endpoint
  server.on("/status", HTTP_GET, handleStatus);
  server.on("/status", HTTP_POST, handleStatusUpdate);
  
  // Emergency stop endpoint
  server.on("/emergency-stop", HTTP_POST, handleEmergencyStop);
  
  // Emergency reset endpoint
  server.on("/emergency-reset", HTTP_POST, handleEmergencyReset);
  
  // Root page with system info
  server.on("/", HTTP_GET, handleRoot);
  
  // OTA status endpoint
  server.on("/ota-status", HTTP_GET, handleOTAStatus);
  
  server.begin();
  Serial.println("🌐 Web server started on port " + String(LOCAL_SERVER_PORT));

  // Setup mDNS for device discovery
  if (MDNS.begin("top-tank")) {
    Serial.println("📡 mDNS responder started: top-tank.local");
    MDNS.addService("http", "tcp", LOCAL_SERVER_PORT);
  } else {
    Serial.println("❌ mDNS responder failed to start");
  }
}

// ========== OTA FUNCTIONS ==========
void setupOTA() {
  // Set OTA hostname
  ArduinoOTA.setHostname("top-tank-ota");
  
  // Set OTA password (optional but recommended for security)
  ArduinoOTA.setPassword("aquaguard2024");
  
  // Set OTA port (default is 3232)
  ArduinoOTA.setPort(3232);
  
  // OTA event handlers
  ArduinoOTA.onStart([]() {
    String type;
    if (ArduinoOTA.getCommand() == U_FLASH) {
      type = "sketch";
    } else { // U_SPIFFS
      type = "filesystem";
    }

    // NOTE: if updating SPIFFS this would be the place to unmount SPIFFS using SPIFFS.end()
    Serial.println("🔄 OTA Update Starting - Type: " + type);
    Serial.println("⚠️  Device will restart after update");
  });
  
  ArduinoOTA.onEnd([]() {
    Serial.println("\n✅ OTA Update Complete!");
    Serial.println("🔄 Device restarting...");
  });
  
  ArduinoOTA.onProgress([](unsigned int progress, unsigned int total) {
    Serial.printf("📊 OTA Progress: %u%%\r", (progress / (total / 100)));
  });
  
  ArduinoOTA.onError([](ota_error_t error) {
    Serial.printf("❌ OTA Error[%u]: ", error);
    if (error == OTA_AUTH_ERROR) {
      Serial.println("Auth Failed");
    } else if (error == OTA_BEGIN_ERROR) {
      Serial.println("Begin Failed");
    } else if (error == OTA_CONNECT_ERROR) {
      Serial.println("Connect Failed");
    } else if (error == OTA_RECEIVE_ERROR) {
      Serial.println("Receive Failed");
    } else if (error == OTA_END_ERROR) {
      Serial.println("End Failed");
    }
  });

  ArduinoOTA.begin();
  Serial.println("📡 OTA ready - Use Arduino IDE with network port");
  Serial.println("🔑 OTA Password: aquaguard2024");
  Serial.println("🌐 OTA Hostname: top-tank-ota");
}

// ========== SENSOR FUNCTIONS ==========
void readSensorData() {
  Serial.println("\n🌊 ===== SENSOR READING CYCLE =====");

  // Feed watchdog at start of sensor reading
  esp_task_wdt_reset();

  // Read ultrasonic sensor
  readUltrasonicSensor();

  // Feed watchdog after ultrasonic reading
  esp_task_wdt_reset();

  // Apply ultrasonic correction based on analog sensor validation
  applyUltrasonicCorrection();

  // Feed watchdog after ultrasonic correction
  esp_task_wdt_reset();

  // Read high-sensitivity sensors
  readHighSensitivitySensors();

  // Feed watchdog after analog sensor reading
  esp_task_wdt_reset();

  // Perform sensor fusion
  performSensorFusion();

  // Feed watchdog after sensor fusion
  esp_task_wdt_reset();

  // Check for potential wire interference
  checkForWireInterference();

  // Feed watchdog after interference check
  esp_task_wdt_reset();

  // Update final values
  currentLevel = fusedLevel;
  currentPercentage = fusedPercentage;

  // Calculate volume for cylindrical tank
  currentVolume = (PI * TANK_RADIUS_CM * TANK_RADIUS_CM * currentLevel) / 1000.0; // liters

  // Ensure values are within valid ranges
  if (currentLevel < 0) currentLevel = 0;
  if (currentPercentage < 0) currentPercentage = 0;
  if (currentPercentage > 100) currentPercentage = 100;
  if (currentVolume < 0) currentVolume = 0;

  Serial.printf("🎯 FINAL: %.1fcm | %.1f%% | %.1fL | Reliability: %.1f%%\n",
                currentLevel, currentPercentage, currentVolume, sensorReliability * 100);
  Serial.println("🌊 =================================");
}

// ========== ULTRASONIC SENSOR FUNCTIONS ==========
// ========== ENHANCED ULTRASONIC SENSOR CONFIGURATION ==========
#define ULTRASONIC_SAMPLES 7           // Number of readings to take (odd number for median)
#define ULTRASONIC_TIMEOUT_MS 10000    // 10ms timeout for echo (reduced from 50ms for safety)
#define ULTRASONIC_MIN_VALID_CM 2.0    // Minimum valid distance
#define ULTRASONIC_MAX_VALID_CM 150.0  // Maximum valid distance (tank height + margin)
#define ULTRASONIC_OUTLIER_THRESHOLD 2.0 // Standard deviations for outlier detection
#define ULTRASONIC_STABILITY_THRESHOLD 5.0 // Maximum allowed variation between readings (%)
#define ULTRASONIC_RECOVERY_ATTEMPTS 3   // Number of recovery attempts before marking invalid

// ========== ULTRASONIC SENSOR RELIABILITY TRACKING ==========
float ultrasonicReliabilityHistory[10] = {1.0}; // Track last 10 reliability scores
int ultrasonicReliabilityIndex = 0;
int ultrasonicConsecutiveErrors = 0;
int ultrasonicRecoveryAttempts = 0;

// ========== ENHANCED ULTRASONIC SENSOR FUNCTIONS ==========
void readUltrasonicSensor() {
  Serial.println("📡 Reading ultrasonic sensor (enhanced)...");

  // Take multiple readings for statistical analysis
  float readings[ULTRASONIC_SAMPLES];
  int validReadings = 0;
  float sum = 0.0;
  float sumSquares = 0.0;

  // Collect multiple samples
  for (int i = 0; i < ULTRASONIC_SAMPLES; i++) {
    float distance = readUltrasonicDistance();

    if (distance > 0) {
      readings[validReadings] = distance;
      sum += distance;
      sumSquares += distance * distance;
      validReadings++;
    }

    // Small delay between readings to avoid interference
    delay(10);
  }

  if (validReadings < 3) {
    // Not enough valid readings
    Serial.printf("❌ Ultrasonic: Only %d valid readings out of %d\n", validReadings, ULTRASONIC_SAMPLES);
    ultrasonicValid = false;
    ultrasonicConsecutiveErrors++;
    updateUltrasonicReliability(0.0);
    return;
  }

  // Calculate statistics
  float mean = sum / validReadings;
  float variance = (sumSquares / validReadings) - (mean * mean);
  float stdDev = sqrt(variance);

  // Sort readings for median calculation
  sortReadings(readings, validReadings);

  // Use median as primary measurement (more robust against outliers)
  float medianDistance = readings[validReadings / 2];

  // Outlier detection using standard deviation
  float filteredSum = 0.0;
  int filteredCount = 0;

  for (int i = 0; i < validReadings; i++) {
    if (abs(readings[i] - mean) <= (ULTRASONIC_OUTLIER_THRESHOLD * stdDev)) {
      filteredSum += readings[i];
      filteredCount++;
    }
  }

  float filteredMean = (filteredCount > 0) ? filteredSum / filteredCount : medianDistance;

  // Validate the filtered reading
  if (filteredMean >= ULTRASONIC_MIN_VALID_CM && filteredMean <= ULTRASONIC_MAX_VALID_CM) {
    // Check stability (variation between readings)
    float stability = (stdDev / mean) * 100.0;

    if (stability <= ULTRASONIC_STABILITY_THRESHOLD) {
      // Reading is stable and valid
      ultrasonicLevel = TANK_HEIGHT_CM - (filteredMean - SENSOR_OFFSET_CM);
      ultrasonicPercentage = (ultrasonicLevel / TANK_HEIGHT_CM) * 100.0;

      // Ensure valid ranges
      if (ultrasonicLevel < 0) ultrasonicLevel = 0;
      if (ultrasonicPercentage < 0) ultrasonicPercentage = 0;
      if (ultrasonicPercentage > 100) ultrasonicPercentage = 100;

      ultrasonicValid = true;
      ultrasonicConsecutiveErrors = 0;
      ultrasonicRecoveryAttempts = 0;

      // Calculate reliability score based on stability and sample quality
      float reliability = 1.0 - (stability / ULTRASONIC_STABILITY_THRESHOLD);
      if (reliability < 0) reliability = 0;
      updateUltrasonicReliability(reliability);

      Serial.printf("📏 Ultrasonic: %.1fcm | %.1f%% | Distance: %.1fcm | Stability: %.1f%% | Reliability: %.1f%% ✅\n",
                    ultrasonicLevel, ultrasonicPercentage, filteredMean, stability, reliability * 100);

    } else {
      // Reading is unstable
      Serial.printf("⚠️ Ultrasonic unstable: %.1fcm (variation: %.1f%% > %.1f%% threshold)\n",
                    filteredMean, stability, ULTRASONIC_STABILITY_THRESHOLD);
      ultrasonicValid = false;
      ultrasonicConsecutiveErrors++;
      updateUltrasonicReliability(0.3); // Low reliability for unstable readings
    }

  } else {
    Serial.printf("⚠️ Ultrasonic out of range: %.1fcm (valid: %.1f-%.1fcm)\n",
                  filteredMean, ULTRASONIC_MIN_VALID_CM, ULTRASONIC_MAX_VALID_CM);
    ultrasonicValid = false;
    ultrasonicConsecutiveErrors++;
    updateUltrasonicReliability(0.0);
  }

  // Recovery mechanism for persistent errors
  if (ultrasonicConsecutiveErrors >= 5 && ultrasonicRecoveryAttempts < ULTRASONIC_RECOVERY_ATTEMPTS) {
    Serial.println("🔧 Attempting ultrasonic sensor recovery...");
    ultrasonicRecoveryAttempts++;
    performUltrasonicRecovery();
  }
}

float readUltrasonicDistance() {
  // Check if ultrasonic sensor pins are properly configured
  if (TRIG_PIN < 0 || ECHO_PIN < 0) {
    Serial.println("❌ Ultrasonic sensor pins not configured");
    return -1.0;
  }

  // Trigger ultrasonic sensor with improved timing and safety checks
  digitalWrite(TRIG_PIN, LOW);
  delayMicroseconds(5);  // Longer low pulse for cleaner trigger
  digitalWrite(TRIG_PIN, HIGH);
  delayMicroseconds(15); // Slightly longer trigger pulse
  digitalWrite(TRIG_PIN, LOW);

  // Read echo with timeout - use a more conservative timeout
  // For water tanks, we expect distances up to ~120cm, so timeout should be ~7ms
  // But add extra margin for safety
  long duration = pulseIn(ECHO_PIN, HIGH, 10000); // 10ms timeout instead of 50ms

  if (duration > 0 && duration < 30000) { // Valid duration range (roughly 2cm to 510cm)
    // Convert to distance with temperature compensation (assuming ~20°C)
    float distance = (duration * 0.0343) / 2; // Speed of sound at 20°C: 343 m/s = 0.0343 cm/us

    // Validate distance is within reasonable tank range
    if (distance >= ULTRASONIC_MIN_VALID_CM && distance <= ULTRASONIC_MAX_VALID_CM) {
      return distance;
    } else {
      Serial.printf("⚠️ Ultrasonic distance out of range: %.2f cm\n", distance);
      return -1.0;
    }
  }

  // No valid echo received
  return -1.0;
}

void sortReadings(float readings[], int count) {
  // Simple bubble sort for small arrays
  for (int i = 0; i < count - 1; i++) {
    for (int j = 0; j < count - i - 1; j++) {
      if (readings[j] > readings[j + 1]) {
        float temp = readings[j];
        readings[j] = readings[j + 1];
        readings[j + 1] = temp;
      }
    }
  }
}

void updateUltrasonicReliability(float currentReliability) {
  // Update rolling average of reliability
  ultrasonicReliabilityHistory[ultrasonicReliabilityIndex] = currentReliability;
  ultrasonicReliabilityIndex = (ultrasonicReliabilityIndex + 1) % 10;

  // Calculate average reliability over last 10 readings
  float sum = 0.0;
  for (int i = 0; i < 10; i++) {
    sum += ultrasonicReliabilityHistory[i];
  }
  ultrasonicSensorReliability = sum / 10.0;
}

void performUltrasonicRecovery() {
  Serial.println("🔧 Performing ultrasonic sensor recovery...");

  // Try different trigger patterns to clear any stuck echoes
  for (int attempt = 0; attempt < 3; attempt++) {
    // Send multiple trigger pulses to clear any residual echoes
    for (int i = 0; i < 5; i++) {
      digitalWrite(TRIG_PIN, HIGH);
      delayMicroseconds(10);
      digitalWrite(TRIG_PIN, LOW);
      delayMicroseconds(100);
    }

    delay(100); // Wait for any echoes to settle

    // Test reading
    float testDistance = readUltrasonicDistance();
    if (testDistance > 0 && testDistance <= ULTRASONIC_MAX_VALID_CM) {
      Serial.printf("🔧 Recovery successful on attempt %d: %.1fcm\n", attempt + 1, testDistance);
      return;
    }
  }

  Serial.println("❌ Ultrasonic recovery failed - sensor may need physical inspection");
}

// ========== WIRE INTERFERENCE DETECTION ==========
void checkForWireInterference() {
  static unsigned long lastInterferenceCheck = 0;
  static int consecutiveShortReadings = 0;

  if (millis() - lastInterferenceCheck < 30000) return; // Check every 30 seconds
  lastInterferenceCheck = millis();

  // Look for patterns that indicate wire interference:
  // 1. Consistently short readings (< 10cm when tank should have water)
  // 2. Very stable readings that don't change with water level
  // 3. Readings that are exactly the same over multiple measurements

  if (ultrasonicValid && ultrasonicLevel < 10.0 && ultrasonicLevel > 0) {
    consecutiveShortReadings++;
    if (consecutiveShortReadings >= 3) {
      Serial.println("⚠️  POTENTIAL WIRE INTERFERENCE DETECTED!");
      Serial.println("   Ultrasonic sensor reading unusually short distances");
      Serial.println("   Check that no wires/cables are in the sensor's beam path");
      Serial.printf("   Current reading: %.1fcm (expected: >10cm for water tank)\n", ultrasonicLevel);

      // Could trigger an alert here
      alertActive = true;
    }
  } else {
    consecutiveShortReadings = 0;
  }
}

// ========== CROSS-VALIDATION FUNCTIONS ==========
bool validateUltrasonicAgainstAnalog() {
  if (!ultrasonicValid) return false;

  // Count valid analog sensors
  int validAnalogCount = 0;
  float analogAverage = 0.0;

  for (int i = 0; i < NUM_HIGH_SENSITIVITY_SENSORS; i++) {
    if (sensors[i].isConnected) {
      validAnalogCount++;
      analogAverage += sensors[i].filteredValue;
    }
  }

  if (validAnalogCount < 2) return true; // Not enough analog sensors for validation

  analogAverage /= validAnalogCount;

  // Calculate difference between ultrasonic and analog readings
  float difference = abs(ultrasonicPercentage - analogAverage);
  float allowedDifference = 15.0 + (analogAverage * 0.1); // 15% + 10% of reading

  if (difference > allowedDifference) {
    Serial.printf("⚠️ Ultrasonic validation failed: Ultrasonic %.1f%% vs Analog %.1f%% (diff: %.1f%% > %.1f%% allowed)\n",
                  ultrasonicPercentage, analogAverage, difference, allowedDifference);
    return false;
  }

  Serial.printf("✅ Ultrasonic validation passed: Ultrasonic %.1f%% vs Analog %.1f%% (diff: %.1f%%)\n",
                ultrasonicPercentage, analogAverage, difference);
  return true;
}

void applyUltrasonicCorrection() {
  // If ultrasonic fails validation, reduce its reliability score
  if (!validateUltrasonicAgainstAnalog()) {
    ultrasonicSensorReliability *= 0.7; // Reduce reliability by 30%
    if (ultrasonicSensorReliability < 0.2) {
      ultrasonicSensorReliability = 0.2; // Minimum reliability
    }
    Serial.printf("🔧 Applied ultrasonic correction - new reliability: %.1f%%\n",
                  ultrasonicSensorReliability * 100);
  } else {
    // Validation passed, gradually increase reliability
    if (ultrasonicSensorReliability < 1.0) {
      ultrasonicSensorReliability += 0.1;
      if (ultrasonicSensorReliability > 1.0) ultrasonicSensorReliability = 1.0;
    }
  }
}

// ========== HIGH SENSITIVITY SENSOR FUNCTIONS ==========
void readHighSensitivitySensors() {
  Serial.println("🔍 Reading high-sensitivity sensors...");

  int validSensorCount = 0;
  float totalPercentage = 0.0;

  for (int i = 0; i < NUM_HIGH_SENSITIVITY_SENSORS; i++) {
    // Validate pin number
    if (sensors[i].pin < 0 || sensors[i].pin > 39) {
      Serial.printf("❌ Invalid pin number for sensor %d: %d\n", i, sensors[i].pin);
      sensors[i].isConnected = false;
      sensors[i].rawValue = 0.0;
      sensors[i].percentage = 0.0;
      sensors[i].filteredValue = 0.0;
      sensors[i].lastReadTime = millis();
      continue;
    }

    // Read analog value (0-4095 for ESP32) with error handling
    int rawADC = 0;
    bool readSuccess = false;

    // Try to read analog value with timeout protection
    unsigned long startTime = millis();
    while (millis() - startTime < 100) { // 100ms timeout for analog read
      rawADC = analogRead(sensors[i].pin);
      if (rawADC >= 0 && rawADC <= 4095) {
        readSuccess = true;
        break;
      }
      delay(1);
    }

    if (!readSuccess) {
      Serial.printf("❌ Failed to read analog value from pin %d\n", sensors[i].pin);
      sensors[i].isConnected = false;
      sensors[i].rawValue = 0.0;
      sensors[i].percentage = 0.0;
      sensors[i].filteredValue = 0.0;
      sensors[i].lastReadTime = millis();
      continue;
    }

    sensors[i].rawValue = rawADC;

    // Convert ADC to voltage (3.3V reference)
    float voltage = (rawADC / 4095.0) * 3.3;

    // Enhanced sensor connection detection
    // Check for reasonable voltage range (0.05V to 3.2V) and not stuck at rail
    bool reasonableVoltage = (voltage > 0.05 && voltage < 3.2);
    bool notStuckAtRail = (rawADC > 50 && rawADC < 4000); // Not at 0% or 100% ADC

    sensors[i].isConnected = reasonableVoltage && notStuckAtRail;

    // Convert voltage to water level percentage
    // This assumes the sensor outputs 0V = empty, 3.3V = full
    // Adjust calibration based on your specific sensor characteristics
    sensors[i].percentage = (voltage / 3.3) * 100.0;

    // Clamp percentage to valid range
    if (sensors[i].percentage < 0) sensors[i].percentage = 0;
    if (sensors[i].percentage > 100) sensors[i].percentage = 100;

    // Apply simple filtering (exponential moving average)
    if (sensors[i].filteredValue == 0.0) {
      sensors[i].filteredValue = sensors[i].percentage; // Initialize on first reading
    } else {
      sensors[i].filteredValue = (sensors[i].filteredValue * 0.7) + (sensors[i].percentage * 0.3);
    }

    // Clamp filtered value
    if (sensors[i].filteredValue < 0) sensors[i].filteredValue = 0;
    if (sensors[i].filteredValue > 100) sensors[i].filteredValue = 100;

    sensors[i].lastReadTime = millis();

    if (sensors[i].isConnected) {
      validSensorCount++;
      totalPercentage += sensors[i].filteredValue;
      Serial.printf("🔍 %s: %.2fV | %.1f%% | Filtered: %.1f%% ✅\n",
                    sensors[i].name.c_str(), voltage, sensors[i].percentage, sensors[i].filteredValue);
    } else {
      Serial.printf("🔍 %s: %.2fV (ADC: %d) | DISCONNECTED ❌\n", sensors[i].name.c_str(), voltage, rawADC);
    }
  }

  Serial.printf("📊 High-sensitivity sensors: %d/%d connected\n", validSensorCount, NUM_HIGH_SENSITIVITY_SENSORS);
}

// ========== SENSOR FUSION FUNCTIONS ==========
void performSensorFusion() {
  Serial.println("🔄 Performing sensor fusion with adaptive weighting...");

  // Count valid analog sensors
  int validAnalogSensors = 0;
  float analogAverage = 0.0;
  float analogReliability = 0.0;

  for (int i = 0; i < NUM_HIGH_SENSITIVITY_SENSORS; i++) {
    if (sensors[i].isConnected) {
      validAnalogSensors++;
      analogAverage += sensors[i].filteredValue;

      // Calculate analog sensor reliability based on connection stability
      if (sensors[i].lastReadTime > 0) {
        unsigned long timeSinceLastRead = millis() - sensors[i].lastReadTime;
        if (timeSinceLastRead < 10000) { // Within 10 seconds
          analogReliability += 1.0;
        } else if (timeSinceLastRead < 30000) { // Within 30 seconds
          analogReliability += 0.7;
        } else {
          analogReliability += 0.3; // Stale reading
        }
      }
    }
  }

  if (validAnalogSensors > 0) {
    analogAverage /= validAnalogSensors;
    analogReliability /= validAnalogSensors;
  }

  // Adaptive weighting based on sensor reliability
  float ultrasonicWeight, analogWeight;

  if (ultrasonicValid && validAnalogSensors > 0) {
    // Both sensor types available - use adaptive weighting
    float totalReliability = ultrasonicSensorReliability + analogReliability;

    if (totalReliability > 0) {
      ultrasonicWeight = ultrasonicSensorReliability / totalReliability;
      analogWeight = analogReliability / totalReliability;
    } else {
      // Fallback to default weights if reliability calculation fails
      ultrasonicWeight = ULTRASONIC_WEIGHT;
      analogWeight = ANALOG_WEIGHT;
    }

    // Fuse the readings
    fusedPercentage = (ultrasonicPercentage * ultrasonicWeight) + (analogAverage * analogWeight);
    sensorReliability = (ultrasonicSensorReliability + analogReliability) / 2.0;

    Serial.printf("🔄 Adaptive Fusion: Ultrasonic %.1f%% (weight: %.2f, reliability: %.1f%%) + Analog %.1f%% (weight: %.2f, reliability: %.1f%%) = Fused %.1f%% (overall reliability: %.1f%%)\n",
                  ultrasonicPercentage, ultrasonicWeight, ultrasonicSensorReliability * 100,
                  analogAverage, analogWeight, analogReliability * 100,
                  fusedPercentage, sensorReliability * 100);

  } else if (ultrasonicValid) {
    // Only ultrasonic available
    fusedPercentage = ultrasonicPercentage;
    sensorReliability = ultrasonicSensorReliability * 0.8; // Slightly reduced due to single sensor type
    Serial.printf("🔄 Fusion: Only ultrasonic %.1f%% (reliability: %.1f%%)\n",
                  fusedPercentage, sensorReliability * 100);

  } else if (validAnalogSensors > 0) {
    // Only analog sensors available
    fusedPercentage = analogAverage;
    sensorReliability = analogReliability * 0.9; // Good reliability with multiple analog sensors
    Serial.printf("🔄 Fusion: Only analog %.1f%% (reliability: %.1f%%)\n",
                  fusedPercentage, sensorReliability * 100);

  } else {
    // No valid sensors - use last known good value if available
    static float lastGoodPercentage = 50.0; // Default fallback
    if (fusedPercentage > 0) {
      lastGoodPercentage = fusedPercentage;
    }
    fusedPercentage = lastGoodPercentage;
    sensorReliability = 0.1; // Very low reliability
    Serial.printf("❌ Fusion: No valid sensors! Using last good value: %.1f%% (reliability: %.1f%%)\n",
                  fusedPercentage, sensorReliability * 100);
    errorCount++;
  }

  // Convert percentage to level
  fusedLevel = (fusedPercentage / 100.0) * TANK_HEIGHT_CM;

  // Ensure valid ranges
  if (fusedLevel < 0) fusedLevel = 0;
  if (fusedPercentage < 0) fusedPercentage = 0;
  if (fusedPercentage > 100) fusedPercentage = 100;

  // Update current values for backward compatibility
  currentLevel = fusedLevel;
  currentPercentage = fusedPercentage;
  currentVolume = (currentPercentage / 100.0) * TANK_CAPACITY_LITERS;
}

// ========== COMMUNICATION FUNCTIONS ==========
void maintainWiFiConnection() {
  if (WiFi.status() != WL_CONNECTED) {
    if (wifiConnected) {
      Serial.println("📵 WiFi disconnected - attempting reconnection");
      wifiConnected = false;
      digitalWrite(STATUS_LED_PIN, LOW);
    }
    
    WiFi.reconnect();
    delay(1000);
    
    if (WiFi.status() == WL_CONNECTED) {
      wifiConnected = true;
      Serial.println("✅ WiFi reconnected: " + WiFi.localIP().toString());
      digitalWrite(STATUS_LED_PIN, HIGH);
    }
  }
}

void checkBackendAvailability() {
  if (!wifiConnected) {
    backendAvailable = false;
    return;
  }
  
  // Reset watchdog before HTTP operation
  esp_task_wdt_reset();
  
  HTTPClient http;
  String url = String("http://") + BACKEND_HOST + ":" + BACKEND_PORT + "/api/health";
  
  if (http.begin(url)) {
    http.setTimeout(5000);
    int httpCode = http.GET();
    
    if (httpCode == 200) {
      if (!backendAvailable) {
        Serial.println("✅ Backend available");
        backendAvailable = true;
      }
    } else {
      if (backendAvailable) {
        Serial.printf("❌ Backend unavailable (HTTP %d)\n", httpCode);
        backendAvailable = false;
      }
    }
    http.end();
  }
  
  // Reset watchdog after HTTP operation
  esp_task_wdt_reset();
}

void sendHeartbeat() {
  // Reset watchdog before HTTP operation
  esp_task_wdt_reset();
  
  HTTPClient http;
  String url = String("http://") + BACKEND_HOST + ":" + BACKEND_PORT + "/api/esp32/heartbeat";
  
  if (http.begin(url)) {
    http.addHeader("Content-Type", "application/json");
    http.addHeader("x-device-id", DEVICE_ID);
    http.addHeader("x-api-key", DEVICE_API_KEY);
    
    // Create heartbeat payload
    DynamicJsonDocument doc(512);
    doc["device_id"] = DEVICE_ID;
    doc["device_type"] = "top_tank_monitor";
    doc["timestamp"] = millis();
    doc["uptime_ms"] = millis() - bootTime;
    doc["wifi_rssi"] = WiFi.RSSI();
    doc["free_heap"] = ESP.getFreeHeap();
    doc["level_percentage"] = currentPercentage;
    doc["water_level_cm"] = currentLevel;
    doc["volume_liters"] = currentVolume;
    doc["sensor_reliability"] = sensorReliability;

    // Add ultrasonic sensor data
    doc["ultrasonic_sensor"]["valid"] = ultrasonicValid;
    if (ultrasonicValid) {
      doc["ultrasonic_sensor"]["level_cm"] = ultrasonicLevel;
      doc["ultrasonic_sensor"]["percentage"] = ultrasonicPercentage;
    }

    // Add high-sensitivity sensor data
    JsonArray sensorArray = doc.createNestedArray("high_sensitivity_sensors");
    for (int i = 0; i < NUM_HIGH_SENSITIVITY_SENSORS; i++) {
      JsonObject sensorObj = sensorArray.createNestedObject();
      sensorObj["name"] = sensors[i].name;
      sensorObj["pin"] = sensors[i].pin;
      sensorObj["connected"] = sensors[i].isConnected;
      sensorObj["raw_adc"] = sensors[i].rawValue;
      sensorObj["voltage"] = (sensors[i].rawValue / 4095.0) * 3.3;
      sensorObj["percentage"] = sensors[i].percentage;
      sensorObj["filtered_percentage"] = sensors[i].filteredValue;
    }

    // Add fused sensor data
    doc["fused_sensor"]["level_cm"] = fusedLevel;
    doc["fused_sensor"]["percentage"] = fusedPercentage;

    doc["alert_active"] = alertActive;
    doc["emergency_stop_active"] = emergencyStopActive;
    doc["system_healthy"] = systemHealthy;
    doc["error_count"] = errorCount;
    
    String payload;
    serializeJson(doc, payload);
    
    int httpCode = http.POST(payload);
    if (httpCode == 200) {
      Serial.println("💓 Heartbeat sent successfully");
    } else {
      Serial.printf("❌ Heartbeat failed (HTTP %d)\n", httpCode);
    }
    http.end();
  }
  
  // Reset watchdog after HTTP operation
  esp_task_wdt_reset();
}

String generateHMACSignature(String message) {
  // Create HMAC-SHA256 signature
  byte hmacResult[32];
  mbedtls_md_context_t ctx;
  mbedtls_md_type_t md_type = MBEDTLS_MD_SHA256;
  
  mbedtls_md_init(&ctx);
  mbedtls_md_setup(&ctx, mbedtls_md_info_from_type(md_type), 1);
  mbedtls_md_hmac_starts(&ctx, (const unsigned char*)DEVICE_HMAC_SECRET, strlen(DEVICE_HMAC_SECRET));
  mbedtls_md_hmac_update(&ctx, (const unsigned char*)message.c_str(), message.length());
  mbedtls_md_hmac_finish(&ctx, hmacResult);
  mbedtls_md_free(&ctx);
  
  // Convert to hex string
  String signature = "";
  for (int i = 0; i < 32; i++) {
    if (hmacResult[i] < 16) signature += "0";
    signature += String(hmacResult[i], HEX);
  }
  
  return signature;
}

// ========== COMMAND PROCESSING ==========
void checkPendingCommands() {
  if (!wifiConnected || !backendAvailable) {
    return;
  }
  
  // Reset watchdog before HTTP operation
  esp_task_wdt_reset();
  
  HTTPClient http;
  String url = String("http://") + BACKEND_HOST + ":" + BACKEND_PORT + "/api/esp32/commands/" + DEVICE_ID;
  
  if (http.begin(url)) {
    http.addHeader("x-device-id", DEVICE_ID);
    http.addHeader("x-api-key", DEVICE_API_KEY);
    http.setTimeout(5000); // 5 second timeout
    
    int httpCode = http.GET();
    
    if (httpCode == 200) {
      String response = http.getString();
      
      DynamicJsonDocument doc(1024);
      DeserializationError error = deserializeJson(doc, response);
      
      if (!error && doc["commands"].is<JsonArray>()) {
        JsonArray commands = doc["commands"];
        
        for (JsonObject command : commands) {
          String commandId = command["id"] | "";
          String commandType = command["command_type"] | "";
          JsonObject payload = command["payload"];
          
          Serial.printf("📥 Processing command: %s (Type: %s)\n", commandId.c_str(), commandType.c_str());
          
          if (commandType == "emergency_stop") {
            processEmergencyStop(commandId, payload);
          } else if (commandType == "emergency_reset") {
            processEmergencyReset(commandId, payload);
          } else if (commandType == "system_restart") {
            processSystemRestart(commandId, payload);
          } else {
            Serial.printf("⚠️ Unknown command type: %s\n", commandType.c_str());
            acknowledgeCommand(commandId, "unknown_command_type");
          }
        }
      }
    } else if (httpCode != 404) { // 404 is normal (no commands)
      Serial.printf("❌ Command check failed (HTTP %d)\n", httpCode);
    }
    http.end();
  }
  
  // Reset watchdog after HTTP operation
  esp_task_wdt_reset();
}

void processEmergencyStop(String commandId, JsonObject payload) {
  Serial.printf("🚨 EMERGENCY STOP COMMAND RECEIVED: %s\n", commandId.c_str());
  
  // Set emergency stop state
  emergencyStopActive = true;
  systemInPanic = true;
  Serial.println("🚨 SYSTEM IN EMERGENCY STATE");
  
  // Sound emergency buzzer pattern (5 quick beeps)
  for (int i = 0; i < 5; i++) {
    digitalWrite(BUZZER_PIN, HIGH);
    delay(100);
    digitalWrite(BUZZER_PIN, LOW);
    delay(100);
  }
  
  // Send emergency stop command to sump ESP32
  sendMotorCommand("EMERGENCY_STOP");
  
  // Get emergency reason if provided
  String reason = payload["reason"] | "User initiated emergency stop";
  Serial.printf("🔍 Emergency reason: %s\n", reason.c_str());
  
  // Acknowledge immediately
  acknowledgeCommand(commandId, "emergency_stop_executed");
}

void processEmergencyReset(String commandId, JsonObject payload) {
  Serial.printf("🔄 EMERGENCY RESET COMMAND RECEIVED: %s\n", commandId.c_str());
  
  if (!emergencyStopActive) {
    Serial.println("ℹ️ No emergency stop active - reset not needed");
    acknowledgeCommand(commandId, "no_emergency_active");
    return;
  }
  
  // Clear emergency stop state
  emergencyStopActive = false;
  systemInPanic = false;
  Serial.println("✅ EMERGENCY STOP CLEARED");
  
  // Send emergency reset command to sump ESP32
  sendMotorCommand("EMERGENCY_RESET");
  
  // Sound confirmation beep (2 short beeps)
  for (int i = 0; i < 2; i++) {
    digitalWrite(BUZZER_PIN, HIGH);
    delay(200);
    digitalWrite(BUZZER_PIN, LOW);
    delay(200);
  }
  
  Serial.println("🔄 SYSTEM RESET COMPLETE");
  acknowledgeCommand(commandId, "emergency_reset_completed");
}

void processSystemRestart(String commandId, JsonObject payload) {
  Serial.printf("🔄 SYSTEM RESTART COMMAND RECEIVED: %s\n", commandId.c_str());
  
  // Get restart delay if provided
  int delay_ms = payload["delay_ms"] | 5000; // Default 5 second delay
  
  Serial.printf("⏰ System will restart in %d ms\n", delay_ms);
  acknowledgeCommand(commandId, "restart_scheduled");
  
  delay(delay_ms);
  ESP.restart();
}

void acknowledgeCommand(String commandId, String status) {
  if (!wifiConnected || !backendAvailable) {
    return;
  }
  
  // Reset watchdog before HTTP operation
  esp_task_wdt_reset();
  
  HTTPClient http;
  String url = String("http://") + BACKEND_HOST + ":" + BACKEND_PORT + "/api/esp32/commands/" + commandId + "/acknowledge";
  
  if (http.begin(url)) {
    http.addHeader("Content-Type", "application/json");
    http.addHeader("x-device-id", DEVICE_ID);
    http.addHeader("x-api-key", DEVICE_API_KEY);
    
    DynamicJsonDocument doc(256);
    doc["device_id"] = DEVICE_ID;
    doc["status"] = status;
    doc["timestamp"] = millis();
    
    String payload;
    serializeJson(doc, payload);
    
    int httpCode = http.POST(payload);
    if (httpCode == 200) {
      Serial.printf("✅ Command acknowledged: %s (%s)\n", commandId.c_str(), status.c_str());
    } else {
      Serial.printf("❌ Acknowledge failed (HTTP %d)\n", httpCode);
    }
    http.end();
  }
  
  // Reset watchdog after HTTP operation
  esp_task_wdt_reset();
}

// ========== CLOUD COMMUNICATION FUNCTIONS ==========
void checkCloudAvailability() {
  if (!wifiConnected) {
    cloudAvailable = false;
    return;
  }

  // Reset watchdog before HTTP operation
  esp_task_wdt_reset();

  HTTPClient http;
  String url = String(SUPABASE_URL) + "/rest/v1/tank_readings?select=esp32_id&esp32_id=eq." + DEVICE_ID + "&limit=1";

  if (http.begin(url)) {
    http.addHeader("apikey", SUPABASE_ANON_KEY);
    http.addHeader("Authorization", String("Bearer ") + SUPABASE_ANON_KEY);
    http.setTimeout(5000); // 5 second timeout

    int httpCode = http.GET();

    if (httpCode == 200) {
      cloudAvailable = true;
      Serial.println("☁️ Cloud: Available");
    } else {
      cloudAvailable = false;
      Serial.printf("☁️ Cloud: Unavailable (HTTP %d)\n", httpCode);
    }
    http.end();
  } else {
    cloudAvailable = false;
    Serial.println("☁️ Cloud: Connection failed");
  }

  // Reset watchdog after HTTP operation
  esp_task_wdt_reset();
}

void sendDataToCloud() {
  if (!wifiConnected || !cloudAvailable || !CLOUD_ENABLED) {
    return;
  }

  // Reset watchdog before HTTP operation
  esp_task_wdt_reset();

  Serial.println("☁️ Syncing data to Supabase...");

  HTTPClient http;
  String url = String(SUPABASE_URL) + "/rest/v1/tank_readings";

  if (http.begin(url)) {
    http.addHeader("Content-Type", "application/json");
    http.addHeader("apikey", SUPABASE_ANON_KEY);
    http.addHeader("Authorization", String("Bearer ") + SUPABASE_ANON_KEY);

    // Create JSON payload for Supabase
    DynamicJsonDocument doc(2048);

    doc["esp32_id"] = DEVICE_ID;
    doc["tank_type"] = "top_tank";
    doc["level_percentage"] = currentPercentage;
    doc["level_liters"] = (currentPercentage / 100.0) * TANK_CAPACITY_LITERS;
    doc["sensor_health"] = systemHealthy ? "good" : "warning";
    doc["signal_strength"] = WiFi.RSSI();
    doc["motor_running"] = false; // Top tank doesn't control motor
    doc["manual_override"] = false;
    doc["auto_mode_enabled"] = true;
    doc["connection_state"] = wifiConnected ? "connected" : "disconnected";
    doc["timestamp"] = getISOTimestamp();

    // Add sensor data
    JsonObject sensorsObj = doc.createNestedObject("sensors");
    sensorsObj["ultrasonic_level"] = ultrasonicDistance;
    sensorsObj["ultrasonic_percentage"] = ultrasonicPercentage;
    sensorsObj["ultrasonic_valid"] = ultrasonicValid;

    // Add high-sensitivity sensor data
    JsonArray sensorArray = sensorsObj.createNestedArray("high_sensitivity_sensors");
    for (int i = 0; i < NUM_HIGH_SENSITIVITY_SENSORS; i++) {
      JsonObject sensorObj = sensorArray.createNestedObject();
      sensorObj["name"] = sensors[i].name;
      sensorObj["connected"] = sensors[i].isConnected;
      sensorObj["raw_adc"] = sensors[i].rawValue;
      sensorObj["percentage"] = sensors[i].filteredValue;
    }

    // Add fused sensor data
    sensorsObj["fused_level"] = fusedLevel;
    sensorsObj["fused_percentage"] = fusedPercentage;

    String payload;
    serializeJson(doc, payload);

    int httpCode = http.POST(payload);
    if (httpCode == 201) {
      Serial.println("☁️ Data synced to Supabase successfully");
    } else {
      Serial.printf("❌ Cloud sync failed (HTTP %d)\n", httpCode);
      String response = http.getString();
      Serial.println("Response: " + response);
    }
    http.end();
  }

  // Reset watchdog after HTTP operation
  esp_task_wdt_reset();
}

void checkCloudCommands() {
  if (!wifiConnected || !cloudAvailable || !CLOUD_ENABLED) {
    return;
  }

  // Reset watchdog before HTTP operation
  esp_task_wdt_reset();

  HTTPClient http;
  String url = String(SUPABASE_URL) + "/rest/v1/device_commands?select=*&device_id=eq." + DEVICE_ID + "&acknowledged=eq.false&order=created_at.asc";

  if (http.begin(url)) {
    http.addHeader("apikey", SUPABASE_ANON_KEY);
    http.addHeader("Authorization", String("Bearer ") + SUPABASE_ANON_KEY);
    http.setTimeout(5000); // 5 second timeout

    int httpCode = http.GET();

    if (httpCode == 200) {
      String response = http.getString();

      DynamicJsonDocument doc(2048);
      DeserializationError error = deserializeJson(doc, response);

      if (!error && doc.is<JsonArray>()) {
        JsonArray commands = doc.as<JsonArray>();

        for (JsonObject command : commands) {
          String commandId = command["id"];
          String commandType = command["type"] | command["event_type"];
          JsonObject payload = command["payload"];

          Serial.printf("☁️ Processing cloud command: %s (Type: %s)\n", commandId.c_str(), commandType.c_str());

          if (commandType == "emergency_stop") {
            processEmergencyStop(commandId, payload);
          } else if (commandType == "emergency_reset") {
            processEmergencyReset(commandId, payload);
          } else if (commandType == "system_restart") {
            processSystemRestart(commandId, payload);
          }

          // Acknowledge the command
          acknowledgeCloudCommand(commandId, "processed");
        }
      }
    } else {
      Serial.printf("❌ Cloud commands check failed (HTTP %d)\n", httpCode);
    }
    http.end();
  }

  // Reset watchdog after HTTP operation
  esp_task_wdt_reset();
}

void acknowledgeCloudCommand(String commandId, String status) {
  if (!wifiConnected || !cloudAvailable || !CLOUD_ENABLED) {
    return;
  }

  // Reset watchdog before HTTP operation
  esp_task_wdt_reset();

  HTTPClient http;
  String url = String(SUPABASE_URL) + "/rest/v1/device_commands?id=eq." + commandId;

  if (http.begin(url)) {
    http.addHeader("Content-Type", "application/json");
    http.addHeader("apikey", SUPABASE_ANON_KEY);
    http.addHeader("Authorization", String("Bearer ") + SUPABASE_ANON_KEY);

    DynamicJsonDocument doc(256);
    doc["acknowledged"] = true;
    doc["acknowledged_at"] = getISOTimestamp();
    doc["status"] = status;

    String payload;
    serializeJson(doc, payload);

    int httpCode = http.PATCH(payload);
    if (httpCode == 200) {
      Serial.printf("☁️ Cloud command acknowledged: %s (%s)\n", commandId.c_str(), status.c_str());
    } else {
      Serial.printf("❌ Cloud acknowledge failed (HTTP %d)\n", httpCode);
    }
    http.end();
  }

  // Reset watchdog after HTTP operation
  esp_task_wdt_reset();
}

String getISOTimestamp() {
  time_t now;
  time(&now);
  struct tm timeinfo;
  gmtime_r(&now, &timeinfo);

  char buffer[25];
  strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%SZ", &timeinfo);
  return String(buffer);
}

// ========== MOTOR CONTROL FUNCTIONS ==========
void autoMotorControl() {
  // Use analog sensors primarily for control decisions (more reliable than ultrasonic)
  // Ultrasonic is only for display/backup readings

  // Count valid analog sensors and get their average
  int validAnalogSensors = 0;
  float analogAverage = 0.0;

  for (int i = 0; i < NUM_HIGH_SENSITIVITY_SENSORS; i++) {
    if (sensors[i].isConnected && sensors[i].filteredValue >= 0) {
      validAnalogSensors++;
      analogAverage += sensors[i].filteredValue;
    }
  }

  float controlPercentage = currentPercentage; // Default to fused reading

  if (validAnalogSensors > 0) {
    analogAverage /= validAnalogSensors;
    controlPercentage = analogAverage; // Use analog sensors for control decisions
    Serial.printf("🎛️ Control using analog sensors: %.1f%% (%d sensors)\n", controlPercentage, validAnalogSensors);
  } else {
    Serial.printf("⚠️ No valid analog sensors! Using fused reading: %.1f%%\n", controlPercentage);
  }

  // Motor control logic using analog sensor data primarily
  if (controlPercentage <= MOTOR_START_LEVEL && lastMotorCommand != "START") {
    Serial.printf("🚰 Top tank low (%.1f%% from analog) - Starting motor\n", controlPercentage);
    sendMotorCommand("START");
    lastMotorCommand = "START";
    lastMotorCommandTime = millis();
    motorCommandSent = true;
  } else if (controlPercentage >= MOTOR_STOP_LEVEL && lastMotorCommand != "STOP") {
    Serial.printf("🚰 Top tank full (%.1f%% from analog) - Stopping motor\n", controlPercentage);
    sendMotorCommand("STOP");
    lastMotorCommand = "STOP";
    lastMotorCommandTime = millis();
    motorCommandSent = true;
  }
}

void sendMotorCommand(String command) {
  if (!wifiConnected) {
    Serial.println("❌ Cannot send motor command - WiFi not connected");
    logCommunicationEvent("WiFi not connected", command, false, 0);
    return;
  }

  lastCommunicationAttempt = millis();
  totalCommandsSent++;

  // Reset watchdog before HTTP operation
  esp_task_wdt_reset();

  HTTPClient http;
  String url = String("http://") + SUMP_ESP32_IP + ":" + SUMP_ESP32_PORT + "/motor";

  Serial.printf("📡 [COMM] Attempting to send '%s' to %s\n", command.c_str(), url.c_str());

  if (http.begin(url)) {
    http.addHeader("Content-Type", "application/json");
    http.setTimeout(MOTOR_COMMAND_TIMEOUT);

    // Create proper command JSON for sump tank
    DynamicJsonDocument doc(256);

    // Convert commands to lowercase format expected by sump tank
    if (command == "START" || command == "start") {
      doc["command"] = "start";
    } else if (command == "STOP" || command == "stop") {
      doc["command"] = "stop";
    } else if (command == "EMERGENCY_STOP" || command == "emergency_stop") {
      doc["command"] = "emergency_stop";
    } else if (command == "EMERGENCY_RESET" || command == "emergency_reset") {
      doc["command"] = "emergency_reset";
    } else {
      String lowercaseCommand = command;
      lowercaseCommand.toLowerCase();
      doc["command"] = lowercaseCommand;
    }

    doc["device_id"] = DEVICE_ID;  // Must match what sump tank expects: "TOP_TANK"
    doc["source"] = "top_tank_monitor";
    doc["top_level_percentage"] = currentPercentage;
    doc["top_tank_level"] = currentLevel;
    doc["top_tank_volume"] = currentVolume;
    doc["sensor_reliability"] = sensorReliability;

    // Add ultrasonic sensor data
    doc["ultrasonic_valid"] = ultrasonicValid;
    if (ultrasonicValid) {
      doc["ultrasonic_level"] = ultrasonicLevel;
      doc["ultrasonic_percentage"] = ultrasonicPercentage;
    }

    // Add high-sensitivity sensor data
    JsonArray sensorArray = doc.createNestedArray("high_sensitivity_sensors");
    for (int i = 0; i < NUM_HIGH_SENSITIVITY_SENSORS; i++) {
      JsonObject sensorObj = sensorArray.createNestedObject();
      sensorObj["name"] = sensors[i].name;
      sensorObj["pin"] = sensors[i].pin;
      sensorObj["connected"] = sensors[i].isConnected;
      sensorObj["raw_value"] = sensors[i].rawValue;
      sensorObj["percentage"] = sensors[i].percentage;
      sensorObj["filtered_percentage"] = sensors[i].filteredValue;
    }

    // Add fused sensor data
    doc["fused_level"] = fusedLevel;
    doc["fused_percentage"] = fusedPercentage;

    doc["timestamp"] = millis();

    String payload;
    serializeJson(doc, payload);

    Serial.printf("📤 [COMM] Sending payload: %s\n", payload.c_str());

    int httpCode = http.POST(payload);
    if (httpCode == 200) {
      String response = http.getString();
      Serial.printf("✅ [COMM] Command '%s' sent successfully (HTTP 200)\n", command.c_str());
      Serial.printf("📥 [COMM] Response: %s\n", response.c_str());

      sumpEsp32Available = true;
      successfulCommands++;
      lastSuccessfulCommunication = millis();
      communicationAlertActive = false;

      logCommunicationEvent("Success", command, true, httpCode);
    } else {
      Serial.printf("❌ [COMM] Command '%s' failed (HTTP %d)\n", command.c_str(), httpCode);
      sumpEsp32Available = false;

      logCommunicationEvent("HTTP Error", command, false, httpCode);

      // Check if we should trigger communication alert
      checkCommunicationAlert();
    }
    http.end();
  } else {
    Serial.printf("❌ [COMM] Failed to initialize HTTP client for command '%s'\n", command.c_str());
    logCommunicationEvent("HTTP Init Failed", command, false, 0);
    checkCommunicationAlert();
  }

  // Reset watchdog after HTTP operation
  esp_task_wdt_reset();
}

// ========== COMMUNICATION FUNCTIONS ==========
void logCommunicationEvent(String event, String command, bool success, int httpCode) {
  commandHistory[commandHistoryIndex].command = command;
  commandHistory[commandHistoryIndex].timestamp = millis();
  commandHistory[commandHistoryIndex].success = success;
  commandHistory[commandHistoryIndex].httpCode = httpCode;

  commandHistoryIndex = (commandHistoryIndex + 1) % MAX_COMMAND_HISTORY;

  Serial.printf("📝 [LOG] %s - Command: %s, Success: %s, HTTP: %d\n",
                event.c_str(), command.c_str(), success ? "YES" : "NO", httpCode);
}

void checkCommunicationAlert() {
  unsigned long timeSinceLastSuccess = millis() - lastSuccessfulCommunication;

  // Trigger alert if no successful communication for 5 minutes
  if (timeSinceLastSuccess > 300000 && !communicationAlertActive) {
    communicationAlertActive = true;
    Serial.println("🚨 [ALERT] ESP32-to-ESP32 communication lost for 5+ minutes!");
    Serial.printf("📊 [STATS] Total commands: %d, Successful: %d (%.1f%%)\n",
                  totalCommandsSent, successfulCommands,
                  totalCommandsSent > 0 ? (successfulCommands * 100.0 / totalCommandsSent) : 0);
  }
}

String getCommunicationStatus() {
  if (!wifiConnected) return "WiFi Disconnected";
  if (!sumpEsp32Available) return "Sump ESP32 Unavailable";
  if (communicationAlertActive) return "Communication Alert";

  unsigned long timeSinceLastSuccess = millis() - lastSuccessfulCommunication;
  if (timeSinceLastSuccess < 30000) return "Excellent"; // < 30s
  if (timeSinceLastSuccess < 120000) return "Good";     // < 2min
  if (timeSinceLastSuccess < 300000) return "Fair";     // < 5min
  return "Poor";
}

float getCommunicationSuccessRate() {
  if (totalCommandsSent == 0) return 100.0;
  // ...existing code...
  // (rest of getCommunicationSuccessRate function)
}

// ========== WEB SERVER HANDLERS ==========
// ========== WEB SERVER HANDLERS ==========
void handleStatus() {
  DynamicJsonDocument doc(1024);
  doc["device_id"] = DEVICE_ID;
  doc["device_type"] = "top_tank_monitor";
  doc["uptime_ms"] = millis() - bootTime;
  doc["level_percentage"] = currentPercentage;
  doc["water_level_cm"] = currentLevel;
  doc["volume_liters"] = currentVolume;
  doc["alert_active"] = alertActive;
  doc["emergency_stop_active"] = emergencyStopActive;
  doc["system_healthy"] = systemHealthy;
  doc["wifi_connected"] = wifiConnected;
  doc["backend_available"] = backendAvailable;
  doc["sump_esp32_available"] = sumpEsp32Available;
  doc["last_motor_command"] = lastMotorCommand;
  doc["free_heap"] = ESP.getFreeHeap();
  doc["wifi_rssi"] = WiFi.RSSI();

  String response;
  serializeJson(doc, response);

  server.send(200, "application/json", response);
}

void handleStatusUpdate() {
  // Handle status update requests
  server.send(200, "application/json", "{\"status\":\"status_update_not_implemented\"}");
}

void handleEmergencyStop() {
  Serial.println("🚨 Web Emergency Stop Triggered");

  emergencyStopActive = true;
  systemInPanic = true;

  sendMotorCommand("EMERGENCY_STOP");

  server.send(200, "application/json", "{\"status\":\"emergency_stop_activated\"}");
}

void handleEmergencyReset() {
  Serial.println("🔄 Web Emergency Reset Triggered");

  if (emergencyStopActive) {
    emergencyStopActive = false;
    systemInPanic = false;

    sendMotorCommand("EMERGENCY_RESET");

    server.send(200, "application/json", "{\"status\":\"emergency_reset_completed\"}");
  } else {
    server.send(200, "application/json", "{\"status\":\"no_emergency_active\"}");
  }
}

// ========== MISSING FUNCTION IMPLEMENTATIONS ==========

void updateStatusIndicators() {
  // Handle alert LED flashing for active alerts
  if (alertActive) {
    if (millis() - lastAlertToggle >= 500) { // Flash every 500ms
      alertLedState = !alertLedState;
      digitalWrite(ALERT_LED_PIN, alertLedState);
      lastAlertToggle = millis();
    }
  } else {
    digitalWrite(ALERT_LED_PIN, LOW);
    alertLedState = false;
  }
  
  // Status LED shows WiFi connection
  digitalWrite(STATUS_LED_PIN, wifiConnected ? HIGH : LOW);
  
  // Buzzer for critical alerts (short beep every 5 seconds when alert is active)
  static unsigned long lastBuzzerBeep = 0;
  if (alertActive && currentPercentage <= TOP_CRITICAL_LEVEL) {
    if (millis() - lastBuzzerBeep >= 5000) {
      digitalWrite(BUZZER_PIN, HIGH);
      delay(200);
      digitalWrite(BUZZER_PIN, LOW);
      lastBuzzerBeep = millis();
    }
  }
}

void reportSystemStatus() {
  if (!wifiConnected || !backendAvailable) {
    return; // Can't report without connectivity
  }
  
  // Reset watchdog before HTTP operation
  esp_task_wdt_reset();
  
  HTTPClient http;
  String url = String("http://") + BACKEND_HOST + ":" + BACKEND_PORT + "/api/esp32/status";
  
  if (http.begin(url)) {
    http.addHeader("Content-Type", "application/json");
    http.addHeader("x-device-id", DEVICE_ID);
    http.addHeader("x-api-key", DEVICE_API_KEY);
    http.setTimeout(5000);
    
    // Create status JSON
    DynamicJsonDocument doc(2048); // Increased size for sensor data
    doc["device_id"] = DEVICE_ID;
    doc["timestamp"] = millis();
    doc["water_level_cm"] = currentLevel;
    doc["water_percentage"] = currentPercentage;
    doc["water_volume_l"] = currentVolume;
    doc["wifi_connected"] = wifiConnected;
    doc["backend_available"] = backendAvailable;
    doc["sump_esp32_available"] = sumpEsp32Available;
    doc["alert_active"] = alertActive;
    doc["emergency_stop_active"] = emergencyStopActive;
    doc["system_healthy"] = systemHealthy;
    doc["uptime_seconds"] = (millis() - bootTime) / 1000;
    doc["free_heap"] = ESP.getFreeHeap();
    
    // Add individual sensor data
    JsonObject sensorsObj = doc.createNestedObject("sensors");
    sensorsObj["ultrasonic_level"] = ultrasonicLevel;
    sensorsObj["ultrasonic_percentage"] = ultrasonicPercentage;
    sensorsObj["ultrasonic_valid"] = ultrasonicValid;
    sensorsObj["ultrasonic_reliability"] = ultrasonicSensorReliability;
    sensorsObj["fused_level"] = fusedLevel;
    sensorsObj["fused_percentage"] = fusedPercentage;
    sensorsObj["sensor_reliability"] = sensorReliability;
    
    // Add high-sensitivity analog sensor data
    JsonObject analogSensors = sensorsObj.createNestedObject("analog_sensors");
    for (int i = 0; i < NUM_HIGH_SENSITIVITY_SENSORS; i++) {
      JsonObject sensorData = analogSensors.createNestedObject(String("sensor") + (i + 1));
      sensorData["name"] = sensors[i].name;
      sensorData["raw_value"] = sensors[i].rawValue;
      sensorData["percentage"] = sensors[i].percentage;
      sensorData["filtered_value"] = sensors[i].filteredValue;
      sensorData["is_connected"] = sensors[i].isConnected;
      sensorData["last_read_time"] = sensors[i].lastReadTime;
    }
    
    // Add motor control information
    JsonObject motorControl = doc.createNestedObject("motor_control");
    motorControl["last_command"] = lastMotorCommand;
    motorControl["command_time"] = lastMotorCommandTime;
    motorControl["command_sent"] = motorCommandSent;
    motorControl["control_percentage"] = currentPercentage; // The percentage used for control decisions
    
    String jsonString;
    serializeJson(doc, jsonString);
    
    int httpCode = http.POST(jsonString);
    if (httpCode == 200) {
      Serial.println("✅ System status reported successfully");
    } else {
      Serial.printf("❌ Failed to report system status (HTTP %d)\n", httpCode);
    }
    http.end();
  }
  
  // Reset watchdog after HTTP operation
  esp_task_wdt_reset();
}

void checkDailyRestart() {
  struct tm timeinfo;
  if (!getLocalTime(&timeinfo)) return; // No time sync yet
  
  static bool restartDoneToday = false;
  
  // Check if it's 2:00 AM and we haven't restarted today
  if (timeinfo.tm_hour == DAILY_RESTART_HOUR && timeinfo.tm_min == 0 && timeinfo.tm_sec < 10 && !restartDoneToday) {
    restartDoneToday = true;
    Serial.println("\n🌙 SCHEDULED DAILY RESTART (2:00 AM)");
    delay(2000);
    Serial.println("🔄 DAILY RESTART INITIATED");
    ESP.restart();
  }
  
  // Reset flag after 2:00 AM window (next day)
  if (timeinfo.tm_hour != DAILY_RESTART_HOUR) {
    restartDoneToday = false;
  }
}

void handleEmergencyConditions() {
  // Check for system panic conditions
  if (errorCount > 50) { // Too many sensor errors
    if (!systemInPanic) {
      systemInPanic = true;
      Serial.println("🚨 SYSTEM PANIC: Too many sensor errors");
      alertActive = true;
    }
  }
  
  // Check for critical water levels
  if (currentPercentage <= TOP_CRITICAL_LEVEL) {
    if (!systemInPanic) {
      systemInPanic = true;
      Serial.println("🚨 SYSTEM PANIC: Critical water level");
      alertActive = true;
    }
  }
  
  // Check for communication failures
  static unsigned long lastCommCheck = 0;
  if (millis() - lastCommCheck >= 300000) { // Check every 5 minutes
    lastCommCheck = millis();
    if (!wifiConnected || !backendAvailable) {
      if (!systemInPanic) {
        systemInPanic = true;
        Serial.println("🚨 SYSTEM PANIC: Communication failure");
        alertActive = true;
      }
    }
  }
  
  // Update system health status
  systemHealthy = !systemInPanic && !emergencyStopActive && wifiConnected && backendAvailable;
  
  // Auto-clear panic if conditions improve
  if (systemInPanic && systemHealthy && currentPercentage > TOP_LOW_LEVEL && errorCount < 10) {
    systemInPanic = false;
    Serial.println("✅ System panic cleared - conditions normalized");
  }
}

void handleRoot() {
  String html = "<html><head><title>Top Tank Monitor</title></head><body>";
  html += "<h1>AquaGuard Top Tank Monitor</h1>";
  html += "<p><strong>Device ID:</strong> " + String(DEVICE_ID) + "</p>";
  html += "<p><strong>Water Level:</strong> " + String(currentPercentage, 1) + "% (" + String(currentLevel, 1) + " cm)</p>";
  html += "<p><strong>Volume:</strong> " + String(currentVolume, 1) + " L</p>";
  html += "<p><strong>WiFi:</strong> " + String(wifiConnected ? "Connected" : "Disconnected") + "</p>";
  html += "<p><strong>Backend:</strong> " + String(backendAvailable ? "Available" : "Unavailable") + "</p>";
  html += "<p><strong>Sump ESP32:</strong> " + String(sumpEsp32Available ? "Available" : "Unavailable") + "</p>";
  html += "<p><strong>Alert:</strong> " + String(alertActive ? "ACTIVE" : "Normal") + "</p>";
  html += "<p><strong>Emergency Stop:</strong> " + String(emergencyStopActive ? "ACTIVE" : "Normal") + "</p>";
  html += "<p><strong>Uptime:</strong> " + String((millis() - bootTime) / 1000) + " seconds</p>";
  html += "<p><a href='/status'>JSON Status</a></p>";
  html += "</body></html>";

  server.send(200, "text/html", html);
}

void handleOTAStatus() {
  String json = "{";
  json += "\"ota_enabled\": true,";
  json += "\"ota_hostname\": \"top-tank-ota\",";
  json += "\"ota_port\": 3232,";
  json += "\"ota_password_protected\": true,";
  json += "\"ota_password\": \"aquaguard2024\",";
  json += "\"ota_instructions\": \"Use Arduino IDE -> Tools -> Port -> Network ports to find and upload\",";
  json += "\"device_ip\": \"" + WiFi.localIP().toString() + "\",";
  json += "\"wifi_ssid\": \"" + String(WIFI_SSID) + "\"";
  json += "}";

  server.send(200, "application/json", json);
}

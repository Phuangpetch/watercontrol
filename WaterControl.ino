/****************************************************
 * ESP8266 Auto Plant Watering + Telegram Notify
 * - Soil moisture sensor on A0 (analog)
 * - L298N drives 5V pump: ENA=D5, IN1=D6, IN2=D7
 * - Switch (Auto Enable) on D1, active-LOW with INPUT_PULLUP
 * - Sends Telegram message when pump turns ON or OFF
 * - Message includes current soil moisture percentage
 ****************************************************/

#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <WiFiClientSecure.h>

// ----------- WIFI CONFIG -----------
const char* WIFI_SSID = "YOUR_WIFI_SSID";
const char* WIFI_PASS = "YOUR_WIFI_PASSWORD";

// ----------- TELEGRAM CONFIG -----------
const char* TELEGRAM_HOST = "api.telegram.org";
String BOT_TOKEN = "YOUR_BOT_TOKEN";   // e.g. "123456789:ABCDEF......"
String CHAT_ID  = "YOUR_CHAT_ID";      // e.g. "123456789" or "-123456789" for group

// ----------- PIN CONFIG -----------
const int MOISTURE_PIN = A0;  // Analog input for soil moisture

// L298N (Channel A) -> Pump
const int PUMP_EN_PIN  = D5;  // ENA
const int PUMP_IN1_PIN = D6;  // IN1
const int PUMP_IN2_PIN = D7;  // IN2

// Auto enable switch (active-LOW)
const int SWITCH_PIN   = D1;  // one side to D1, other side to GND

// ----------- MOISTURE CALIBRATION -----------
// You must measure these values from Serial Monitor:
// - SENSOR_AIR: reading when sensor is in dry air / very dry soil
// - SENSOR_WATER: reading when sensor is in water / very wet soil
// Then adjust them below.
const int SENSOR_AIR   = 800;  // example, dry
const int SENSOR_WATER = 300;  // example, wet

// Moisture thresholds (%)
const int DRY_THRESHOLD  = 40; // below this -> start watering
const int WET_THRESHOLD  = 60; // above this -> stop watering

// ----------- TIMING -----------
const unsigned long SAMPLE_INTERVAL_MS = 5000; // measure every 5 seconds

unsigned long lastSampleTime = 0;

// ----------- STATE VARIABLES -----------
bool pumpOn = false;
bool lastPumpOn = false;

// ----------- FUNCTION PROTOTYPES -----------
int   readMoisturePercent();
void  setPump(bool on);
bool  sendTelegram(const String &msg);
String urlEncode(const String &value);
void  ensureWiFiConnected();

void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println();
  Serial.println("=== ESP8266 Auto Watering with Telegram ===");

  // Pin modes
  pinMode(MOISTURE_PIN, INPUT);
  pinMode(PUMP_EN_PIN, OUTPUT);
  pinMode(PUMP_IN1_PIN, OUTPUT);
  pinMode(PUMP_IN2_PIN, OUTPUT);

  pinMode(SWITCH_PIN, INPUT_PULLUP); // active-LOW

  // Ensure pump is off at start
  setPump(false);

  // Connect WiFi
  Serial.print("Connecting to WiFi: ");
  Serial.println(WIFI_SSID);
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);

  unsigned long startAttempt = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - startAttempt < 20000) {
    delay(500);
    Serial.print(".");
  }
  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("WiFi connected, IP: ");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println("WiFi connect failed. Will retry in loop.");
  }
}

void loop() {
  // Make sure WiFi is connected
  ensureWiFiConnected();

  unsigned long now = millis();
  if (now - lastSampleTime >= SAMPLE_INTERVAL_MS) {
    lastSampleTime = now;

    // Read moisture percent
    int moisturePercent = readMoisturePercent();

    // Read switch
    bool autoEnable = (digitalRead(SWITCH_PIN) == LOW); // active-LOW

    Serial.println("---- Sample ----");
    Serial.print("AutoEnable (switch) : ");
    Serial.println(autoEnable ? "ON" : "OFF");
    Serial.print("Moisture (%)       : ");
    Serial.println(moisturePercent);
    Serial.print("Pump state         : ");
    Serial.println(pumpOn ? "ON" : "OFF");

    // Control logic
    if (!autoEnable) {
      // Auto mode disabled -> force pump OFF
      pumpOn = false;
    } else {
      // Auto mode enabled
      if (!pumpOn && moisturePercent >= 0 && moisturePercent < DRY_THRESHOLD) {
        // Soil is dry -> turn pump ON
        pumpOn = true;
      } else if (pumpOn && moisturePercent > 0 && moisturePercent > WET_THRESHOLD) {
        // Soil is wet enough -> turn pump OFF
        pumpOn = false;
      }
    }

    // Apply pump state to hardware
    setPump(pumpOn);

    // If state changed, send Telegram notification
    if (pumpOn != lastPumpOn) {
      String statusText = pumpOn ? "PUMP ON" : "PUMP OFF";
      String msg = "AutoWater Status: " + statusText + "%0A";
      msg += "Moisture: " + String(moisturePercent) + "%25%0A"; // %25 is '%' in URL
      msg += "Auto mode: " + String(autoEnable ? "ENABLED" : "DISABLED");

      // But we already add %0A manually, so don't double-encode here
      // We'll wrap only whole message in urlEncode() inside sendTelegram
      Serial.println("Pump state changed -> Sending Telegram...");
      bool ok = sendTelegram(msg);
      Serial.print("Telegram send result: ");
      Serial.println(ok ? "OK" : "FAILED");
    }

    lastPumpOn = pumpOn;
  }
}

/****************************************************
 * Read moisture sensor and convert to 0-100%
 ****************************************************/
int readMoisturePercent() {
  int raw = analogRead(MOISTURE_PIN);

  Serial.print("Raw moisture ADC    : ");
  Serial.println(raw);

  if (raw <= 0 || raw >= 1024) {
    // invalid reading
    return -1;
  }

  // Clamp raw value between SENSOR_WATER and SENSOR_AIR
  if (raw < SENSOR_WATER) raw = SENSOR_WATER;
  if (raw > SENSOR_AIR)   raw = SENSOR_AIR;

  // Map to 0-100% where:
  // SENSOR_AIR   -> 0% (very dry)
  // SENSOR_WATER -> 100% (very wet)
  int percent = map(raw, SENSOR_WATER, SENSOR_AIR, 100, 0);

  if (percent < 0)   percent = 0;
  if (percent > 100) percent = 100;

  return percent;
}

/****************************************************
 * Control pump through L298N
 ****************************************************/
void setPump(bool on) {
  if (on) {
    // Set direction (only one direction needed)
    digitalWrite(PUMP_IN1_PIN, HIGH);
    digitalWrite(PUMP_IN2_PIN, LOW);
    // Enable output (full speed)
    digitalWrite(PUMP_EN_PIN, HIGH);
  } else {
    // Disable pump
    digitalWrite(PUMP_EN_PIN, LOW);
    digitalWrite(PUMP_IN1_PIN, LOW);
    digitalWrite(PUMP_IN2_PIN, LOW);
  }
}

/****************************************************
 * Ensure WiFi connection
 ****************************************************/
void ensureWiFiConnected() {
  if (WiFi.status() == WL_CONNECTED) return;

  Serial.println("WiFi not connected. Reconnecting...");
  WiFi.disconnect();
  WiFi.begin(WIFI_SSID, WIFI_PASS);

  unsigned long startAttempt = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - startAttempt < 15000) {
    delay(500);
    Serial.print(".");
  }
  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("WiFi reconnected, IP: ");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println("WiFi reconnect failed.");
  }
}

/****************************************************
 * Send Telegram message using HTTPS
 ****************************************************/
bool sendTelegram(const String &msgRaw) {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("Cannot send Telegram: WiFi not connected.");
    return false;
  }

  WiFiClientSecure client;
  client.setInsecure(); // Not for production, but OK for testing

  Serial.print("Connecting to Telegram server...");
  if (!client.connect(TELEGRAM_HOST, 443)) {
    Serial.println(" connection failed.");
    return false;
  }
  Serial.println(" connected.");

  // URL-encode entire message
  String encodedText = urlEncode(msgRaw);

  String url = "/bot" + BOT_TOKEN + "/sendMessage?chat_id=" + CHAT_ID + "&text=" + encodedText;

  Serial.print("Requesting URL: ");
  Serial.println(url);

  // Build HTTP GET request
  client.print(String("GET ") + url + " HTTP/1.1\r\n" +
               "Host: " + TELEGRAM_HOST + "\r\n" +
               "Connection: close\r\n\r\n");

  // Wait for response (simple)
  unsigned long timeout = millis();
  while (client.available() == 0) {
    if (millis() - timeout > 5000) {
      Serial.println(">>> Client Timeout !");
      client.stop();
      return false;
    }
  }

  // Read a bit of response for debug
  while (client.available()) {
    String line = client.readStringUntil('\n');
    Serial.println(line);
  }

  client.stop();
  return true;
}

/****************************************************
 * Simple URL encoder (for text parameter)
 ****************************************************/
String urlEncode(const String &value) {
  String encoded = "";
  char c;
  char bufHex[4];

  for (int i = 0; i < value.length(); i++) {
    c = value.charAt(i);
    if (c == ' ') {
      encoded += "%20";
    } else if (c == '\n') {
      encoded += "%0A";
    } else if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
      encoded += c;
    } else {
      sprintf(bufHex, "%%%02X", (unsigned char)c);
      encoded += bufHex;
    }
  }
  return encoded;
}

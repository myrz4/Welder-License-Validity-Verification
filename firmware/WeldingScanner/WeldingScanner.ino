#include <Arduino.h>
#include <Adafruit_PN532.h>
#include <TFT_eSPI.h>
#include <ArduinoJson.h>
#include "config.h"

#ifndef SCANNER_OFFLINE
#define SCANNER_OFFLINE 0
#endif

#if !SCANNER_OFFLINE
#include <Wire.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <WiFiManager.h>
#include <time.h>
#include "logo.h"

TFT_eSPI tft;
Adafruit_PN532 nfc(PN532_IRQ, PN532_RESET, &Wire);
bool readerReady = false;
bool timeConfigured = false;
bool timeValid = false;
unsigned long retryWifiAt = 0;
unsigned long retryReaderAt = 0;
unsigned long checkReaderAt = 0;
unsigned long screenUntil = 0;
unsigned long lastCardAt = 0;
unsigned long lastActivityAt = 0;
String previousUid;
bool previousReady = false;

class BoundedResponse : public Stream {
public:
  String body;
  bool overflow = false;
  int available() override { return 0; }
  int read() override { return -1; }
  int peek() override { return -1; }
  void flush() override {}
  size_t write(uint8_t byte) override { return write(&byte, 1); }
  size_t write(const uint8_t *buffer, size_t size) override {
    if (size > 4096 - body.length()) {
      overflow = true;
      return 0;
    }
    if (!body.concat(reinterpret_cast<const char *>(buffer), size)) {
      overflow = true;
      return 0;
    }
    return size;
  }
};

bool due(unsigned long now, unsigned long deadline) {
  return static_cast<long>(now - deadline) >= 0;
}

void drawLogo(const uint16_t *palette, const uint8_t *data, int w, int h, int x, int y) {
  uint16_t line[LOGO_INTRO_W];
  tft.setSwapBytes(true);
  for (int row = 0; row < h; row++) {
    for (int col = 0; col < w; col += 2) {
      uint8_t pair = pgm_read_byte(&data[(row * w + col) / 2]);
      line[col] = pgm_read_word(&palette[pair >> 4]);
      line[col + 1] = pgm_read_word(&palette[pair & 15]);
    }
    tft.pushImage(x, y + row, w, 1, line);
  }
}

void headerBar() {
  const int barHeight = LOGO_HEADER_H + 14;
  tft.fillRect(0, 0, tft.width(), barHeight, TFT_WHITE);
  drawLogo(LOGO_HEADER_PALETTE, LOGO_HEADER_DATA, LOGO_HEADER_W, LOGO_HEADER_H,
           (tft.width() - LOGO_HEADER_W) / 2, 7);
  tft.fillRect(0, barHeight, tft.width(), 3, 0x510C); // brand purple accent
}

void introScreen() {
  tft.fillScreen(TFT_WHITE);
  drawLogo(LOGO_INTRO_PALETTE, LOGO_INTRO_DATA, LOGO_INTRO_W, LOGO_INTRO_H,
           (tft.width() - LOGO_INTRO_W) / 2, 80);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(0x510C, TFT_WHITE);
  tft.drawCentreString("WELDING LICENSE CHECKER", tft.width() / 2, 160, 2);
}

void screen(const String &heading, const String &line1 = "", const String &line2 = "",
            uint16_t color = TFT_WHITE) {
  tft.fillScreen(TFT_BLACK);
  headerBar();
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(color, TFT_BLACK);
  tft.drawCentreString(heading, tft.width() / 2, 72, 2);
  tft.drawCentreString(line1, tft.width() / 2, 115, 2);
  tft.drawCentreString(line2, tft.width() / 2, 150, 2);
  tft.setTextColor(TFT_YELLOW, TFT_BLACK);
  tft.drawCentreString("VERIFY ID WITH QC", tft.width() / 2, 205, 2);
}

void timedScreen(const String &heading, const String &line1, const String &line2,
                 uint16_t color, unsigned long duration = 8000) {
  screen(heading, line1, line2, color);
  screenUntil = millis() + duration;
}

void readyScreen() {
  if (!readerReady) screen("READER ERROR", "CHECK PN532", "", TFT_RED);
  else if (WiFi.status() != WL_CONNECTED) screen("WIFI DISCONNECTED", "RECONNECTING", "", TFT_RED);
  else if (!timeValid) screen("TIME SYNC ERROR", "CHECK NETWORK", "", TFT_RED);
  else screen("WELDING LICENSE CHECKER", "SCAN CARD", "", TFT_WHITE);
}

// The PN532 rejects new commands until the reply to the previous one is read.
void drainReaderReply() {
  for (uint8_t attempt = 0; attempt < 40; attempt++) {
    if (Wire.requestFrom(static_cast<uint8_t>(PN532_I2C_ADDRESS), static_cast<uint8_t>(1)) == 1 &&
        Wire.read() == 0x01) {
      Wire.requestFrom(static_cast<uint8_t>(PN532_I2C_ADDRESS), static_cast<uint8_t>(10));
      while (Wire.available()) Wire.read();
      return;
    }
    delay(5);
  }
}

bool startReader() {
  if (!nfc.begin() || nfc.getFirmwareVersion() == 0 || !nfc.SAMConfig() ||
      !nfc.setPassiveActivationRetries(0x01)) {
    return false;
  }
  drainReaderReply();
  return true;
}

void configureWifi() {
  screen("WIFI SETUP", "CONNECT TO SCANNER AP", "TIMEOUT 3 MIN");
  WiFiManager manager;
  manager.setDebugOutput(false);
  manager.setConfigPortalTimeout(180);
  String ssid = "WeldScanner-" + String(static_cast<uint32_t>(ESP.getEfuseMac()), HEX);
  if (!manager.startConfigPortal(ssid.c_str(), PORTAL_PASSWORD))
    timedScreen("WIFI DISCONNECTED", "SETUP FAILED", "RESTART TO RETRY", TFT_RED, 3000);
}

bool clockReady() {
  time_t now;
  time(&now);
  return now >= 1735689600; // 2025-01-01; TLS validates the actual certificate dates.
}

String cardUid(const uint8_t *uid, uint8_t length) {
  String result;
  const char hex[] = "0123456789ABCDEF";
  for (uint8_t i = 0; i < length; ++i) {
    result += hex[uid[i] >> 4];
    result += hex[uid[i] & 15];
  }
  return result;
}

void queryCard(const String &uid) {
  if (WiFi.status() != WL_CONNECTED) {
    timedScreen("WIFI DISCONNECTED", "NO VERIFICATION", "", TFT_RED);
    return;
  }
  if (!timeValid) {
    timedScreen("TIME SYNC ERROR", "NO VERIFICATION", "", TFT_RED);
    return;
  }

  WiFiClientSecure client;
  client.setCACert(API_ROOT_CA);
  client.setTimeout(15);
  HTTPClient http;
  http.setTimeout(15000);
  http.setConnectTimeout(15000);
  http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
  String url = String(API_BASE_URL) + "/api/card/" + uid;
  if (!http.begin(client, url)) {
    timedScreen("SERVER ERROR", "NO VERIFICATION", "", TFT_RED);
    return;
  }
  http.addHeader("X-API-Key", API_KEY);
  int code = http.GET();
  if (code != 200) {
    http.end();
    if (code == 404) timedScreen("CARD NOT REGISTERED", "CONTACT QC", "", TFT_RED);
    else if (code == 503) timedScreen("DATABASE ERROR", "CONTACT QC", "", TFT_RED);
    else timedScreen("SERVER ERROR", "NO VERIFICATION", "", TFT_RED);
    return;
  }
  int responseLength = http.getSize();
  if (responseLength > 4096) {
    http.end();
    timedScreen("SERVER ERROR", "INVALID RESPONSE", "", TFT_RED);
    return;
  }
  BoundedResponse response;
  int received = http.writeToStream(&response);
  http.end();
  if (received < 0 || response.overflow ||
      (responseLength >= 0 && static_cast<int>(response.body.length()) != responseLength)) {
    timedScreen("SERVER ERROR", "INCOMPLETE RESPONSE", "", TFT_RED);
    return;
  }
  StaticJsonDocument<2048> doc;
  DeserializationError error = deserializeJson(doc, response.body);
  if (error || !doc["welderName"].is<const char *>() ||
      !doc["certificateExpiryDate"].is<const char *>() || !doc["status"].is<const char *>() ||
      !doc["daysUntilExpiry"].is<int>()) {
    timedScreen("SERVER ERROR", "INVALID RESPONSE", "", TFT_RED);
    return;
  }
  String name = doc["welderName"].as<String>();
  String expiry = doc["certificateExpiryDate"].as<String>();
  String status = doc["status"].as<String>();
  int days = doc["daysUntilExpiry"].as<int>();
  if (name.length() == 0 || name.length() > 80 || expiry.length() != 10) {
    timedScreen("SERVER ERROR", "INVALID RESPONSE", "", TFT_RED);
    return;
  }
  // Built-in TFT font has a limited character set and screen width.
  if (name.length() > 24) name = name.substring(0, 21) + "...";
  if (status == "VALID" && days > 90)
    timedScreen(name, "VALID", "EXP: " + expiry, TFT_GREEN);
  else if (status == "EXPIRING_SOON" && days >= 0 && days <= 90)
    timedScreen(name, "EXPIRING SOON", String(days) + " DAYS LEFT", TFT_YELLOW);
  else if (status == "INVALID_CONTINUITY" && days >= 0)
    timedScreen(name, "INVALID CONTINUITY", "NO WELD >183 DAYS", TFT_RED);
  else if (status == "EXPIRED" && days < 0)
    timedScreen(name, "EXPIRED", expiry, TFT_RED);
  else timedScreen("SERVER ERROR", "INVALID RESPONSE", "", TFT_RED);
}

void setup() {
  Serial.begin(115200);
  tft.init();
  tft.setRotation(1);
  introScreen();
  delay(2500);
  screen("STARTING", "PRESS BOOT NOW FOR", "WIFI SETUP");
  pinMode(CONFIG_BUTTON, INPUT_PULLUP);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  if (String(API_BASE_URL).indexOf("https://") != 0 ||
      String(API_KEY).length() < 32 || String(API_KEY).indexOf("REPLACE_") >= 0 ||
      String(PORTAL_PASSWORD).length() < 8 || String(PORTAL_PASSWORD).length() > 63 ||
      String(PORTAL_PASSWORD).indexOf("REPLACE_") >= 0 ||
      String(API_ROOT_CA).indexOf("REPLACE_") >= 0) {
    screen("CONFIGURATION ERROR", "CHECK CONFIG.H", "", TFT_RED);
    while (true) delay(1000);
  }
  if (WiFi.SSID().length() == 0) {
    configureWifi();
  } else {
    // GPIO0 low at reset enters the ROM bootloader, so BOOT is pressed after the screen appears.
    for (unsigned long start = millis(); millis() - start < 4000;) {
      if (digitalRead(CONFIG_BUTTON) == LOW) {
        configureWifi();
        break;
      }
      delay(20);
    }
  }
  if (WiFi.status() != WL_CONNECTED) WiFi.begin();
  Wire.begin(PN532_SDA, PN532_SCL);
  Wire.setClock(100000);
  readerReady = startReader();
  retryReaderAt = millis() + 10000;
  checkReaderAt = millis() + 30000;
  lastActivityAt = millis();
  readyScreen();
}

void loop() {
  unsigned long now = millis();
  if (WiFi.status() != WL_CONNECTED) {
    timeValid = false;
    timeConfigured = false;
    if (due(now, retryWifiAt)) {
      WiFi.reconnect();
      retryWifiAt = now + 15000;
    }
  } else {
    if (!timeConfigured) {
      configTime(0, 0, "pool.ntp.org", "time.google.com");
      timeConfigured = true;
    }
    timeValid = clockReady();
  }
  if (!readerReady && due(now, retryReaderAt)) {
    readerReady = startReader();
    retryReaderAt = millis() + 10000;
  }
  if (screenUntil && !due(millis(), screenUntil)) {
    delay(50);
    return;
  }
  if (screenUntil) {
    screenUntil = 0;
    readyScreen();
  }
  bool ready = readerReady && WiFi.status() == WL_CONNECTED && timeValid;
  if (ready != previousReady) {
    previousReady = ready;
    readyScreen();
  }
  if (!readerReady || WiFi.status() != WL_CONNECTED || !timeValid) {
    readyScreen();
    delay(500);
    return;
  }
  if (due(now, checkReaderAt)) {
    readerReady = nfc.getFirmwareVersion() != 0;
    checkReaderAt = millis() + 30000;
    if (!readerReady) {
      readyScreen();
      return;
    }
  }
  // The library copies the reported length before returning it; allocate for any byte length.
  uint8_t uid[255] = {};
  uint8_t uidLength = 0;
  if (nfc.readPassiveTargetID(PN532_MIFARE_ISO14443A, uid, &uidLength, 250)) {
    if (uidLength != 4 && uidLength != 7) {
      tone(BUZZER_PIN, 2000, 100);
      timedScreen("UNSUPPORTED CARD", "CONTACT QC", "", TFT_RED);
      return;
    }
    String currentUid = cardUid(uid, uidLength);
    lastCardAt = millis();
    lastActivityAt = millis();
    if (currentUid != previousUid) {
      previousUid = currentUid;
      tone(BUZZER_PIN, 2000, 100);
      screen("CHECKING", "PLEASE WAIT", "", TFT_WHITE);
      queryCard(currentUid);
    }
  } else {
    if (!previousUid.isEmpty() && millis() - lastCardAt >= 2000) previousUid = "";
    if (millis() - lastActivityAt >= 30000) {
      timedScreen("NO CARD DETECTED", "SCAN CARD", "", TFT_WHITE, 2000);
      lastActivityAt = millis();
    }
  }
}
#endif
#include <Arduino.h>
#include "config.h"

#ifndef SCANNER_OFFLINE
#define SCANNER_OFFLINE 0
#endif

#if SCANNER_OFFLINE
#include <ArduinoJson.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WebServer.h>
#include <SD.h>
#include <SPI.h>
#include <algorithm>
#include <Wire.h>
#include <Adafruit_PN532.h>
#include <TFT_eSPI.h>
#include <XPT2046_Touchscreen.h>
#include <set>
#include <vector>
#include "OfflineCsv.h"
#include "OfflineData.h"
#include "OfflineNfc.h"
#include "Logo.h"

#ifndef OFFLINE_ADMIN_PIN
#define OFFLINE_ADMIN_PIN ""
#endif
#ifndef OFFLINE_AP_PASSWORD
#define OFFLINE_AP_PASSWORD ""
#endif
#ifndef OFFLINE_FORMAT_IF_UNMOUNTABLE
#define OFFLINE_FORMAT_IF_UNMOUNTABLE 0
#endif
#ifndef TOUCH_CS_PIN
#define TOUCH_CS_PIN 16
#endif
#ifndef OFFLINE_SD_IMPORT
#define OFFLINE_SD_IMPORT 0
#endif
#ifndef OFFLINE_SD_CS_PIN
#define OFFLINE_SD_CS_PIN 10
#endif

namespace {
constexpr size_t MAX_CSV_BYTES = 1024 * 1024;
constexpr size_t MAX_MAPPING_BYTES = 65536;
constexpr size_t MAX_MAPPINGS = 512;
constexpr char CSV_PATH[] = "/snapshot.csv";
constexpr char CSV_TEMP[] = "/snapshot.tmp";
constexpr char MAP_PATH[] = "/mappings.json";
constexpr char MAP_TEMP[] = "/mappings.tmp";

#if OFFLINE_SD_IMPORT && defined(TFT_CS)
// The SD card shares the display's SPI bus; its chip select must be unique.
static_assert(TFT_CS != OFFLINE_SD_CS_PIN && TOUCH_CS_PIN != OFFLINE_SD_CS_PIN,
              "SD chip select conflicts with the display or touch chip select");
#endif

TFT_eSPI display;
XPT2046_Touchscreen touch(TOUCH_CS_PIN);
Adafruit_PN532 reader(PN532_IRQ, PN532_RESET, &Wire);
WebServer web(80);
bool readerReady = false;
bool storageReady = false;
bool portalActive = false;
unsigned long portalStarted = 0;
bool adminSession = false;
unsigned long adminLastActivity = 0;
String portalToken;
String portalSsid;
unsigned int pinFailures = 0;
unsigned long pinBlockedUntil = 0;

using OfflineData::SnapshotCheck;
using OfflineData::checkRecord;
using OfflineData::SearchContext;
using OfflineData::LicenseContext;
using OfflineData::upperAscii;
using OfflineData::collectNames;
using OfflineData::collectLicenses;

int fileByte(void *context) {
  File &file = *static_cast<File *>(context);
  if (file.position() >= file.size()) return -1;
  int c = file.read();
  return c < 0 ? -2 : c;
}

bool validSnapshot(const char *path, String &error, size_t *unusable = nullptr) {
  File file = LittleFS.open(path, FILE_READ);
  if (!file || file.size() == 0 || file.size() > MAX_CSV_BYTES) {
    error = "Cannot read CSV or size exceeds limit";
    return false;
  }
  SnapshotCheck check;
  OfflineCsv::Reader csv(fileByte, &file);
  OfflineCsv::Result result = csv.parse(checkRecord, &check);
  file.close();
  if (result != OfflineCsv::Result::Ok || check.current == 0) {
    error = "Invalid CSV, fields, status, duplicate ID or record limit";
    return false;
  }
  if (check.unnamed)
    Serial.printf("CSV contains %u current records with missing or unsupported names.\n",
                  static_cast<unsigned>(check.unnamed));
  if (unusable) *unusable = check.unnamed;
  return true;
}

bool validMappings(JsonDocument &document) {
  if (document.overflowed() || !document.is<JsonArray>()) return false;
  JsonArray entries = document.as<JsonArray>();
  if (entries.size() > MAX_MAPPINGS) return false;
  OfflineData::MappingIndex index;
  for (JsonVariant entry : entries) {
    if (!entry.is<JsonObject>() || !entry["uid"].is<const char *>() ||
        !entry["name"].is<const char *>()) return false;
    const char *uid = entry["uid"].as<const char *>();
    const char *name = entry["name"].as<const char *>();
    if (!uid || !name || !index.add(uid, name)) return false;
  }
  return true;
}

bool readMappings(const char *path, JsonDocument &document, bool missingIsEmpty) {
  if (!LittleFS.exists(path)) {
    if (!missingIsEmpty) return false;
    document.to<JsonArray>();
    return true;
  }
  File file = LittleFS.open(path, FILE_READ);
  if (!file || file.size() == 0 || file.size() > MAX_MAPPING_BYTES) return false;
  DeserializationError error = deserializeJson(document, file);
  while (!error && file.available()) {
    int c = file.read();
    if (c != ' ' && c != '\n' && c != '\r' && c != '\t') {
      file.close();
      return false;
    }
  }
  file.close();
  return !error && validMappings(document);
}

bool saveMappings(JsonDocument &document) {
  if (!validMappings(document)) return false;
  String bytes;
  if (!bytes.reserve(measureJson(document) + 1) ||
      serializeJson(document, bytes) != measureJson(document) ||
      bytes.length() > MAX_MAPPING_BYTES) return false;
  File file = LittleFS.open(MAP_TEMP, FILE_WRITE);
  if (!file) return false;
  size_t written = file.write(reinterpret_cast<const uint8_t *>(bytes.c_str()), bytes.length());
  file.close();
  if (written != bytes.length()) return false;
  File verify = LittleFS.open(MAP_TEMP, FILE_READ);
  if (!verify || verify.size() != bytes.length()) return false;
  for (size_t i = 0; i < bytes.length(); ++i)
    if (verify.read() != static_cast<unsigned char>(bytes[i])) return false;
  verify.close();
  return LittleFS.rename(MAP_TEMP, MAP_PATH);
}

bool findCard(const String &uid, String &name, bool &found) {
  DynamicJsonDocument document(65536);
  if (!readMappings(MAP_PATH, document, true)) return false;
  found = false;
  for (JsonVariant entry : document.as<JsonArray>()) {
    if (uid == entry["uid"].as<const char *>()) {
      name = entry["name"].as<const char *>();
      found = true;
      break;
    }
  }
  return true;
}

bool findName(const String &name, String &uid, bool &found) {
  DynamicJsonDocument document(65536);
  if (!readMappings(MAP_PATH, document, true)) return false;
  found = false;
  for (JsonVariant entry : document.as<JsonArray>()) {
    if (name == entry["name"].as<const char *>()) {
      uid = entry["uid"].as<const char *>();
      found = true;
      break;
    }
  }
  return true;
}

bool registerCard(const String &uid, const String &name, String &error) {
  DynamicJsonDocument document(65536);
  if (!readMappings(MAP_PATH, document, true)) {
    error = "MAPPING DATA ERROR";
    return false;
  }
  JsonArray entries = document.as<JsonArray>();
  for (JsonVariant entry : entries) {
    if (uid == entry["uid"].as<const char *>() || name == entry["name"].as<const char *>()) {
      error = "CARD OR NAME IN USE";
      return false;
    }
  }
  if (entries.size() >= MAX_MAPPINGS) {
    error = "MAPPING STORE FULL";
    return false;
  }
  JsonObject entry = entries.createNestedObject();
  entry["uid"] = uid;
  entry["name"] = name;
  if (!saveMappings(document)) {
    error = "SAVE FAILED";
    return false;
  }
  return true;
}

bool removeCard(const String &uid) {
  DynamicJsonDocument document(65536);
  if (!readMappings(MAP_PATH, document, false)) return false;
  JsonArray entries = document.as<JsonArray>();
  for (size_t i = 0; i < entries.size(); ++i) {
    if (uid == entries[i]["uid"].as<const char *>()) {
      entries.remove(i);
      return saveMappings(document);
    }
  }
  return false;
}

struct Calibration {
  int32_t left, right, top, bottom;
  uint8_t xAxis;
};
Calibration calibration = {};

bool validCalibration(const Calibration &c) {
  return c.xAxis <= 1 &&
         c.left >= 0 && c.left <= 4095 && c.right >= 0 && c.right <= 4095 &&
         c.top >= 0 && c.top <= 4095 && c.bottom >= 0 && c.bottom <= 4095 &&
         abs(c.right - c.left) >= 600 && abs(c.bottom - c.top) >= 600;
}

void title(const char *text) {
  display.fillScreen(TFT_BLACK);
  display.fillRect(0, 0, 320, 25, TFT_WHITE);
  display.setSwapBytes(true);
  display.pushImage(4, 2, LOGO_WIDTH, LOGO_HEIGHT, LOGO_DATA);
  display.setTextDatum(MR_DATUM);
  display.setTextColor(0x5148, TFT_WHITE);
  display.drawString(text, 314, 13, 1);
  display.setTextDatum(TL_DATUM);
  display.setTextColor(TFT_WHITE, TFT_BLACK);
}

constexpr uint16_t COLOR_BRAND = 0x6971;
constexpr uint16_t COLOR_NEUTRAL = 0x31A6;
constexpr uint16_t COLOR_DANGER = 0xC986;
constexpr uint16_t COLOR_OK = 0x0580;
constexpr uint16_t COLOR_WARN = 0xFD20;

void button(int x, int y, int w, int h, const String &text) {
  uint16_t color = COLOR_BRAND;
  if (text == "REMOVE" || text == "STOP WIFI") color = COLOR_DANGER;
  else if (text.length() <= 1 || text == "CANCEL" || text == "BACK" || text == "EXIT" ||
           text == "PREV" || text == "NEXT" || text == "CLR" || text == "DONE" ||
           text == "ADMIN") color = COLOR_NEUTRAL;
  display.fillRoundRect(x, y, w, h, 6, color);
  display.setTextColor(TFT_WHITE, color);
  display.setTextDatum(MC_DATUM);
  display.drawString(text, x + w / 2, y + h / 2, 2);
  display.setTextDatum(TL_DATUM);
  display.setTextColor(TFT_WHITE, TFT_BLACK);
}

void listRow(int y, const String &label) {
  display.fillRoundRect(8, y, 300, 30, 6, COLOR_NEUTRAL);
  display.setTextColor(TFT_WHITE, COLOR_NEUTRAL);
  display.setTextDatum(ML_DATUM);
  display.drawString(label, 14, y + 15, 2);
  display.setTextDatum(TL_DATUM);
  display.setTextColor(TFT_WHITE, TFT_BLACK);
}

void statusBox(int x, int y, int w, const char *label, const String &status) {
  uint16_t color = status == "Active" ? COLOR_OK
                   : status == "Expiring Soon" ? COLOR_WARN
                   : status == "Expired" ? COLOR_DANGER : COLOR_NEUTRAL;
  uint16_t text = status == "Expiring Soon" ? TFT_BLACK : TFT_WHITE;
  display.fillRoundRect(x, y, w, 52, 6, color);
  display.setTextColor(text, color);
  display.setTextDatum(TC_DATUM);
  display.drawString(label, x + w / 2, y + 7, 1);
  display.drawString(status, x + w / 2, y + 26, 2);
  display.setTextDatum(TL_DATUM);
  display.setTextColor(TFT_WHITE, TFT_BLACK);
}

void message(const String &heading, const String &line1, const String &line2 = "") {
  title(heading.c_str());
  display.drawString(line1, 8, 70, 2);
  display.drawString(line2, 8, 100, 2);
}

bool calibrateTouch() {
  TS_Point points[4];
  const int xs[4] = {20, 299, 20, 299};
  const int ys[4] = {30, 30, 210, 210};
  for (int i = 0; i < 4; ++i) {
    title("TOUCH CALIBRATION");
    display.drawString("Release, then tap cross", 8, 115, 2);
    display.drawLine(xs[i] - 8, ys[i], xs[i] + 8, ys[i], TFT_YELLOW);
    display.drawLine(xs[i], ys[i] - 8, xs[i], ys[i] + 8, TFT_YELLOW);
    unsigned long started = millis();
    while (touch.touched()) {
      if (millis() - started > 30000) return false;
      delay(20);
    }
    while (!touch.touched()) {
      if (millis() - started > 30000) return false;
      delay(20);
    }
    delay(50);
    if (!touch.touched()) return false;
    points[i] = touch.getPoint();
  }
  int32_t xLeft = (points[0].x + points[2].x) / 2;
  int32_t xRight = (points[1].x + points[3].x) / 2;
  int32_t yLeft = (points[0].y + points[2].y) / 2;
  int32_t yRight = (points[1].y + points[3].y) / 2;
  Calibration candidate = {};
  candidate.xAxis = abs(xRight - xLeft) >= abs(yRight - yLeft) ? 0 : 1;
  candidate.left = candidate.xAxis == 0 ? xLeft : yLeft;
  candidate.right = candidate.xAxis == 0 ? xRight : yRight;
  candidate.top = candidate.xAxis == 0 ? (points[0].y + points[1].y) / 2
                                       : (points[0].x + points[1].x) / 2;
  candidate.bottom = candidate.xAxis == 0 ? (points[2].y + points[3].y) / 2
                                          : (points[2].x + points[3].x) / 2;
  if (!validCalibration(candidate)) return false;
  Preferences settings;
  if (!settings.begin("weld-touch", false)) return false;
  size_t written = settings.putBytes("calibration", &candidate, sizeof(candidate));
  settings.end();
  if (written != sizeof(candidate)) return false;
  calibration = candidate;
  return true;
}

bool loadCalibration() {
  Preferences settings;
  if (!settings.begin("weld-touch", true)) return false;
  bool ok = settings.getBytesLength("calibration") == sizeof(calibration) &&
            settings.getBytes("calibration", &calibration, sizeof(calibration)) == sizeof(calibration);
  settings.end();
  return ok && validCalibration(calibration);
}

bool touchPosition(int &x, int &y) {
  static bool wasTouched = false;
  bool pressed = touch.touched();
  if (!pressed) {
    wasTouched = false;
    return false;
  }
  if (wasTouched) return false;
  wasTouched = true;
  TS_Point p = touch.getPoint();
  int rawX = calibration.xAxis == 0 ? p.x : p.y;
  int rawY = calibration.xAxis == 0 ? p.y : p.x;
  x = constrain(map(rawX, calibration.left, calibration.right, 20, 299), 0, 319);
  y = constrain(map(rawY, calibration.top, calibration.bottom, 30, 210), 0, 239);
  return true;
}

bool readSnapshot(OfflineCsv::RecordConsumer consume, void *context) {
  File file = LittleFS.open(CSV_PATH, FILE_READ);
  if (!file || file.size() == 0 || file.size() > MAX_CSV_BYTES) return false;
  OfflineCsv::Reader csv(fileByte, &file);
  bool ok = csv.parse(consume, context) == OfflineCsv::Result::Ok;
  file.close();
  return ok;
}

bool installStaged(bool mappings, size_t bytes, String &error) {
  const char *path = mappings ? MAP_TEMP : CSV_TEMP;
  const char *destination = mappings ? MAP_PATH : CSV_PATH;
  File staged = LittleFS.open(path, FILE_READ);
  if (!staged || staged.size() != bytes) error = "Stored file is incomplete";
  if (staged) staged.close();
  if (error.isEmpty() && mappings) {
    DynamicJsonDocument document(65536);
    if (!readMappings(path, document, false)) error = "Invalid mapping backup";
  } else if (error.isEmpty()) {
    validSnapshot(path, error);
  }
  if (error.isEmpty() && !LittleFS.rename(path, destination))
    error = "Cannot replace saved data";
  return error.isEmpty();
}

File incoming;
bool uploadStarted = false;
bool uploadEnded = false;
size_t uploadBytes = 0;
String uploadError;

bool authorized() {
  String host = web.hostHeader();
  String ip = WiFi.softAPIP().toString();
  if (host != ip && host != ip + ":80") return false;
  if (pinBlockedUntil && static_cast<long>(millis() - pinBlockedUntil) < 0) return false;
  pinBlockedUntil = 0;
  if (web.authenticate("admin", OFFLINE_ADMIN_PIN)) {
    pinFailures = 0;
    return true;
  }
  if (++pinFailures >= 5) {
    pinFailures = 0;
    pinBlockedUntil = millis() + 30000;
  }
  return false;
}

bool validRequest() {
  return authorized() && web.arg("token") == portalToken && !portalToken.isEmpty();
}

void uploadChunk(bool mappings) {
  HTTPUpload &upload = web.upload();
  const char *path = mappings ? MAP_TEMP : CSV_TEMP;
  const size_t limit = mappings ? MAX_MAPPING_BYTES : MAX_CSV_BYTES;
  if (upload.status == UPLOAD_FILE_START) {
    if (uploadStarted) {
      uploadError = "Only one file may be uploaded";
      incoming.close();
      return;
    }
    uploadEnded = false;
    uploadBytes = 0;
    uploadError = "";
    if (!validRequest()) return;
    uploadStarted = true;
    incoming = LittleFS.open(path, FILE_WRITE);
    if (!incoming) uploadError = "Cannot create temporary file";
  } else if (upload.status == UPLOAD_FILE_WRITE) {
    if (!uploadStarted || !uploadError.isEmpty()) return;
    if (upload.currentSize > limit - uploadBytes ||
        incoming.write(upload.buf, upload.currentSize) != upload.currentSize) {
      uploadError = "Upload too large or storage write failed";
      incoming.close();
      return;
    }
    uploadBytes += upload.currentSize;
  } else if (upload.status == UPLOAD_FILE_END) {
    if (!uploadStarted) return;
    incoming.close();
    if (!uploadError.isEmpty() || uploadBytes != upload.totalSize || uploadBytes == 0) {
      if (uploadError.isEmpty()) uploadError = "Incomplete upload";
    } else {
      uploadEnded = true;
    }
  } else if (upload.status == UPLOAD_FILE_ABORTED) {
    incoming.close();
    if (LittleFS.exists(path) && !LittleFS.remove(path))
      Serial.println("Could not remove aborted upload.");
    uploadError = "Upload aborted";
    uploadStarted = false;
    uploadEnded = false;
  }
}

void finishUpload(bool mappings) {
  if (!authorized()) {
    web.requestAuthentication();
    return;
  }
  if (!validRequest()) {
    web.send(403, "text/plain", "Invalid request token.");
    return;
  }
  const char *path = mappings ? MAP_TEMP : CSV_TEMP;
  if (mappings && web.arg("confirm") != "RESTORE")
    uploadError = "Type RESTORE to replace mappings";
  if (uploadStarted && uploadEnded && uploadError.isEmpty())
    installStaged(mappings, uploadBytes, uploadError);
  bool success = uploadStarted && uploadEnded && uploadError.isEmpty();
  uploadStarted = false;
  uploadEnded = false;
  if (!success) {
    if (LittleFS.exists(path) && !LittleFS.remove(path))
      Serial.println("Could not remove failed upload.");
    web.send(400, "text/plain", uploadError.isEmpty() ? "No file received." : uploadError);
    return;
  }
  web.send(200, "text/plain", "Saved. Return to the scanner.");
}

void configurePortal() {
  web.on("/", HTTP_GET, []() {
    if (!authorized()) {
      web.requestAuthentication();
      return;
    }
    String page = F("<!doctype html><meta name='viewport' content='width=device-width'>"
                    "<title>Scanner maintenance</title><h1>Scanner maintenance</h1>"
                    "<p>Use a trusted device in a controlled area. HTTP is not end-to-end encrypted.</p>"
                    "<h2>Import SP_WOQT CSV</h2>"
                    "<form method='post' enctype='multipart/form-data' action='/csv?token=");
    page += portalToken;
    page += F("'><input type='file' name='file' accept='.csv' required>"
              "<button>Import CSV</button></form>"
              "<h2>Card mappings</h2><p>Keep this backup private and secure.</p>"
              "<a href='/backup'>Download mappings</a>"
              "<h3>Restore mappings (replaces existing mappings)</h3>"
              "<form method='post' enctype='multipart/form-data' action='/restore?token=");
    page += portalToken;
    page += F("'><input name='confirm' placeholder='Type RESTORE' pattern='RESTORE' required>"
              "<input type='file' name='file' accept='.json' required>"
              "<button>Restore mappings</button></form>");
    web.sendHeader("Cache-Control", "no-store");
    web.send(200, "text/html", page);
  });
  web.on("/csv", HTTP_POST, []() { finishUpload(false); }, []() { uploadChunk(false); });
  web.on("/restore", HTTP_POST, []() { finishUpload(true); }, []() { uploadChunk(true); });
  web.on("/backup", HTTP_GET, []() {
    if (!authorized()) {
      web.requestAuthentication();
      return;
    }
    DynamicJsonDocument document(65536);
    if (!readMappings(MAP_PATH, document, true)) {
      web.send(500, "text/plain", "Mapping storage error.");
      return;
    }
    web.sendHeader("Cache-Control", "no-store");
    web.sendHeader("Content-Disposition", "attachment; filename=mappings.json");
    if (!LittleFS.exists(MAP_PATH)) {
      web.send(200, "application/json", "[]");
      return;
    }
    File file = LittleFS.open(MAP_PATH, FILE_READ);
    if (!file) {
      web.send(500, "text/plain", "Cannot read mappings.");
      return;
    }
    web.streamFile(file, "application/json");
    file.close();
  });
  web.onNotFound([]() { web.send(404, "text/plain", "Not found."); });
}

bool startPortal() {
  WiFi.mode(WIFI_AP);
  portalSsid = "WeldScanner-" + String(static_cast<uint32_t>(ESP.getEfuseMac()), HEX);
  if (!WiFi.softAP(portalSsid.c_str(), OFFLINE_AP_PASSWORD)) {
    WiFi.mode(WIFI_OFF);
    return false;
  }
  char token[33];
  snprintf(token, sizeof(token), "%08lx%08lx%08lx%08lx",
           static_cast<unsigned long>(esp_random()), static_cast<unsigned long>(esp_random()),
           static_cast<unsigned long>(esp_random()), static_cast<unsigned long>(esp_random()));
  portalToken = token;
  web.begin();
  portalActive = true;
  portalStarted = millis();
  return true;
}

void stopPortal() {
  web.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_OFF);
  portalToken = "";
  portalActive = false;
}

enum class ScreenMode {
  Home, Pin, Admin, Search, Names, ConfirmRegister, RegisterCard,
  ConfirmRemove, Licenses, Portal, Notice, SdMenu, SdFiles, ConfirmSd
};
ScreenMode mode = ScreenMode::Home;
ScreenMode noticeReturn = ScreenMode::Home;
String noticeHeading, noticeDetail;
String pinEntry, searchText, selectedName, selectedUid;
bool searchRemoving = false;
bool sdMappings = false;
std::vector<String> sdFiles;
size_t sdPage = 0;
String sdSelected;
std::vector<std::string> matchingNames;
std::vector<OfflineCsv::Record> licenses;
size_t namesPage = 0;
size_t licensePage = 0;
bool snapshotReady = false;
size_t snapshotUnusable = 0;
unsigned long readerRetry = 0;
unsigned long lastCardSeen = 0;
String previousUid;

String displayText(const std::string &text) {
  String result;
  for (unsigned char c : text)
    result += (c >= 32 && c <= 126) ? static_cast<char>(c) : '?';
  return result;
}

void wrappedName(const String &name, int y) {
  display.setTextColor(TFT_WHITE, TFT_BLACK);
  display.drawString(name.substring(0, 48), 8, y, 1);
  if (name.length() > 48) display.drawString(name.substring(48, 80), 8, y + 12, 1);
}

void notice(const String &heading, const String &detail, ScreenMode next) {
  noticeHeading = heading;
  noticeDetail = detail;
  noticeReturn = next;
  mode = ScreenMode::Notice;
}

void drawScreen() {
  switch (mode) {
    case ScreenMode::Home:
      title("OFFLINE WELDER SCANNER");
      display.drawRoundRect(130, 34, 60, 38, 5, TFT_WHITE);
      display.fillRect(138, 44, 14, 10, COLOR_WARN);
      display.drawFastHLine(138, 62, 40, TFT_LIGHTGREY);
      display.setTextDatum(MC_DATUM);
      display.setTextColor(readerReady ? TFT_WHITE : COLOR_DANGER, TFT_BLACK);
      display.drawString(readerReady ? "TAP CARD TO SCAN" : "READER ERROR", 160, 98, 4);
      display.fillRoundRect(8, 120, 304, 24, 6, snapshotReady ? COLOR_OK : COLOR_DANGER);
      display.setTextColor(TFT_WHITE, snapshotReady ? COLOR_OK : COLOR_DANGER);
      display.drawString(snapshotReady ? "CSV DATA LOADED (SNAPSHOT)" : "NO VALID CSV - IMPORT NEEDED", 160, 132, 2);
      display.setTextColor(TFT_YELLOW, TFT_BLACK);
      if (snapshotReady && snapshotUnusable)
        display.drawString(String(snapshotUnusable) + " RECORDS NOT LINKABLE", 160, 153, 1);
      display.drawString("SNAPSHOT, NOT LIVE - VERIFY ID AND STATUS WITH QC", 160, 168, 1);
      display.setTextDatum(TL_DATUM);
      button(65, 185, 190, 40, "ADMIN");
      break;
    case ScreenMode::Pin: {
      title("ADMIN PIN");
      String masked = "PIN: ";
      for (size_t i = 0; i < pinEntry.length(); ++i) masked += '*';
      display.drawString(masked, 8, 28, 2);
      const char *keys[] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "CLR", "0", "OK"};
      for (int i = 0; i < 12; ++i)
        button(8 + (i % 3) * 102, 48 + (i / 3) * 35, 96, 32, keys[i]);
      button(8, 195, 300, 35, "CANCEL");
      break;
    }
    case ScreenMode::Admin:
      title("ADMIN MENU");
      button(8, 34, 300, 28, "REGISTER CARD");
      button(8, 65, 300, 28, "REMOVE CARD");
      button(8, 96, 300, 28, "WIFI IMPORT / BACKUP");
      button(8, 127, 300, 28, "SD CARD IMPORT / BACKUP");
      button(8, 158, 300, 28, "CALIBRATE TOUCH");
      button(8, 189, 300, 28, "EXIT");
      break;
    case ScreenMode::Search: {
      title(searchRemoving ? "SEARCH SAVED LINKS" : "SEARCH WELDER");
      display.drawString(searchText, 8, 30, 2);
      const char keys[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ -<";
      for (int i = 0; i < 29; ++i)
        button((i % 10) * 32, 58 + (i / 10) * 37, 31, 35, String(keys[i]));
      button(8, 180, 145, 44, "CANCEL");
      button(164, 180, 145, 44, "SEARCH");
      break;
    }
    case ScreenMode::Names:
      title("SELECT WELDER");
      for (size_t i = 0; i < 4; ++i) {
        size_t index = namesPage * 4 + i;
        if (index >= matchingNames.size()) break;
        String label = displayText(matchingNames[index]);
        if (label.length() > 34) label = label.substring(0, 31) + "...";
        listRow(38 + i * 32, label);
      }
      button(8, 180, 94, 44, "PREV");
      button(112, 180, 94, 44, "BACK");
      button(216, 180, 94, 44, "NEXT");
      break;
    case ScreenMode::ConfirmRegister:
      title("CONFIRM WELDER");
      wrappedName(selectedName, 45);
      display.setTextColor(TFT_YELLOW, TFT_BLACK);
      display.drawString("NAMES MAY NOT BE UNIQUE", 8, 90, 2);
      display.drawString("VERIFY ID WITH QC", 8, 117, 2);
      button(8, 180, 145, 44, "CANCEL");
      button(164, 180, 145, 44, "SCAN CARD");
      break;
    case ScreenMode::RegisterCard:
      title("SCAN CARD TO REGISTER");
      wrappedName(selectedName, 55);
      display.drawString(readerReady ? "Verify identity first" : "READER ERROR - RETRYING", 8, 100, 2);
      button(8, 180, 300, 44, "CANCEL");
      break;
    case ScreenMode::ConfirmRemove:
      title("REMOVE CARD LINK?");
      wrappedName(selectedName, 45);
      display.drawString(selectedUid, 8, 90, 2);
      button(8, 180, 145, 44, "CANCEL");
      button(164, 180, 145, 44, "REMOVE");
      break;
    case ScreenMode::Licenses: {
      title("CSV SNAPSHOT - NOT LIVE");
      String name = displayText(selectedName.c_str());
      if (name.length() > 68) name = name.substring(0, 65) + "...";
      display.drawString(name.substring(0, 34), 8, 28, 2);
      if (name.length() > 34) display.drawString(name.substring(34, 68), 8, 44, 2);
      const OfflineCsv::Record &record = licenses[licensePage];
      String type = displayText(record.type);
      String license = displayText(record.licenseId);
      if (license.indexOf('?') >= 0) license = "[CHECK ID WITH QC]";
      if (type.length() > 32) type = type.substring(0, 29) + "...";
      if (license.length() > 32) license = license.substring(0, 29) + "...";
      display.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
      display.drawString("TYPE", 8, 68, 1);
      display.drawString("WOQT", 8, 86, 1);
      display.setTextColor(TFT_WHITE, TFT_BLACK);
      display.drawString(type, 48, 64, 2);
      display.drawString(license, 48, 82, 2);
      statusBox(8, 106, 150, "CERTIFICATE", displayText(record.certificateStatus));
      statusBox(162, 106, 150, "CONTINUITY", displayText(record.continuityStatus));
      display.setTextColor(TFT_YELLOW, TFT_BLACK);
      display.drawString("MAY BE OUTDATED - VERIFY WITH QC", 8, 166, 1);
      display.setTextDatum(TR_DATUM);
      display.setTextColor(TFT_WHITE, TFT_BLACK);
      display.drawString(String(licensePage + 1) + "/" + String(licenses.size()), 312, 166, 1);
      display.setTextDatum(TL_DATUM);
      button(8, 185, 94, 42, "PREV");
      button(112, 185, 94, 42, "DONE");
      button(216, 185, 94, 42, "NEXT");
      break;
    }
    case ScreenMode::Portal:
      title("LOCAL MAINTENANCE WIFI");
      display.drawString(portalSsid, 8, 45, 2);
      display.drawString(WiFi.softAPIP().toString(), 8, 75, 2);
      display.drawString("Login: admin + PIN", 8, 105, 2);
      display.drawString("Stops after 10 minutes", 8, 135, 2);
      button(8, 185, 300, 42, "STOP WIFI");
      break;
    case ScreenMode::SdMenu:
      title("SD CARD");
      button(8, 38, 300, 34, "IMPORT CSV");
      button(8, 76, 300, 34, "RESTORE MAPPINGS");
      button(8, 114, 300, 34, "SAVE MAPPINGS BACKUP");
      button(8, 152, 300, 34, "BACK");
      display.setTextColor(TFT_YELLOW, TFT_BLACK);
      display.drawString("FILES MUST BE IN THE CARD ROOT", 8, 195, 1);
      break;
    case ScreenMode::SdFiles:
      title(sdMappings ? "SELECT MAPPINGS FILE" : "SELECT CSV FILE");
      for (size_t i = 0; i < 4; ++i) {
        size_t index = sdPage * 4 + i;
        if (index >= sdFiles.size()) break;
        String label = displayText(sdFiles[index].c_str());
        if (label.length() > 34) label = label.substring(0, 31) + "...";
        listRow(38 + i * 32, label);
      }
      button(8, 180, 94, 44, "PREV");
      button(112, 180, 94, 44, "BACK");
      button(216, 180, 94, 44, "NEXT");
      break;
    case ScreenMode::ConfirmSd:
      title(sdMappings ? "REPLACE ALL MAPPINGS?" : "REPLACE CSV SNAPSHOT?");
      wrappedName(sdSelected, 45);
      display.setTextColor(TFT_YELLOW, TFT_BLACK);
      display.drawString(sdMappings ? "EXISTING CARD LINKS ARE LOST" : "OLD SNAPSHOT IS REPLACED", 8, 90, 2);
      display.drawString("INVALID FILES ARE REJECTED", 8, 117, 2);
      button(8, 180, 145, 44, "CANCEL");
      button(164, 180, 145, 44, "IMPORT");
      break;
    case ScreenMode::Notice:
      message(noticeHeading, noticeDetail);
      button(8, 185, 300, 42, "OK");
      break;
  }
}

bool inButton(int x, int y, int bx, int by, int w, int h) {
  return x >= bx && x < bx + w && y >= by && y < by + h;
}

void doSearch() {
  SearchContext result;
  result.query = upperAscii(searchText.c_str());
  if (result.query.empty()) {
    notice("ENTER A NAME", "SEARCH NEEDS TEXT", ScreenMode::Search);
    return;
  }
  if (searchRemoving) {
    DynamicJsonDocument document(65536);
    if (!readMappings(MAP_PATH, document, true)) {
      notice("MAPPING ERROR", "CONTACT ADMIN", ScreenMode::Admin);
      return;
    }
    for (JsonVariant entry : document.as<JsonArray>()) {
      std::string name = entry["name"].as<const char *>();
      if (upperAscii(name).find(result.query) != std::string::npos) result.names.insert(name);
    }
  } else if (!snapshotReady) {
    notice("NO CSV DATA", "IMPORT CSV FIRST", ScreenMode::Admin);
    return;
  } else if (!readSnapshot(collectNames, &result)) {
    notice(result.tooMany ? "TOO MANY MATCHES" : "CSV READ ERROR",
           result.tooMany ? "ENTER MORE LETTERS" : "IMPORT AGAIN", ScreenMode::Search);
    return;
  }
  if (result.names.empty()) {
    notice("NO MATCHES", "TRY ANOTHER SEARCH", ScreenMode::Search);
  } else {
    matchingNames.assign(result.names.begin(), result.names.end());
    namesPage = 0;
    mode = ScreenMode::Names;
  }
}

void refreshSnapshot() {
  String error;
  snapshotUnusable = 0;
  snapshotReady = LittleFS.exists(CSV_PATH) && validSnapshot(CSV_PATH, error, &snapshotUnusable);
  if (!snapshotReady && !error.isEmpty()) Serial.println("Stored CSV failed validation.");
}

bool sdMounted = false;

bool mountSd() {
  if (!OFFLINE_SD_IMPORT) return false;
  if (sdMounted) return true;
  sdMounted = SD.begin(OFFLINE_SD_CS_PIN, display.getSPIinstance(), 4000000) &&
              SD.cardType() != CARD_NONE;
  if (!sdMounted) SD.end();
  return sdMounted;
}

void unmountSd() {
  if (sdMounted) SD.end();
  sdMounted = false;
}

bool endsWithIgnoreCase(String name, const char *suffix) {
  name.toLowerCase();
  return name.endsWith(suffix);
}

bool listSdFiles(bool mappings) {
  sdFiles.clear();
  if (!mountSd()) return false;
  File root = SD.open("/");
  if (!root || !root.isDirectory()) {
    unmountSd();
    return false;
  }
  for (File entry = root.openNextFile(); entry && sdFiles.size() < 64;
       entry = root.openNextFile()) {
    String name = entry.name();
    bool directory = entry.isDirectory();
    entry.close();
    if (!directory && !name.startsWith(".") &&
        endsWithIgnoreCase(name, mappings ? ".json" : ".csv"))
      sdFiles.push_back(name);
  }
  root.close();
  unmountSd();
  std::sort(sdFiles.begin(), sdFiles.end(),
            [](const String &a, const String &b) { return a < b; });
  return true;
}

bool copySdToStage(const String &name, bool mappings, size_t &bytes, String &error) {
  const char *stage = mappings ? MAP_TEMP : CSV_TEMP;
  const size_t limit = mappings ? MAX_MAPPING_BYTES : MAX_CSV_BYTES;
  if (!mountSd()) {
    error = "SD card not available";
    return false;
  }
  File source = SD.open("/" + name, FILE_READ);
  if (!source || source.isDirectory() || source.size() == 0 || source.size() > limit) {
    if (source) source.close();
    error = "File missing, empty or too large";
    return false;
  }
  File target = LittleFS.open(stage, FILE_WRITE);
  if (!target) {
    source.close();
    error = "Cannot create temporary file";
    return false;
  }
  const size_t expected = source.size();
  uint8_t buffer[512];
  size_t total = 0;
  bool ok = true;
  while (total < expected) {
    int count = source.read(buffer, sizeof(buffer));
    if (count <= 0 || total + count > expected ||
        target.write(buffer, count) != static_cast<size_t>(count)) {
      ok = false;
      break;
    }
    total += count;
  }
  source.close();
  target.close();
  if (!ok || total != expected) {
    error = "SD read or storage write failed";
    return false;
  }
  bytes = total;
  return true;
}

void importFromSd() {
  String error;
  size_t bytes = 0;
  const char *stage = sdMappings ? MAP_TEMP : CSV_TEMP;
  bool ok = copySdToStage(sdSelected, sdMappings, bytes, error) &&
            installStaged(sdMappings, bytes, error);
  unmountSd();
  if (!ok && LittleFS.exists(stage) && !LittleFS.remove(stage))
    Serial.println("Could not remove failed SD import.");
  if (ok && !sdMappings) refreshSnapshot();
  if (ok) notice(sdMappings ? "MAPPINGS RESTORED" : "CSV IMPORTED", "REMOVE SD IF DONE", ScreenMode::Admin);
  else notice("IMPORT FAILED", error, ScreenMode::Admin);
}

void saveMappingsToSd() {
  const char backup[] = "/mappings-backup.json";
  const char temporary[] = "/mappings-backup.tmp";
  String error;
  DynamicJsonDocument document(65536);
  String bytes;
  if (!readMappings(MAP_PATH, document, true)) error = "MAPPING DATA ERROR";
  else if (!bytes.reserve(measureJson(document) + 1) ||
           serializeJson(document, bytes) != measureJson(document))
    error = "OUT OF MEMORY";
  else if (!mountSd()) error = "SD CARD NOT AVAILABLE";
  if (error.isEmpty()) {
    File out = SD.open(temporary, FILE_WRITE);
    if (!out) {
      error = "CANNOT WRITE SD";
    } else {
      size_t written = out.write(reinterpret_cast<const uint8_t *>(bytes.c_str()), bytes.length());
      out.close();
      if (written != bytes.length()) error = "SD WRITE FAILED";
    }
  }
  if (error.isEmpty()) {
    File verify = SD.open(temporary, FILE_READ);
    bool same = verify && verify.size() == bytes.length();
    for (size_t i = 0; same && i < bytes.length(); ++i)
      same = verify.read() == static_cast<unsigned char>(bytes[i]);
    if (verify) verify.close();
    if (!same) error = "SD VERIFY FAILED";
  }
  if (error.isEmpty() && SD.exists(backup) && !SD.remove(backup))
    error = "CANNOT REPLACE OLD BACKUP";
  if (error.isEmpty() && !SD.rename(temporary, backup)) error = "CANNOT SAVE BACKUP";
  if (!error.isEmpty() && sdMounted && SD.exists(temporary)) SD.remove(temporary);
  unmountSd();
  if (error.isEmpty()) notice("BACKUP SAVED", "mappings-backup.json", ScreenMode::SdMenu);
  else notice("BACKUP FAILED", error, ScreenMode::SdMenu);
}

void showLicenses(const String &name) {
  if (!snapshotReady) {
    notice("NO VALID CSV", "IMPORT CSV FIRST", ScreenMode::Home);
    return;
  }
  LicenseContext result;
  result.name = name.c_str();
  if (!readSnapshot(collectLicenses, &result)) {
    notice("CSV READ ERROR", result.tooMany ? "TOO MANY LICENSES" : "IMPORT AGAIN",
           ScreenMode::Home);
  } else if (result.records.empty()) {
    notice("NO CURRENT RECORD", "CONTACT QC", ScreenMode::Home);
  } else {
    selectedName = name;
    licenses = std::move(result.records);
    licensePage = 0;
    mode = ScreenMode::Licenses;
  }
}

void handleTouch(int x, int y) {
  switch (mode) {
    case ScreenMode::Home:
      if (inButton(x, y, 65, 185, 190, 40)) {
        pinEntry = "";
        mode = ScreenMode::Pin;
      }
      break;
    case ScreenMode::Pin:
      if (inButton(x, y, 8, 195, 300, 35)) {
        pinEntry = "";
        mode = ScreenMode::Home;
        break;
      }
      if (y >= 48 && y < 188 && x >= 8 && x < 308) {
        int col = (x - 8) / 102;
        int row = (y - 48) / 35;
        if (col >= 3 || row >= 4 || (x - 8) % 102 >= 96 || (y - 48) % 35 >= 32) break;
        int key = row * 3 + col;
        if (key == 9) pinEntry = "";
        else if (key == 11) {
          if (pinBlockedUntil && static_cast<long>(millis() - pinBlockedUntil) < 0) {
            notice("ADMIN LOCKED", "WAIT 30 SECONDS", ScreenMode::Pin);
          } else if (pinEntry == OFFLINE_ADMIN_PIN) {
            pinFailures = 0;
            pinBlockedUntil = 0;
            adminSession = true;
            adminLastActivity = millis();
            mode = ScreenMode::Admin;
          } else {
            if (++pinFailures >= 5) {
              pinFailures = 0;
              pinBlockedUntil = millis() + 30000;
            }
            notice("INCORRECT PIN", "TRY AGAIN", ScreenMode::Pin);
          }
          pinEntry = "";
        } else if (pinEntry.length() < 10) {
          pinEntry += static_cast<char>(key == 10 ? '0' : '1' + key);
        }
      }
      break;
    case ScreenMode::Admin:
      if (inButton(x, y, 8, 34, 300, 28)) {
        searchRemoving = false;
        searchText = "";
        mode = ScreenMode::Search;
      } else if (inButton(x, y, 8, 65, 300, 28)) {
        searchRemoving = true;
        searchText = "";
        mode = ScreenMode::Search;
      } else if (inButton(x, y, 8, 96, 300, 28)) {
        if (!startPortal()) notice("WIFI ERROR", "CANNOT START AP", ScreenMode::Admin);
        else mode = ScreenMode::Portal;
      } else if (inButton(x, y, 8, 127, 300, 28)) {
        if (!OFFLINE_SD_IMPORT) notice("SD IMPORT OFF", "ENABLE IN CONFIG.H", ScreenMode::Admin);
        else mode = ScreenMode::SdMenu;
      } else if (inButton(x, y, 8, 158, 300, 28)) {
        if (!calibrateTouch()) notice("CALIBRATION FAILED", "RESTART TO RETRY", ScreenMode::Admin);
        else notice("CALIBRATION SAVED", "TOUCH SCREEN READY", ScreenMode::Admin);
      } else if (inButton(x, y, 8, 189, 300, 28)) {
        mode = ScreenMode::Home;
      }
      break;
    case ScreenMode::SdMenu:
      if (inButton(x, y, 8, 38, 300, 34) || inButton(x, y, 8, 76, 300, 34)) {
        sdMappings = y >= 76;
        if (!listSdFiles(sdMappings)) {
          notice("SD CARD ERROR", "CHECK CARD AND WIRING", ScreenMode::SdMenu);
        } else if (sdFiles.empty()) {
          notice("NO FILES FOUND", sdMappings ? "NEED A .JSON FILE" : "NEED A .CSV FILE",
                 ScreenMode::SdMenu);
        } else {
          sdPage = 0;
          mode = ScreenMode::SdFiles;
        }
      } else if (inButton(x, y, 8, 114, 300, 34)) {
        saveMappingsToSd();
      } else if (inButton(x, y, 8, 152, 300, 34)) {
        mode = ScreenMode::Admin;
      }
      break;
    case ScreenMode::SdFiles:
      if (inButton(x, y, 8, 180, 94, 44)) {
        if (sdPage > 0) --sdPage;
      } else if (inButton(x, y, 112, 180, 94, 44)) mode = ScreenMode::SdMenu;
      else if (inButton(x, y, 216, 180, 94, 44)) {
        if ((sdPage + 1) * 4 < sdFiles.size()) ++sdPage;
      } else if (x >= 8 && x < 308 && y >= 38 && y < 166 && (y - 38) % 32 < 30) {
        size_t index = sdPage * 4 + (y - 38) / 32;
        if (index < sdFiles.size()) {
          sdSelected = sdFiles[index];
          mode = ScreenMode::ConfirmSd;
        }
      }
      break;
    case ScreenMode::ConfirmSd:
      if (inButton(x, y, 8, 180, 145, 44)) mode = ScreenMode::SdFiles;
      else if (inButton(x, y, 164, 180, 145, 44)) importFromSd();
      break;
    case ScreenMode::Search:
      if (inButton(x, y, 8, 180, 145, 44)) mode = ScreenMode::Admin;
      else if (inButton(x, y, 164, 180, 145, 44)) doSearch();
      else if (x >= 0 && x < 320 && y >= 58 && y < 169 && (y - 58) % 37 < 35) {
        int index = ((y - 58) / 37) * 10 + x / 32;
        const char keys[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ -<";
        if (index < 29) {
          if (keys[index] == '<') {
            if (!searchText.isEmpty()) searchText.remove(searchText.length() - 1);
          } else if (searchText.length() < 24) searchText += keys[index];
        }
      }
      break;
    case ScreenMode::Names:
      if (inButton(x, y, 8, 180, 94, 44)) {
        if (namesPage > 0) --namesPage;
      } else if (inButton(x, y, 112, 180, 94, 44)) mode = ScreenMode::Search;
      else if (inButton(x, y, 216, 180, 94, 44)) {
        if ((namesPage + 1) * 4 < matchingNames.size()) ++namesPage;
      } else if (x >= 8 && x < 308 && y >= 38 && y < 166 && (y - 38) % 32 < 30) {
        size_t index = namesPage * 4 + (y - 38) / 32;
        if (index < matchingNames.size()) {
          selectedName = matchingNames[index].c_str();
          if (searchRemoving) {
            bool found = false;
            if (!findName(selectedName, selectedUid, found))
              notice("MAPPING ERROR", "CONTACT ADMIN", ScreenMode::Admin);
            else if (!found)
              notice("LINK NOT FOUND", "SEARCH AGAIN", ScreenMode::Search);
            else mode = ScreenMode::ConfirmRemove;
          } else {
            mode = ScreenMode::ConfirmRegister;
          }
        }
      }
      break;
    case ScreenMode::ConfirmRegister:
      if (inButton(x, y, 8, 180, 145, 44)) mode = ScreenMode::Names;
      else if (inButton(x, y, 164, 180, 145, 44)) mode = ScreenMode::RegisterCard;
      break;
    case ScreenMode::RegisterCard:
      if (inButton(x, y, 8, 180, 300, 44)) mode = ScreenMode::Admin;
      break;
    case ScreenMode::ConfirmRemove:
      if (inButton(x, y, 8, 180, 145, 44)) mode = ScreenMode::Admin;
      else if (inButton(x, y, 164, 180, 145, 44)) {
        bool ok = removeCard(selectedUid);
        notice(ok ? "CARD LINK REMOVED" : "REMOVE FAILED",
               ok ? "BACK UP MAPPINGS" : "CHECK STORAGE", ScreenMode::Admin);
      }
      break;
    case ScreenMode::Licenses:
      if (inButton(x, y, 8, 185, 94, 42)) {
        if (licensePage > 0) --licensePage;
      } else if (inButton(x, y, 112, 185, 94, 42)) mode = ScreenMode::Home;
      else if (inButton(x, y, 216, 185, 94, 42)) {
        if (licensePage + 1 < licenses.size()) ++licensePage;
      }
      break;
    case ScreenMode::Portal:
      if (inButton(x, y, 8, 185, 300, 42)) {
        stopPortal();
        refreshSnapshot();
        mode = ScreenMode::Admin;
      }
      break;
    case ScreenMode::Notice:
      if (inButton(x, y, 8, 185, 300, 42)) mode = noticeReturn;
      break;
  }
}

bool readerWait(unsigned long timeout) {
  unsigned long started = millis();
  while (millis() - started < timeout) {
    if (Wire.requestFrom(static_cast<uint8_t>(PN532_I2C_ADDRESS), static_cast<uint8_t>(1)) == 1 &&
        Wire.read() == 0x01) return true;
    delay(5);
  }
  return false;
}

bool startReader() {
  if (!reader.begin() || reader.getFirmwareVersion() == 0 || !reader.SAMConfig() ||
      !reader.setPassiveActivationRetries(0x01)) return false;
  if (!readerWait(200)) return false;
  Wire.requestFrom(static_cast<uint8_t>(PN532_I2C_ADDRESS), static_cast<uint8_t>(10));
  while (Wire.available()) Wire.read();
  return true;
}

using CardPoll = OfflineNfc::Result;

CardPoll pollCard(String &uid) {
  const uint8_t command[] = {0xD4, 0x4A, 0x01, 0x00};
  uint8_t checksum = 0;
  Wire.beginTransmission(PN532_I2C_ADDRESS);
  const uint8_t header[] = {0x00, 0x00, 0xFF, sizeof(command),
                            static_cast<uint8_t>(-static_cast<int>(sizeof(command)))};
  Wire.write(header, sizeof(header));
  for (uint8_t c : command) {
    Wire.write(c);
    checksum += c;
  }
  Wire.write(static_cast<uint8_t>(-checksum));
  Wire.write(static_cast<uint8_t>(0));
  if (Wire.endTransmission() != 0 || !readerWait(250)) return CardPoll::Error;
  uint8_t ack[7] = {};
  if (Wire.requestFrom(static_cast<uint8_t>(PN532_I2C_ADDRESS), static_cast<uint8_t>(7)) != 7)
    return CardPoll::Error;
  for (uint8_t &byte : ack) byte = Wire.read();
  const uint8_t expected[] = {0x01, 0x00, 0x00, 0xFF, 0x00, 0xFF, 0x00};
  if (memcmp(ack, expected, sizeof(expected)) != 0 || !readerWait(600)) return CardPoll::Error;

  uint8_t frame[32] = {};
  uint8_t received = Wire.requestFrom(static_cast<uint8_t>(PN532_I2C_ADDRESS),
                                     static_cast<uint8_t>(sizeof(frame)));
  for (uint8_t i = 0; i < received && i < sizeof(frame); ++i) frame[i] = Wire.read();
  std::string parsed;
  CardPoll result = OfflineNfc::parseFrame(frame, received, parsed);
  if (result == CardPoll::Found) uid = parsed.c_str();
  return result;
}

void handleCard(const String &uid) {
  tone(BUZZER_PIN, 2000, 100);
  if (mode == ScreenMode::RegisterCard) {
    String error;
    if (registerCard(uid, selectedName, error))
      notice("CARD REGISTERED", "BACK UP MAPPINGS", ScreenMode::Admin);
    else notice("REGISTRATION FAILED", error, ScreenMode::Admin);
  } else {
    String name;
    bool found = false;
    if (!findCard(uid, name, found)) {
      notice("MAPPING ERROR", "CONTACT ADMIN", ScreenMode::Home);
    } else if (!found) {
      notice("CARD NOT REGISTERED", "CONTACT ADMIN", ScreenMode::Home);
    } else {
      showLicenses(name);
    }
  }
}

bool validConfiguration() {
  String pin = OFFLINE_ADMIN_PIN;
  String password = OFFLINE_AP_PASSWORD;
  if (pin.length() < 6 || pin.length() > 10 || password.length() < 12 ||
      password.length() > 63 || password.indexOf("REPLACE_") >= 0) return false;
  for (size_t i = 0; i < pin.length(); ++i)
    if (pin[i] < '0' || pin[i] > '9') return false;
  return true;
}
} // namespace

void setup() {
  Serial.begin(115200);
  pinMode(TOUCH_CS_PIN, OUTPUT);
  digitalWrite(TOUCH_CS_PIN, HIGH);
  display.init();
  display.setRotation(1);
  display.setTextDatum(TL_DATUM);
  pinMode(BUZZER_PIN, OUTPUT);
  if (!validConfiguration()) {
    message("CONFIGURATION ERROR", "SET ADMIN PIN AND", "AP PASSWORD IN CONFIG.H");
    while (true) delay(1000);
  }
  if (!touch.begin(display.getSPIinstance())) {
    message("TOUCH ERROR", "CHECK TOUCH WIRING");
    while (true) delay(1000);
  }
  touch.setRotation(1);
  pinMode(CONFIG_BUTTON, INPUT_PULLUP);
  message("STARTING", "PRESS BOOT FOR", "TOUCH CALIBRATION");
  bool forceCalibration = false;
  for (unsigned long started = millis(); millis() - started < 3000;) {
    if (digitalRead(CONFIG_BUTTON) == LOW) forceCalibration = true;
    delay(20);
  }
  if ((forceCalibration || !loadCalibration()) && !calibrateTouch()) {
    message("CALIBRATION FAILED", "RESTART TO RETRY");
    while (true) delay(1000);
  }
  storageReady = LittleFS.begin(false);
#if OFFLINE_FORMAT_IF_UNMOUNTABLE
  if (!storageReady) storageReady = LittleFS.begin(true);
#endif
  if (!storageReady) {
    message("STORAGE ERROR", "DO NOT ERASE DATA", "CHECK SETUP / BACKUP");
    Serial.println("LittleFS mount failed; check setup and backup.");
    while (true) delay(1000);
  }
  if ((LittleFS.exists(CSV_TEMP) && !LittleFS.remove(CSV_TEMP)) ||
      (LittleFS.exists(MAP_TEMP) && !LittleFS.remove(MAP_TEMP))) {
    message("STORAGE ERROR", "TEMP FILE CLEANUP FAILED");
    Serial.println("Unable to remove an unfinished update.");
    while (true) delay(1000);
  }
  refreshSnapshot();
  WiFi.mode(WIFI_OFF);
  configurePortal();
  if (!Wire.begin(PN532_SDA, PN532_SCL, 100000)) {
    message("I2C ERROR", "CHECK PN532 WIRING");
    while (true) delay(1000);
  }
  readerReady = startReader();
  readerRetry = millis() + 10000;
  drawScreen();
}

void loop() {
  if (portalActive) {
    web.handleClient();
    if (millis() - portalStarted >= 600000) {
      stopPortal();
      refreshSnapshot();
      mode = ScreenMode::Admin;
      drawScreen();
    }
  }
  int x, y;
  if (touchPosition(x, y)) {
    handleTouch(x, y);
    if (adminSession) adminLastActivity = millis();
    drawScreen();
  }
  if (adminSession && !portalActive && millis() - adminLastActivity >= 120000) {
    adminSession = false;
    notice("ADMIN SESSION ENDED", "ENTER PIN AGAIN", ScreenMode::Home);
    drawScreen();
  }
  if (mode == ScreenMode::Home) adminSession = false;
  if (!readerReady && static_cast<long>(millis() - readerRetry) >= 0) {
    readerReady = startReader();
    readerRetry = millis() + 10000;
    if (mode == ScreenMode::Home || mode == ScreenMode::RegisterCard) drawScreen();
  }
  if (readerReady && (mode == ScreenMode::Home || mode == ScreenMode::RegisterCard)) {
    String uid;
    CardPoll result = pollCard(uid);
    if (result == CardPoll::Error) {
      readerReady = false;
      readerRetry = millis() + 10000;
      notice("READER ERROR", "CHECK PN532", ScreenMode::Home);
      drawScreen();
    } else if (result == CardPoll::Unsupported) {
      notice("UNSUPPORTED CARD", "CONTACT QC", ScreenMode::Home);
      drawScreen();
    } else if (result == CardPoll::None) {
      if (millis() - lastCardSeen >= 2000) previousUid = "";
    } else {
      lastCardSeen = millis();
      if (uid != previousUid) {
        previousUid = uid;
        handleCard(uid);
        drawScreen();
      }
    }
  }
  delay(20);
}
#endif

#include <Arduino.h>
#include <Wire.h>
#include <Adafruit_PN532.h>
#include <TFT_eSPI.h>
#include <XPT2046_Touchscreen.h>
#include <driver/i2c_master.h>

constexpr int PN532_SDA = 8;
constexpr int PN532_SCL = 9;
constexpr int PN532_IRQ = 4;
constexpr int PN532_RESET = 5;
constexpr int BUZZER_PIN = 21;
constexpr int TOUCH_CS_PIN = 16;
constexpr int TOUCH_IRQ_PIN = 17;
constexpr unsigned long TOUCH_TEST_MS = 15000;

TFT_eSPI tft;
// Poll pressure independently of IRQ so a disconnected IRQ can still be diagnosed.
XPT2046_Touchscreen touch(TOUCH_CS_PIN);
Adafruit_PN532 nfc(PN532_IRQ, PN532_RESET, &Wire);
bool readerReady = false;
unsigned long retryAt = 0;

void testTouch() {
  pinMode(TOUCH_IRQ_PIN, INPUT_PULLUP);
  if (!touch.begin(tft.getSPIinstance())) {
    Serial.println("Touch SPI initialization failed.");
    tft.fillScreen(TFT_BLACK);
    tft.drawString("TOUCH INIT FAILED", 10, 10, 2);
    delay(3000);
    return;
  }
  touch.setRotation(1);
  tft.fillScreen(TFT_BLACK);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.drawString("TOUCH TEST - 15 SEC", 10, 10, 2);
  tft.drawString("Press and move stylus", 10, 35, 2);
  tft.drawString("Then PN532 test starts", 10, 60, 2);
  Serial.println("Touch test for 15 seconds: press and move across the screen.");
  Serial.println("Raw coordinates are uncalibrated; IRQ should be LOW when pressed.");

  bool wasPressed = false;
  int previousIrq = -1;
  unsigned long started = millis();
  while (millis() - started < TOUCH_TEST_MS) {
    bool pressed = touch.touched();
    int irq = digitalRead(TOUCH_IRQ_PIN);
    if (pressed) {
      TS_Point point = touch.getPoint();
      tft.fillRect(0, 90, tft.width(), 70, TFT_BLACK);
      tft.drawString("X: " + String(point.x) + " Y: " + String(point.y), 10, 90, 2);
      tft.drawString("Pressure: " + String(point.z), 10, 115, 2);
      tft.drawString(irq == LOW ? "IRQ: LOW" : "IRQ: HIGH", 10, 140, 2);
      Serial.printf("Touch raw X=%d Y=%d pressure=%d IRQ=%s\n",
                    point.x, point.y, point.z, irq == LOW ? "LOW" : "HIGH");
    } else if (wasPressed || irq != previousIrq) {
      tft.fillRect(0, 90, tft.width(), 70, TFT_BLACK);
      tft.drawString("No touch", 10, 90, 2);
      tft.drawString(irq == LOW ? "IRQ: LOW" : "IRQ: HIGH", 10, 140, 2);
      Serial.printf("No touch; IRQ=%s\n", irq == LOW ? "LOW" : "HIGH");
    }
    wasPressed = pressed;
    previousIrq = irq;
    delay(100);
  }
  Serial.println("Touch test finished; starting PN532 diagnostics.");
}

void readerStatus(const char *message) {
  tft.fillRect(0, 60, tft.width(), 45, TFT_BLACK);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.drawString(message, 10, 65, 2);
}

void beep() {
  pinMode(BUZZER_PIN, OUTPUT);
  tone(BUZZER_PIN, 2000);
  delay(300);
  noTone(BUZZER_PIN);
}

void testWakeup() {
  i2c_master_bus_handle_t bus = nullptr;
  esp_err_t error = i2c_master_get_bus_handle(I2C_NUM_0, &bus);
  if (error != ESP_OK) {
    Serial.printf("Cannot access I2C bus: %s\n", esp_err_to_name(error));
    return;
  }

  i2c_device_config_t config = {};
  config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
  config.device_address = PN532_I2C_ADDRESS;
  config.scl_speed_hz = 10000;
  config.scl_wait_us = 10000;
  i2c_master_dev_handle_t device = nullptr;
  error = i2c_master_bus_add_device(bus, &config, &device);
  if (error != ESP_OK) {
    Serial.printf("Cannot configure wakeup test: %s\n", esp_err_to_name(error));
    return;
  }

  const uint8_t command[] = {0x00, 0x00, 0xFF, 0x05, 0xFB, 0xD4,
                             0x14, 0x01, 0x14, 0x01, 0x02, 0x00};
  error = i2c_master_transmit(device, command, sizeof(command), 1000);
  Serial.printf("PN532 extended-timeout wakeup: %s\n", esp_err_to_name(error));
  error = i2c_master_bus_rm_device(device);
  if (error != ESP_OK) {
    Serial.printf("Cannot remove wakeup test device: %s\n", esp_err_to_name(error));
  }
}

void testSignalLines() {
  pinMode(PN532_SDA, OUTPUT_OPEN_DRAIN);
  pinMode(PN532_SCL, OUTPUT_OPEN_DRAIN);
  digitalWrite(PN532_SDA, HIGH);
  digitalWrite(PN532_SCL, HIGH);

  Serial.println("Measuring SDA: pulling GPIO8 low for 15 seconds.");
  readerStatus("SDA LOW 15 SEC");
  digitalWrite(PN532_SDA, LOW);
  delay(15000);
  digitalWrite(PN532_SDA, HIGH);

  Serial.println("Measuring SCL: pulling GPIO9 low for 15 seconds.");
  readerStatus("SCL LOW 15 SEC");
  digitalWrite(PN532_SCL, LOW);
  delay(15000);
  digitalWrite(PN532_SCL, HIGH);
  pinMode(PN532_SDA, INPUT);
  pinMode(PN532_SCL, INPUT);
}

bool waitReady(uint32_t timeoutMs) {
  uint32_t start = millis();
  while (millis() - start < timeoutMs) {
    if (Wire.requestFrom(static_cast<uint8_t>(PN532_I2C_ADDRESS), static_cast<uint8_t>(1)) == 1 &&
        Wire.read() == 0x01) {
      return true;
    }
    delay(5);
  }
  return false;
}

uint8_t readFrame(uint8_t *buffer, uint8_t length) {
  uint8_t got = Wire.requestFrom(static_cast<uint8_t>(PN532_I2C_ADDRESS), static_cast<uint8_t>(length));
  for (uint8_t i = 0; i < got && i < length; i++) buffer[i] = Wire.read();
  return got;
}

// Sends one PN532 command and returns a short stage report; response bytes go to rx (rx[0] is the ready byte).
String exchange(const uint8_t *data, uint8_t length, uint8_t *rx, uint8_t &rxLength) {
  rxLength = 0;
  uint8_t checksum = 0;
  Wire.beginTransmission(PN532_I2C_ADDRESS);
  const uint8_t header[] = {0x00, 0x00, 0xFF, length, static_cast<uint8_t>(~length + 1)};
  Wire.write(header, sizeof(header));
  for (uint8_t i = 0; i < length; i++) {
    Wire.write(data[i]);
    checksum += data[i];
  }
  Wire.write(static_cast<uint8_t>(~checksum + 1));
  Wire.write(static_cast<uint8_t>(0x00));
  uint8_t writeStatus = Wire.endTransmission();
  if (writeStatus != 0) return "w" + String(writeStatus) + " failed";
  if (!waitReady(200)) return "w" + String(writeStatus) + " no ack";

  uint8_t ack[7] = {};
  readFrame(ack, sizeof(ack));
  bool ackOk = ack[1] == 0x00 && ack[2] == 0x00 && ack[3] == 0xFF && ack[4] == 0x00 && ack[5] == 0xFF;
  if (!waitReady(500)) return "w" + String(writeStatus) + " ack" + String(ackOk) + " no data";
  uint8_t got = readFrame(rx, 32);
  if (ackOk) rxLength = got;
  return "w" + String(writeStatus) + " ack" + String(ackOk) + " ok " + String(rx[8], HEX);
}

void setup() {
  Serial.begin(115200);
  delay(3000);
  Serial.println("\nHardware diagnostic: card reads do not verify qualifications.");

  pinMode(TOUCH_CS_PIN, OUTPUT);
  digitalWrite(TOUCH_CS_PIN, HIGH);
  tft.init();
  tft.fillScreen(TFT_RED);
  delay(1000);
  tft.fillScreen(TFT_GREEN);
  delay(1000);
  tft.fillScreen(TFT_BLUE);
  delay(1000);
  tft.setRotation(1);
  tft.fillScreen(TFT_BLACK);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.drawString("HARDWARE TEST", 10, 10, 2);
  tft.drawString("No verification", 10, 35, 2);
  Serial.println("Display test: red, green, blue, then text.");

  testTouch();
  tft.fillScreen(TFT_BLACK);
  tft.drawString("HARDWARE TEST", 10, 10, 2);
  tft.drawString("No verification", 10, 35, 2);
  testSignalLines();
  if (!Wire.begin(PN532_SDA, PN532_SCL, 10000)) {
    Serial.println("I2C bus initialization failed.");
    readerStatus("I2C INIT FAILED");
    while (true) delay(1000);
  }
  Serial.println("I2C diagnostic clock: 10 kHz.");
  readerStatus("TESTING I2C WAKEUP");
  testWakeup();
}

void loop() {
  if (!readerReady) {
    if (static_cast<long>(millis() - retryAt) < 0) {
      delay(100);
      return;
    }

    Serial.println("Checking PN532...");
    readerStatus("PN532 STARTING");
    // An ACK frame cancels a command left pending by a previous ESP32 reset.
    const uint8_t cancel[] = {0x00, 0x00, 0xFF, 0x00, 0xFF, 0x00};
    Wire.beginTransmission(PN532_I2C_ADDRESS);
    Wire.write(cancel, sizeof(cancel));
    Wire.endTransmission();
    delay(50);
    if (!nfc.begin()) {
      Serial.println("PN532 I2C initialization failed.");
      readerStatus("PN532 INIT FAILED");
    } else {
      readerStatus("I2C ADDRESS PROBE");
      Wire.beginTransmission(0x24);
      uint8_t i2cStatus = Wire.endTransmission();
      Serial.print("PN532 address 0x24 probe status: ");
      Serial.println(i2cStatus);
      readerStatus("CHECKING FIRMWARE");
      if (nfc.getFirmwareVersion() == 0) {
        Serial.println("PN532 did not respond. Check I2C mode, power and wiring.");
        readerStatus("PN532 NO RESPONSE");
      } else if (!nfc.SAMConfig()) {
        Serial.println("PN532 responded but card reader setup failed.");
        readerStatus("PN532 SETUP FAILED");
      } else {
        readerReady = true;
        Serial.println("PN532 ready. Present an ISO 14443-A card.");
        readerStatus("READY - SCAN CARD");
        beep();
      }
    }
    retryAt = millis() + 5000;
    return;
  }

  static unsigned long polls = 0, cards = 0;
  static bool configured = false;
  uint8_t rx[32] = {};
  uint8_t rxLength = 0;
  if (!configured) {
    const uint8_t rfConfig[] = {0xD4, 0x32, 0x05, 0xFF, 0x01, 0x02};
    String stage = exchange(rfConfig, sizeof(rfConfig), rx, rxLength);
    configured = true;
    tft.setTextColor(TFT_YELLOW, TFT_BLACK);
    tft.drawString("RF " + stage + "          ", 10, 140, 2);
    return;
  }

  const uint8_t inList[] = {0xD4, 0x4A, 0x01, 0x00};
  String stage = exchange(inList, sizeof(inList), rx, rxLength);
  polls++;
  bool found = rxLength >= 9 && rx[6] == 0xD5 && rx[7] == 0x4B && rx[8] >= 1;
  if (found) cards++;
  tft.setTextColor(TFT_YELLOW, TFT_BLACK);
  tft.drawString(String("Polls ") + polls + " Cards " + cards + "   ", 10, 90, 2);
  tft.drawString(stage + "          ", 10, 115, 2);
  if (found) {
    // InListPassiveTarget: Tg, SENS_RES, SEL_RES, NFCID length, then NFCID.
    if (rxLength < 14 || (rx[13] != 4 && rx[13] != 7 && rx[13] != 10) ||
        rxLength < 14 + rx[13] || rx[4] < 8 + rx[13] ||
        rx[0] != 0x01 || rx[1] != 0x00 || rx[2] != 0x00 || rx[3] != 0xFF ||
        static_cast<uint8_t>(rx[4] + rx[5]) != 0) {
      Serial.println("Card detected, but the UID response is invalid or incomplete.");
      tft.fillRect(0, 170, tft.width(), 45, TFT_BLACK);
      readerStatus("INVALID UID RESPONSE");
      delay(1500);
      readerStatus("READY - SCAN CARD");
      return;
    }

    String uid;
    const char hex[] = "0123456789ABCDEF";
    for (uint8_t i = 0; i < rx[13]; i++) {
      uid += hex[rx[14 + i] >> 4];
      uid += hex[rx[14 + i] & 15];
    }
    Serial.print("Card UID: ");
    Serial.println(uid);
    readerStatus("CARD DETECTED");
    tft.fillRect(0, 170, tft.width(), 60, TFT_BLACK);
    tft.drawString("UID:", 10, 170, 2);
    tft.drawString(uid, 10, 195, 2);
    beep();
    delay(1500);
    readerStatus("READY - SCAN CARD");
  }
}
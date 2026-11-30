#include <Arduino.h>
#include <Wire.h>
#include <Adafruit_PN532.h>
#include <TFT_eSPI.h>
#include <driver/i2c_master.h>

constexpr int PN532_SDA = 8;
constexpr int PN532_SCL = 9;
constexpr int PN532_IRQ = 4;
constexpr int PN532_RESET = 5;
constexpr int BUZZER_PIN = 21;

TFT_eSPI tft;
Adafruit_PN532 nfc(PN532_IRQ, PN532_RESET, &Wire);
bool readerReady = false;
unsigned long retryAt = 0;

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

void readFrame(uint8_t *buffer, uint8_t length) {
  uint8_t got = Wire.requestFrom(static_cast<uint8_t>(PN532_I2C_ADDRESS), static_cast<uint8_t>(length));
  for (uint8_t i = 0; i < got && i < length; i++) buffer[i] = Wire.read();
}

// Sends one PN532 command and returns a short stage report; response bytes go to rx (rx[0] is the ready byte).
String exchange(const uint8_t *data, uint8_t length, uint8_t *rx) {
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
  if (!waitReady(200)) return "w" + String(writeStatus) + " no ack";

  uint8_t ack[7] = {};
  readFrame(ack, sizeof(ack));
  bool ackOk = ack[1] == 0x00 && ack[2] == 0x00 && ack[3] == 0xFF && ack[4] == 0x00 && ack[5] == 0xFF;
  if (!waitReady(500)) return "w" + String(writeStatus) + " ack" + String(ackOk) + " no data";
  readFrame(rx, 21);
  return "w" + String(writeStatus) + " ack" + String(ackOk) + " ok " + String(rx[8], HEX);
}

void setup() {
  Serial.begin(115200);
  delay(3000);
  Serial.println("\nHardware diagnostic: card reads do not verify qualifications.");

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
  if (!configured) {
    const uint8_t rfConfig[] = {0xD4, 0x32, 0x05, 0xFF, 0x01, 0x02};
    String stage = exchange(rfConfig, sizeof(rfConfig), rx);
    configured = true;
    tft.setTextColor(TFT_YELLOW, TFT_BLACK);
    tft.drawString("RF " + stage + "          ", 10, 140, 2);
    return;
  }

  const uint8_t inList[] = {0xD4, 0x4A, 0x01, 0x00};
  String stage = exchange(inList, sizeof(inList), rx);
  polls++;
  bool found = rx[6] == 0xD5 && rx[7] == 0x4B && rx[8] >= 1;
  if (found) cards++;
  tft.setTextColor(TFT_YELLOW, TFT_BLACK);
  tft.drawString(String("Polls ") + polls + " Cards " + cards + "   ", 10, 90, 2);
  tft.drawString(stage + "          ", 10, 115, 2);
  if (found) {
    Serial.print("Card detected. UID length: ");
    Serial.println(rx[12]);
    readerStatus("CARD DETECTED");
    beep();
    delay(1500);
    readerStatus("READY - SCAN CARD");
  }
}
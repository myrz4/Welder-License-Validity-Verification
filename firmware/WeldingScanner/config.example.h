#pragma once

// Copy to config.h. Never commit the resulting file.
// Set to 0 to use the original online API scanner.
#define SCANNER_OFFLINE 1

// Offline admin PIN: 6-10 digits. AP password: 12-63 characters.
#define OFFLINE_ADMIN_PIN "REPLACE_WITH_ADMIN_PIN"
#define OFFLINE_AP_PASSWORD "REPLACE_WITH_UNIQUE_AP_PASSWORD"

// Set to 1 only when initializing an empty LittleFS partition for the first
// time. Disable again after initialization; formatting erases saved records.
#define OFFLINE_FORMAT_IF_UNMOUNTABLE 0

// Set to 1 to enable microSD import/backup. The board's SD slot uses SPI
// CS=10, MOSI=11, SCK=12, MISO=13, shared with the display. The display's
// chip select must be moved to another GPIO (for example 38) both in wiring
// and in TFT_eSPI's TFT_CS, otherwise the build stops.
#define OFFLINE_SD_IMPORT 0
#define OFFLINE_SD_CS_PIN 10

#define API_BASE_URL "https://scanner.example.com"
#define API_KEY "REPLACE_WITH_RANDOM_DEVICE_API_KEY_AT_LEAST_32_BYTES"
#define PORTAL_PASSWORD "REPLACE_WITH_UNIQUE_PASSWORD"

// PEM root CA that validates API_BASE_URL's certificate chain.
static const char API_ROOT_CA[] PROGMEM = R"PEM(
-----BEGIN CERTIFICATE-----
REPLACE_WITH_ROOT_CA
-----END CERTIFICATE-----
)PEM";

// Examples only: verify board pinout, boot/flash/PSRAM conflicts and module voltages.
#define PN532_SDA 8
#define PN532_SCL 9
#define PN532_IRQ 4
#define PN532_RESET 5
#define CONFIG_BUTTON 0
#define BUZZER_PIN 21

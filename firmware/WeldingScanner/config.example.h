#pragma once

// Copy to config.h. Never commit the resulting file.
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

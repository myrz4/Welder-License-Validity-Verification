# Deployment, testing and maintenance

## 1. Preconditions and limits

This project is not yet validated against your tenant, your Durian board,
actual cards or display. Do not use it to authorize welding until it has passed
your organization's security, qualification and site acceptance processes.
The scanner is a lookup aid: QC must independently verify the person's identity
and qualification for the specific process, material, position and job.
UID-only cards are cloneable. TLS and an API key do not change that.

The implementation supports one List row per employee and one 4- or 7-byte
ISO 14443-A UID per row. Ten-byte UIDs, random/changing UIDs, ISO 14443-B,
other card technologies, multiple certificates per employee, revocation
registries, job-specific qualifications and offline approvals are not
implemented. Confirm compatibility with real cards before rollout. Multiple
qualifications require a separately designed selection/authorization model;
do not discard records to fit this example.

## 2. Wiring

Use the board's actual schematic. These GPIOs are **examples, not verified
Durian ESP32-S3 assignments**. Verify that every pin is exposed and not used by
flash, PSRAM, USB, bootstrapping or another peripheral. Boot GPIO0 must only be
held low intentionally for setup; it may affect the bootloader on your board.
Change examples before connecting if necessary.

| Module | Signal | Example ESP32-S3 connection |
|---|---|---|
| PN532, configured for I2C | SDA | GPIO8 |
| PN532 | SCL | GPIO9 |
| PN532 | IRQ | GPIO4 |
| PN532 | RSTPD_N / RESET | GPIO5 |
| PN532 | VCC / GND | regulated 3.3 V / common GND |
| ILI9341 | SCK | GPIO12 |
| ILI9341 | MOSI / SDI | GPIO11 |
| ILI9341 | MISO / SDO | GPIO13 (optional, if module exposes it) |
| ILI9341 | CS | GPIO10 |
| ILI9341 | DC | GPIO6 |
| ILI9341 | RESET | GPIO7 |
| ILI9341 | VCC / GND | according to module specification / common GND |
| ILI9341 | LED / backlight | module's specified supply/driver |
| Setup switch | switch to GND | GPIO0, internal pull-up |

Set PN532 switches/jumpers for I2C. Ensure I2C pull-ups go to 3.3 V, not 5 V;
check whether the breakout already has suitable pull-ups. The selected Adafruit
PN532 I2C driver requires the reset connection and uses I2C ready polling;
connect IRQ as listed for library compatibility. Confirm PN532 voltage and TFT
logic/backlight requirements from the exact modules; do not connect 5 V logic
directly to the ESP32. Use a regulated supply sized for Wi-Fi current and all
modules, and common ground. A breadboard is for prototyping only; use protected,
enclosed, mechanically secure wiring for deployment.

## 3. Microsoft List setup

The provided links may point to a personal OneDrive-hosted site. Confirm
ownership, long-term availability, tenant policies and service-account access.
The example assumes these **internal** column names (display names can differ):

| Internal name | Type / required behavior |
|---|---|
| `EmployeeID` | Single-line text, required, unique and indexed; 1–64 ASCII letters, digits, `_`, `-` |
| `CardUID` | Single-line text, required, unique and indexed; uppercase hex without separators, exactly 8 or 14 characters |
| `WelderName` | Single-line text, required, at most 80 characters |
| `CertificateIssueDate` | Date only, required |
| `CertificateExpiryDate` | Date only, required, authoritative expiry |
| `LastWeldDate` | Date only, required |
| `Status` | Optional existing column; not read or updated |

Create `CardUID` and indexes/unique constraints after resolving duplicates.
Check the internal names in List settings or Graph column metadata; changing a
display name does not change an internal name. Adapt the service if existing
internal names differ. Existing list records and Power Apps flows must be
assessed before schema changes. Register each UID by an authorized controlled
process, verify identity separately and remove/replace mappings for lost cards.
Record UIDs in card byte order, e.g. bytes `01 02 03 04` become `01020304`.
Do not use a card with a random UID.

The API rejects missing/future issue or weld dates, expiry before issue,
duplicates, paging ambiguity, and timestamps other than UTC midnight for
date-only columns. Verify actual Graph output for your tenant before importing
records; a timezone-shifted or date-time column must be corrected or mapped
explicitly, not truncated blindly. Certificate expiry is inclusive; ensure
record owners calculate the three-year expiry in accordance with the governing
standard and any special restrictions.

## 4. Entra ID and API

1. Install the .NET 10 SDK and runtime on the host. Create an Entra application,
   record tenant ID and client ID, and create a confidential client credential.
   The implementation uses a client secret; keep it in a managed secret store
   and rotate it. Prefer a managed identity/certificate in a hardened production
   adaptation; these alternatives are not implemented here.
2. Grant Microsoft Graph application permission `Sites.Selected` with admin
   consent, then explicitly grant this app **read** access to the site hosting
   the List using an appropriately authorized administrator. Merely consenting
   to `Sites.Selected` does not grant access to any site. Confirm your tenant
   permits app access to this personal site; use an organization-owned site if
   necessary. Use the site and List IDs from Graph or site/list administration.
3. Generate an unpredictable API key with at least 32 random bytes, encode as
   hex or base64, and store it as a secret. The example uses one shared key;
   this is not per-device identity, revocation or audit. For production, put
   the service behind an API gateway with individual credentials, rate limits,
   inventory and rotation; use mTLS or hardware-bound credentials where needed.
4. Configure environment variables securely on the server:

   ```text
   Graph__TenantId=<tenant GUID>
   Graph__ClientId=<application GUID>
   Graph__ClientSecret=<secret>
   Graph__SiteId=<Graph site ID>
   Graph__ListId=<Graph list ID>
   ApiKey=<random API key>
   ASPNETCORE_URLS=http://127.0.0.1:5080
   ```

   Do not commit credentials, include them in screenshots, or pass them in
   command-line arguments. Use a protected service identity and secret store.
5. From `backend\Welding.Api`, run `dotnet publish -c Release` and deploy its
   output as a managed service. Terminate HTTPS at a hardened reverse proxy or
   gateway with a certificate for the device hostname; bind Kestrel only to
   localhost/private network, firewall it from devices, and require HTTPS on
   every external route. Restrict ingress to scanner networks, validate TLS and
   avoid logging request paths, query strings, API keys, names or UIDs at
   proxies/APM. Disable verbose Graph/HTTP request logging. Rate limiting is
   per observed peer IP; behind a proxy the proxy may be the peer, so configure
   gateway limits for the real deployment. Never trust arbitrary forwarded
   headers. Backup and monitor the hosting configuration.
6. API:

   ```text
   GET /api/card/01020304        (scanner lookup)
   GET /api/welder/W12345        (employee lookup)
   X-API-Key: <secret>
   ```

   Both return JSON `employeeId`, `welderName`, `certificateExpiryDate`,
   `lastWeldDate`, `status`, `daysUntilExpiry` on success. A 400 indicates bad
   input, 401 bad/missing key, 404 unknown record, 429 throttling, and 503 a
   List/identity/invalid-record error. Database errors are deliberately not
   disclosed to clients. No status is returned on failure.

## 5. Arduino configuration

1. Install the ESP32 board package in Arduino IDE and select the correct
   ESP32-S3 board, flash/PSRAM settings and serial port. Install `Adafruit
   PN532` (with `Adafruit BusIO`), `TFT_eSPI`, `WiFiManager`, and **ArduinoJson
   6.x**. Verify compatible versions with your board package; compile and
   hardware-test the exact pinned versions before release.
2. Configure TFT_eSPI via its supported `User_Setup.h` / setup selection,
   or the build system's equivalent flags. For the *example wiring only*:

   ```c
   #define ILI9341_DRIVER
   #define TFT_WIDTH 240
   #define TFT_HEIGHT 320
   #define TFT_MISO 13
   #define TFT_MOSI 11
   #define TFT_SCLK 12
   #define TFT_CS 10
   #define TFT_DC 6
   #define TFT_RST 7
   #define LOAD_GLCD
   #define LOAD_FONT2
   #define SPI_FREQUENCY 27000000
   ```

   Do not leave a second conflicting setup selected. Confirm colors, display
   rotation and supported font characters. The built-in display font is
   limited; long names are truncated, so QC must not rely on the display alone
   to identify a person.
   For a 240 x 320 ST7789 wired to SCK 12, MOSI 11, MISO 13, CS 10,
   DC 14 and reset 15, select `ST7789_DRIVER` instead and use those pin
   assignments. With TFT_eSPI 2.5.43 and ESP32 core 4.0.0 on ESP32-S3,
   select `USE_FSPI_PORT` to avoid its default invalid SPI register address.
   If colors appear inverted and red/blue-swapped, try `TFT_INVERSION_OFF`
   and `TFT_RGB_ORDER TFT_BGR`; verify colors on the actual panel.
   TFT_eSPI's setup is shared with other sketches.
   `firmware\HardwareDiagnostic\HardwareDiagnostic.ino` separately tests the
   display and PN532 without Wi-Fi or API configuration; card detection in
   that sketch is not verification. Uploading it replaces the scanner firmware,
   which must be uploaded again after testing.
3. Copy `firmware\WeldingScanner\config.example.h` to `config.h` in the same
   folder. Set the HTTPS origin without a trailing slash, API key, unique
   8–63-character setup-AP password, correct pins and a valid PEM root CA for
   the API TLS chain. The CA is public, not a private key. Store firmware
   configuration securely. Device URL, key, password and trust anchor must be
   provisioned individually; example placeholders stop the scanner.
   Set `BUZZER_PIN` to the board's piezo buzzer GPIO (GPIO21 on the Durian
   ESP32 board). Enable the onboard buzzer switch. A brief beep indicates card
   detection, not a successful verification.
4. Compile and flash `WeldingScanner.ino`. Hold the configured setup button
   low through boot for at least two seconds to start the password-protected
   WiFiManager AP and configuration page for three minutes. Connect to the AP
   and configure a supported 2.4 GHz Wi-Fi network; enterprise Wi-Fi/EAP is
   not implemented. Retry setup after a restart if needed. The setup page is
   HTTP within the WPA-protected AP, not end-to-end TLS: provision only in a
   controlled location. Protect the setup button and password physically.
5. The device reconnects automatically. It synchronizes its clock over NTP
   before performing certificate-validated HTTPS. Allow NTP and API egress;
   restrict DNS/NTP/API networks and protect against time manipulation. NTP is
   not authenticated, so trusted network time or a secure RTC/time source is
   needed for stronger deployments. Failure to connect, synchronize or validate
   TLS blocks verification; there is no offline approval.

### Flow

```mermaid
flowchart TD
  A[Boot and optional protected Wi-Fi setup] --> B[Initialize TFT and PN532]
  B --> C{Wi-Fi, reader and time ready?}
  C -- No --> D[Show error and retry]
  D --> C
  C -- Yes --> E[Wait for card]
  E --> F[Read 4- or 7-byte UID]
  F --> G[HTTPS card lookup]
  G --> H{Record and dates valid?}
  H -- No --> I[Show error; no approval]
  H -- Yes --> J[API calculates status and returns result]
  J --> K[Display result; QC verifies identity]
  I --> E
  K --> E
```

## 6. Tests and acceptance

Run `dotnet run --project backend\Welding.Tests\Welding.Tests.csproj` from the
project root. The test executable covers continuity/expiry boundaries,
precedence, future dates, Graph mapping, missing fields, duplicate and paged
records, and token reuse. Run a real deployment test with non-production data:

1. Check 183 versus 184 days, expiry today/yesterday, 90 versus 91 days, and
   simultaneous near-expiry/invalid-continuity. Compare to the List and QC's
   authoritative records in Kuala Lumpur time.
2. Scan a registered card and compare UID, name, dates and status; remove it
   and scan another. Confirm card removal permits a repeated scan. Verify
   actual ISO 14443-A card model and fixed UID; copied UID must be recognized as
   indistinguishable and never treated as proof of identity.
3. Test unregistered and unsupported cards, duplicate or invalid List data,
   disconnected PN532, wrong API key, server/List failure, network loss and
   recovery, bad CA, DNS/NTP failure and expired server certificates. Verify
   every failure blocks approval. The driver reports both no-card timeouts and
   some read errors as false; the periodic reader health check detects many,
   but not necessarily all, intermittent hardware faults.
4. Hold the card, remove it, disconnect/reconnect Wi-Fi, restart the service,
   cycle power, test setup timeout, and verify recovery. Test date changes at
   Kuala Lumpur midnight, daylight-independent business date behavior, large
   lists/indexes, real network latency and rate limits. Inspect screen text and
   power behavior with production hardware.
5. Have QC, IT, security and the welding authority approve the result before
   operational use. Document limitations and train operators.

## 7. Maintenance

Assign an owner; monitor service availability and aggregate error counts
without recording personal data or card UIDs. Keep List data current, review
duplicate/invalid records, and audit registration and revocation. Rotate API
keys, AP passwords and Graph credentials; update the device trust anchor
before CA changes and retest after server certificate renewals. Keep the
firmware, board package, libraries, OS and .NET patched and version-pinned.
Secure physical access, enable device flash encryption and secure boot where
supported, and evaluate loss/extraction consequences. Review permissions,
network restrictions, backups and recovery regularly. Replace UID-only cards
with cryptographically authenticated credentials and a reviewed protocol if
the system must establish identity or make automated approval decisions.

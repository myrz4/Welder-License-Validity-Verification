# Welding License Validity Verification System

## 1. Structure and architecture

```text
backend/
  Welding.Api/             ASP.NET Core API, Graph client, validation
  Welding.Tests/           Dependency-free validation and integration tests
firmware/
  WeldingScanner/          Arduino sketch and example device configuration
docs/
  deployment.md            Wiring, provisioning, deployment, tests, maintenance
```

The scanner has two selectable modes. The original online mode uses the API:

```mermaid
flowchart LR
  C[ISO 14443-A employee card] -->|UID, I2C| P[PN532]
  P --> E[ESP32-S3 + ILI9341]
  E -->|HTTPS + device API key| A[ASP.NET Core API]
  A -->|App-only OAuth / Microsoft Graph| L[Microsoft List]
  A -->|Computed status| E
  E --> Q[Independent identity and qualification check]
```

The offline mode imports an SP_WOQT CSV over a temporary local Wi-Fi access
point and stores it in ESP32 flash. An administrator imports the Asiaflex badge
workbook through the portal to link card UIDs to names, or registers unlinked
welders manually on the touchscreen. Scanning displays the imported expiry date
and certificate and continuity statuses. Those statuses are **snapshots, not live validity**:
they do not change as time passes. Re-export frequently and have QC verify
current records. Offline scanning does not require the API or internet.

**Important:** this is a reference implementation, not a certified or deployed
production system. NFC UIDs can be copied, and an API key identifies a device,
not the welder. A VALID or EXPIRING SOON screen is not authorization to weld.
QC must independently verify identity and job-specific qualification; obtain
security, electrical and operational acceptance before deployment. An API key
stored in firmware can be extracted without hardware protection.
The offline touchscreen admin menu is not PIN-protected; control physical access.

## 2. Rules

In online mode, the API uses the explicit stored expiry date, not the List's
stored `Status`.
Business date is Asia/Kuala_Lumpur. Expiry is inclusive; continuity is valid
through day 183. Precedence: EXPIRED, INVALID_CONTINUITY, EXPIRING_SOON (0–90
days until expiry), VALID. Missing, malformed, contradictory or future activity
dates result in a database error, never a valid result. The nominal three-year
certificate term must be applied and verified when records are issued; this
system does not silently replace an authoritative expiry date.

In offline mode, the scanner instead displays the imported
`CertificationStatus` and `ContinuityStatus` for each `Current` CSV row.
It does not calculate expiry or continuity and cannot determine the age of
the export. Identical names cannot be distinguished without another identifier.

## 3. Implementation and operation

Follow [deployment and testing](docs/deployment.md) in order. The links supplied
for Power Apps and Microsoft Lists were not authenticated or inspected; column
names, permissions, card compatibility, wiring and deployment must be verified
in your tenant and with your hardware.

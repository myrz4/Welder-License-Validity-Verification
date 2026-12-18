#include "../WeldingScanner/OfflineData.h"

#include <cassert>
#include <cstdio>

struct TextReader {
  std::string text;
  size_t offset = 0;
};

static int readByte(void *context) {
  TextReader &reader = *static_cast<TextReader *>(context);
  return reader.offset < reader.text.size()
      ? static_cast<unsigned char>(reader.text[reader.offset++]) : -1;
}

static int fileByte(void *context) {
  FILE *file = static_cast<FILE *>(context);
  int value = std::fgetc(file);
  return value == EOF && std::ferror(file) ? -2 : value;
}

static OfflineCsv::Result parse(const std::string &text, OfflineCsv::RecordConsumer callback,
                                void *context) {
  TextReader input{text};
  OfflineCsv::Reader reader(readByte, &input);
  return reader.parse(callback, context);
}

int main(int argc, char **argv) {
  using OfflineCsv::Result;
  const std::string header =
      "ID,WOQT_ID,WelderID,CertType,ExpiryDate,LastWeldDate,"
      "CertificationStatus,ContinuityStatus,WOQTRecordStatus\n";
  const std::string rows =
      "1,W1,ALI,Strip,,,Active,Expired,Current\n"
      "2,W2,ALI,Zeta,,,Expiring Soon,Active,Current\n"
      "3,W3,ALI,Strip,,,Expired,Expired,Superseded\n"
      "4,W4,,Flat Wire,,,Active,Expired,Current\n"
      "5,W5,ALICE,Other,,,Expired,Active,Current\n";
  OfflineData::SnapshotCheck check;
  assert(parse(header + rows, OfflineData::checkRecord, &check) == Result::Ok);
  assert(check.current == 4 && check.unnamed == 1);
  OfflineData::SnapshotCheck duplicate;
  assert(parse(header + rows + "1,W6,BOB,Zeta,,,Active,Active,Current\n",
               OfflineData::checkRecord, &duplicate) == Result::ConsumerError);
  OfflineData::LicenseContext licenses;
  licenses.name = " ali ";
  assert(parse(header + rows, OfflineData::collectLicenses, &licenses) == Result::Ok);
  assert(licenses.records.size() == 2);
  assert(licenses.records[0].certificateStatus == "Active");
  assert(licenses.records[0].continuityStatus == "Expired");
  assert(licenses.records[1].certificateStatus == "Expiring Soon");
  OfflineData::SnapshotCheck trimmed;
  assert(parse(header + "1,W1,  Alice  ,Other,,,Active,Active,Current\n",
               OfflineData::checkRecord, &trimmed) == Result::Ok);
  assert(trimmed.unnamed == 0);
  OfflineData::LicenseContext trimmedLicense;
  trimmedLicense.name = "alice";
  assert(parse(header + "1,W1,  Alice  ,Other,,,Active,Active,Current\n",
               OfflineData::collectLicenses, &trimmedLicense) == Result::Ok);
  assert(trimmedLicense.records.size() == 1);
  OfflineData::LicenseContext ambiguous;
  ambiguous.name = "ALI";
  assert(parse(header + rows + "6,W6,Ali,Other,,,Active,Active,Current\n",
               OfflineData::collectLicenses, &ambiguous) == Result::ConsumerError);
  assert(ambiguous.ambiguous);
  OfflineData::UnregisteredNames unregistered;
  unregistered.mapped.insert("ALICE");
  assert(parse(header + rows + "6,W6,Ali,Other,,,Active,Active,Current\n",
               OfflineData::collectUnregistered, &unregistered) == Result::Ok);
  assert(unregistered.names.size() == 1 && unregistered.names.count("ALI"));
  assert(unregistered.ambiguous.count("ALI"));
  assert(!OfflineData::linksConflict("12345678", "ALI", "12345678", " ali "));
  assert(OfflineData::linksConflict("12345678", "ALI", "12345678", "BOB"));
  assert(OfflineData::linksConflict("12345678", "ALI", "87654321", "ALI"));
  assert(!OfflineData::linksConflict("12345678", "ALI", "87654321", "BOB"));
  assert(OfflineData::expiryDate("2026-12-31T16:00:00Z") == "2027-01-01");
  assert(OfflineData::expiryDate("2024-02-28T16:00:00Z") == "2024-02-29");
  assert(OfflineData::expiryDate("2024-02-29T15:59:59Z") == "2024-02-29");
  assert(OfflineData::expiryDate("2026-12-31T16:00:00.123Z") == "2027-01-01");
  assert(OfflineData::expiryDate("2026-02-30").empty());
  assert(OfflineData::expiryDate("2026-12-31T16:00:00+08:00").empty());
  assert(OfflineData::expiryDate("").empty());
  assert(OfflineData::validUid("01020304") && OfflineData::validUid("01020304050607") &&
         OfflineData::validUid("0102030405060708090A"));
  assert(!OfflineData::validUid("0102030g") && !OfflineData::validUid("0102"));
  assert(OfflineData::spreadsheetUid("0CC3EF00") == "00EFC30C");
  assert(OfflineData::spreadsheetUid("C34D0E27") == "270E4DC3");
  assert(OfflineData::spreadsheetUid("D50AF000") == "00F00AD5");
  assert(OfflineData::spreadsheetUid("01020304050607") == "01020304050607");
  assert(!OfflineData::printableName("") && !OfflineData::printableName(" ALI"));
  OfflineData::MappingIndex mappings;
  assert(mappings.add("01020304", "ALI"));
  assert(!mappings.add("01020304", "BOB"));
  assert(mappings.add("05060708", "ALI"));
  assert(!mappings.add("05060708", "BOB"));
  std::string many;
  for (int i = 1; i <= 1500; ++i)
    many += std::to_string(i) + ",W,ALI,Strip,,,Active,Active,Current\n";
  OfflineData::SnapshotCheck maximum;
  assert(parse(header + many, OfflineData::checkRecord, &maximum) == Result::Ok);
  OfflineData::SnapshotCheck overLimit;
  assert(parse(header + many + "1501,W,ALI,Strip,,,Active,Active,Current\n",
               OfflineData::checkRecord, &overLimit) == Result::ConsumerError);
  if (argc > 1) {
    FILE *file = std::fopen(argv[1], "rb");
    assert(file);
    OfflineData::SnapshotCheck imported;
    OfflineCsv::Reader reader(fileByte, file);
    assert(reader.parse(OfflineData::checkRecord, &imported) == Result::Ok);
    assert(imported.current > 0);
    std::fclose(file);
    std::printf("Validated %zu rows, %zu current, %zu unlinked.\n",
                imported.ids.size(), imported.current, imported.unnamed);
  }
  std::puts("Offline record tests passed.");
}

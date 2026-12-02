#include "../WeldingScanner/OfflineCsv.h"

#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

static int readByte(void *context) {
  FILE *file = static_cast<FILE *>(context);
  int c = std::fgetc(file);
  return c == EOF && std::ferror(file) ? -2 : c;
}

static bool collect(void *context, const OfflineCsv::Record &record) {
  static_cast<std::vector<OfflineCsv::Record> *>(context)->push_back(record);
  return true;
}

static int failRead(void *) { return -2; }
static bool reject(void *, const OfflineCsv::Record &) { return false; }

static OfflineCsv::Result parse(const std::string &text,
                                std::vector<OfflineCsv::Record> &records) {
  FILE *file = std::tmpfile();
  assert(file);
  assert(std::fwrite(text.data(), 1, text.size(), file) == text.size());
  std::rewind(file);
  OfflineCsv::Reader reader(readByte, file);
  OfflineCsv::Result result = reader.parse(collect, &records);
  std::fclose(file);
  return result;
}

int main(int argc, char **argv) {
  using OfflineCsv::Result;
  const std::string header =
      "ID,WOQT_ID,WelderID,CertType,ExpiryDate,LastWeldDate,"
      "CertificationStatus,ContinuityStatus,WOQTRecordStatus\r\n";
  std::vector<OfflineCsv::Record> rows;
  assert(parse("\xEF\xBB\xBF" "ListSchema={\"schemaXmlList\":[]}\r\n" + header +
               "1,W1,\"A, B\",Flat Wire,,,Active,Expired,Current\r\n"
               "2,W2,\"A \"\"B\"\"\",Zeta,,,Expiring Soon,Active,Superseded\r\n",
               rows) == Result::Ok);
  assert(rows.size() == 2 && rows[0].welder == "A, B" &&
         rows[1].welder == "A \"B\"" && rows[1].recordStatus == "Superseded");
  rows.clear();
  assert(parse("\xEF\xBB\xBF" + header +
               "1,W1,Name,Zeta,,,Active,Expired,Current", rows) == Result::Ok);
  assert(rows.size() == 1 && rows[0].licenseId == "W1");
  rows.clear();
  assert(parse(header + "1,W1,\"unclosed,Flat Wire,Active,Expired,Current", rows) ==
         Result::InvalidCsv);
  assert(parse(header + "1,W1,Name,Zeta,,,Active,Unknown,Current\n", rows) ==
         Result::InvalidRecord);
  assert(parse("ID,WelderID\n1,Name\n", rows) == Result::MissingColumn);
  assert(parse(header + "1,W1,Name,Zeta,,,Active,Expired\n", rows) == Result::InvalidCsv);
  OfflineCsv::Reader failing(failRead, nullptr);
  assert(failing.parse(collect, &rows) == Result::InvalidCsv);
  FILE *rejectedFile = std::tmpfile();
  assert(rejectedFile);
  std::string valid = header + "1,W1,Name,Zeta,,,Active,Expired,Current\n";
  assert(std::fwrite(valid.data(), 1, valid.size(), rejectedFile) == valid.size());
  std::rewind(rejectedFile);
  OfflineCsv::Reader rejected(readByte, rejectedFile);
  assert(rejected.parse(reject, nullptr) == Result::ConsumerError);
  std::fclose(rejectedFile);

  if (argc > 1) {
    FILE *file = std::fopen(argv[1], "rb");
    assert(file);
    rows.clear();
    OfflineCsv::Reader reader(readByte, file);
    assert(reader.parse(collect, &rows) == Result::Ok);
    std::fclose(file);
    assert(!rows.empty());
  }
  std::puts("Offline CSV parser tests passed.");
}

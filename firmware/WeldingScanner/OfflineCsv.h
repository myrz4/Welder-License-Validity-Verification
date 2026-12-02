#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string>
#include <vector>

namespace OfflineCsv {

struct Record {
  std::string id;
  std::string licenseId;
  std::string welder;
  std::string type;
  std::string expiryDate;
  std::string lastWeldDate;
  std::string certificateStatus;
  std::string continuityStatus;
  std::string recordStatus;
};

enum class Result {
  Ok,
  Empty,
  InvalidCsv,
  MissingColumn,
  InvalidRecord,
  ConsumerError
};

// The reader returns -1 at EOF, -2 on an I/O error, or a byte in 0..255.
using ReadByte = int (*)(void *);
using RecordConsumer = bool (*)(void *, const Record &);

class Reader {
public:
  Reader(ReadByte read, void *context) : read_(read), context_(context) {}

  Result parse(RecordConsumer consume, void *consumerContext) {
    std::string prefix;
    for (size_t i = 0; i < 14; ++i) {
      int c = readRaw();
      if (c < 0) break;
      prefix.push_back(static_cast<char>(c));
      if (c == '\n') break;
    }
    if (failed_) return Result::InvalidCsv;
    if (prefix.empty()) return Result::Empty;
    if (prefix.compare(0, 3, "\xEF\xBB\xBF") == 0) prefix.erase(0, 3);
    if (prefix.compare(0, 11, "ListSchema=") == 0) {
      size_t length = prefix.size();
      while (prefix.back() != '\n') {
        int c = readRaw();
        if (c < 0 || ++length > 32768) return Result::InvalidCsv;
        if (c == '\n') break;
      }
      prefix.clear();
    }
    prefix_ = prefix;
    prefixAt_ = 0;

    std::vector<std::string> fields;
    RowResult row = readRow(fields);
    if (row == RowResult::End) return Result::Empty;
    if (row != RowResult::Row) return Result::InvalidCsv;

    const char *names[] = {"ID", "WOQT_ID", "WelderID", "CertType", "ExpiryDate",
                           "LastWeldDate", "CertificationStatus", "ContinuityStatus",
                           "WOQTRecordStatus"};
    size_t index[9];
    for (size_t i = 0; i < 9; ++i) {
      index[i] = fields.size();
      for (size_t j = 0; j < fields.size(); ++j) {
        if (fields[j] == names[i]) {
          if (index[i] != fields.size()) return Result::MissingColumn;
          index[i] = j;
        }
      }
      if (index[i] == fields.size()) return Result::MissingColumn;
    }
    const size_t columns = fields.size();
    size_t count = 0;
    while ((row = readRow(fields)) == RowResult::Row) {
      if (fields.size() != columns || ++count > 10000) return Result::InvalidCsv;
      Record r{fields[index[0]], fields[index[1]], fields[index[2]], fields[index[3]],
               fields[index[4]], fields[index[5]], fields[index[6]], fields[index[7]],
               fields[index[8]]};
      if (r.id.empty() || r.type.empty() || !status(r.certificateStatus) ||
          !status(r.continuityStatus) ||
          (r.recordStatus != "Current" && r.recordStatus != "Superseded")) {
        return Result::InvalidRecord;
      }
      if (!consume(consumerContext, r)) return Result::ConsumerError;
    }
    if (row != RowResult::End) return Result::InvalidCsv;
    return count == 0 ? Result::Empty : Result::Ok;
  }

private:
  enum class RowResult { Row, End, Error };
  ReadByte read_;
  void *context_;
  std::string prefix_;
  size_t prefixAt_ = 0;
  int pending_ = -1;
  bool failed_ = false;

  int readRaw() {
    int c = read_(context_);
    if (c < -1 || c > 255) {
      failed_ = true;
      return -1;
    }
    return c;
  }

  int next() {
    if (pending_ >= 0) {
      int c = pending_;
      pending_ = -1;
      return c;
    }
    if (prefixAt_ < prefix_.size())
      return static_cast<unsigned char>(prefix_[prefixAt_++]);
    return readRaw();
  }

  static bool status(const std::string &value) {
    return value == "Active" || value == "Expired" || value == "Expiring Soon";
  }

  RowResult readRow(std::vector<std::string> &fields) {
    fields.clear();
    std::string value;
    bool quoted = false;
    bool closed = false;
    bool any = false;
    size_t bytes = 0;
    for (;;) {
      int c = next();
      if (c < 0) {
        if (failed_) return RowResult::Error;
        if (quoted) return RowResult::Error;
        if (!any) return RowResult::End;
        fields.push_back(value);
        return RowResult::Row;
      }
      any = true;
      if (++bytes > 16384) return RowResult::Error;
      if (quoted) {
        if (c == '"') {
          int following = next();
          if (following == '"') {
            value.push_back('"');
            ++bytes;
          } else {
            quoted = false;
            closed = true;
            pending_ = following;
          }
        } else {
          value.push_back(static_cast<char>(c));
        }
      } else if (c == '"') {
        if (closed || !value.empty()) return RowResult::Error;
        quoted = true;
      } else if (c == ',') {
        fields.push_back(value);
        if (fields.size() >= 64) return RowResult::Error;
        value.clear();
        closed = false;
      } else if (c == '\n' || c == '\r') {
        if (c == '\r') {
          int following = next();
          if (following != '\n') pending_ = following;
        }
        fields.push_back(value);
        return RowResult::Row;
      } else {
        if (closed) return RowResult::Error;
        value.push_back(static_cast<char>(c));
      }
      if (value.size() > 4096) return RowResult::Error;
    }
  }
};

} // namespace OfflineCsv

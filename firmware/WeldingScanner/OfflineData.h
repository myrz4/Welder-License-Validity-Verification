#pragma once

#include "OfflineCsv.h"
#include <set>
#include <string>
#include <vector>

namespace OfflineData {

inline bool printableName(const std::string &name) {
  if (name.empty() || name.size() > 80 || name.front() == ' ' || name.back() == ' ')
    return false;
  for (unsigned char c : name) if (c < 32 || c > 126) return false;
  return true;
}

inline bool validUid(const std::string &uid) {
  if (uid.size() != 8 && uid.size() != 14 && uid.size() != 20) return false;
  for (char c : uid)
    if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F'))) return false;
  return true;
}

inline std::string spreadsheetUid(const std::string &readerUid) {
  if (readerUid.size() != 8) return readerUid;
  std::string result;
  for (size_t i = readerUid.size(); i > 0; i -= 2)
    result.append(readerUid, i - 2, 2);
  return result;
}

struct MappingIndex {
  std::set<std::string> uids;

  bool add(const std::string &uid, const std::string &name) {
    if (!validUid(uid) || !printableName(name) || uids.count(uid))
      return false;
    uids.insert(uid);
    return true;
  }
};

inline std::string upperAscii(std::string text) {
  for (char &c : text) if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
  return text;
}

inline std::string nameKey(const std::string &name) {
  size_t first = name.find_first_not_of(' ');
  if (first == std::string::npos) return "";
  size_t last = name.find_last_not_of(' ');
  return upperAscii(name.substr(first, last - first + 1));
}

struct SnapshotCheck {
  std::set<std::string> ids;
  size_t current = 0;
  size_t unnamed = 0;
};

inline bool checkRecord(void *context, const OfflineCsv::Record &record) {
  SnapshotCheck &check = *static_cast<SnapshotCheck *>(context);
  if (record.id.empty() || record.id.size() > 10 || check.ids.size() >= 1500 ||
      record.licenseId.size() > 128 || record.welder.size() > 80 ||
      record.type.size() > 80 || record.expiryDate.size() > 32 ||
      record.lastWeldDate.size() > 32 ||
      !check.ids.insert(record.id).second) return false;
  for (char c : record.id) if (c < '0' || c > '9') return false;
  if (record.recordStatus == "Current") {
    ++check.current;
    if (!printableName(nameKey(record.welder))) ++check.unnamed;
  }
  return true;
}

struct LicenseContext {
  std::string name;
  std::string matchedName;
  std::vector<OfflineCsv::Record> records;
  bool tooMany = false;
  bool ambiguous = false;
};

inline bool collectLicenses(void *context, const OfflineCsv::Record &record) {
  LicenseContext &result = *static_cast<LicenseContext *>(context);
  if (record.recordStatus == "Current" && !nameKey(result.name).empty() &&
      nameKey(record.welder) == nameKey(result.name)) {
    if (!result.matchedName.empty() && result.matchedName != record.welder) {
      result.ambiguous = true;
      return false;
    }
    result.matchedName = record.welder;
    if (result.records.size() >= 128) {
      result.tooMany = true;
      return false;
    }
    result.records.push_back(record);
  }
  return true;
}

} // namespace OfflineData

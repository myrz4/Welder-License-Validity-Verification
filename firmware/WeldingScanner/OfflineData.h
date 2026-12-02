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

struct MappingIndex {
  std::set<std::string> uids;
  std::set<std::string> names;

  bool add(const std::string &uid, const std::string &name) {
    if (!validUid(uid) || !printableName(name) || uids.count(uid) || names.count(name))
      return false;
    uids.insert(uid);
    names.insert(name);
    return true;
  }
};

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
    if (!printableName(record.welder)) ++check.unnamed;
  }
  return true;
}

inline std::string upperAscii(std::string text) {
  for (char &c : text) if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
  return text;
}

struct SearchContext {
  std::string query;
  std::set<std::string> names;
  bool tooMany = false;
};

inline bool collectNames(void *context, const OfflineCsv::Record &record) {
  SearchContext &search = *static_cast<SearchContext *>(context);
  if (record.recordStatus == "Current" && printableName(record.welder) &&
      upperAscii(record.welder).find(search.query) != std::string::npos) {
    search.names.insert(record.welder);
    if (search.names.size() > 512) {
      search.tooMany = true;
      return false;
    }
  }
  return true;
}

struct LicenseContext {
  std::string name;
  std::vector<OfflineCsv::Record> records;
  bool tooMany = false;
};

inline bool collectLicenses(void *context, const OfflineCsv::Record &record) {
  LicenseContext &result = *static_cast<LicenseContext *>(context);
  if (record.recordStatus == "Current" && record.welder == result.name) {
    if (result.records.size() >= 128) {
      result.tooMany = true;
      return false;
    }
    result.records.push_back(record);
  }
  return true;
}

} // namespace OfflineData

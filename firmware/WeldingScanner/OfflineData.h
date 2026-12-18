#pragma once

#include "OfflineCsv.h"
#include <cstdio>
#include <map>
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

inline bool linksConflict(const std::string &uid1, const std::string &name1,
                          const std::string &uid2, const std::string &name2) {
  bool sameUid = uid1 == uid2;
  bool sameName = nameKey(name1) == nameKey(name2);
  return sameUid != sameName;
}

inline std::string expiryDate(const std::string &value) {
  if (value.size() < 10 || value[4] != '-' || value[7] != '-') return "";
  for (size_t i : {size_t(0), size_t(1), size_t(2), size_t(3),
                   size_t(5), size_t(6), size_t(8), size_t(9)})
    if (value[i] < '0' || value[i] > '9') return "";
  auto twoDigits = [&value](size_t i) { return (value[i] - '0') * 10 + value[i + 1] - '0'; };
  int year = twoDigits(0) * 100 + twoDigits(2);
  int month = twoDigits(5);
  int day = twoDigits(8);
  if (year < 1 || month < 1 || month > 12) return "";
  const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
  int monthDays = days[month - 1] + (month == 2 && leap ? 1 : 0);
  if (day < 1 || day > monthDays) return "";
  if (value.size() != 10) {
    if (value.size() < 20 || value[10] != 'T' || value[13] != ':' ||
        value[16] != ':' || value.back() != 'Z') return "";
    for (size_t i : {size_t(11), size_t(12), size_t(14), size_t(15),
                     size_t(17), size_t(18)})
      if (value[i] < '0' || value[i] > '9') return "";
    if (value.size() > 20) {
      if (value[19] != '.' || value.size() == 21) return "";
      for (size_t i = 20; i + 1 < value.size(); ++i)
        if (value[i] < '0' || value[i] > '9') return "";
    } else if (value[19] != 'Z') return "";
    int hour = twoDigits(11);
    int minute = twoDigits(14);
    int second = twoDigits(17);
    if (hour > 23 || minute > 59 || second > 59) return "";
    if (hour >= 16 && ++day > monthDays) {
      day = 1;
      if (++month > 12) {
        month = 1;
        if (++year > 9999) return "";
      }
    }
  }
  char result[11];
  std::snprintf(result, sizeof(result), "%04d-%02d-%02d", year, month, day);
  return result;
}

struct UnregisteredNames {
  std::set<std::string> mapped;
  std::map<std::string, std::string> names;
  std::set<std::string> ambiguous;
};

inline bool collectUnregistered(void *context, const OfflineCsv::Record &record) {
  UnregisteredNames &result = *static_cast<UnregisteredNames *>(context);
  std::string key = nameKey(record.welder);
  if (record.recordStatus != "Current" || !printableName(key) || result.mapped.count(key))
    return true;
  auto existing = result.names.find(key);
  if (existing == result.names.end()) result.names.emplace(key, record.welder);
  else if (existing->second != record.welder) result.ambiguous.insert(key);
  return true;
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

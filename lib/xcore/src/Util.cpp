#include "xcore/Util.h"

#include <cstdio>

namespace xcore {

std::string sanitizeNoteName(const std::string& raw) {
  std::string out;
  bool lastSpace = true;  // drops leading spaces
  for (const char c : raw) {
    const auto u = static_cast<unsigned char>(c);
    const bool alnum = (u >= '0' && u <= '9') || (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z');
    const bool punct = c == '-' || c == '_' || c == '.' || c == ',' || c == '\'' || c == '(' || c == ')' ||
                       c == '!' || c == '&' || c == '+';
    if (c == ' ') {
      if (!lastSpace) out.push_back(' ');
      lastSpace = true;
    } else if (alnum || punct) {
      out.push_back(c);
      lastSpace = false;
    }
    if (out.size() >= kMaxNoteNameLen) break;
  }
  while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
  size_t start = 0;
  while (start < out.size() && (out[start] == '.' || out[start] == ' ')) ++start;
  return out.substr(start);
}

bool isMogName(const std::string& name) {
  return name.size() > 3 && name.compare(name.size() - 3, 3, ".mg") == 0;
}

std::string journalName(int year, int month, int day) {
  if (year < 1 || year > 9999 || month < 1 || month > 12 || day < 1) return {};
  static const int kDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
  if (day > kDays[month - 1] + (month == 2 && leap ? 1 : 0)) return {};
  char out[48];
  std::snprintf(out, sizeof(out), "journals/%04d/%02d/%02d.mg", year, month, day);
  return out;
}

std::string journalNameFromDate(const std::string& typed) {
  if (typed.size() != 10 || typed[4] != '-' || typed[7] != '-') return {};
  int part[3] = {0, 0, 0};
  int k = 0;
  for (size_t i = 0; i < typed.size(); ++i) {
    if (i == 4 || i == 7) {
      ++k;
    } else if (typed[i] < '0' || typed[i] > '9') {
      return {};
    } else {
      part[k] = part[k] * 10 + (typed[i] - '0');
    }
  }
  return journalName(part[0], part[1], part[2]);
}

std::string journalDate(const std::string& name) {
  if (name.size() != 22 || !name.starts_with(kJournalDir)) return {};
  const std::string date = name.substr(9, 4) + "-" + name.substr(14, 2) + "-" + name.substr(17, 2);
  return journalNameFromDate(date) == name ? date : std::string{};
}

std::string zettelName(const std::string& typed) {
  std::string name = sanitizeNoteName(typed);
  if (isMogName(name)) name.resize(name.size() - 3);
  for (char& c : name) {
    if (c == ' ') c = '-';
  }
  const size_t cut = name.find_first_of("-_");
  if (name.empty() || name[0] < '0' || name[0] > '9' || cut == std::string::npos) return {};
  if (name.find_first_not_of("-_", cut) == std::string::npos) return {};
  return std::string(kZettelDir) + name + ".mg";
}

namespace {

// Small letters and digits with '-' for whatever is between them. Apostrophes go
// without a trace; a dot inside a word stays if `dots`, for domains.
std::string slug(const std::string& typed, bool dots) {
  auto alnum = [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
  std::string out;
  bool gap = false;
  for (size_t i = 0; i < typed.size(); ++i) {
    const char c = typed[i];
    if (c == '\'') continue;
    if (!alnum(c)) {
      if (dots && c == '.' && !gap && !out.empty() && i + 1 < typed.size() && alnum(typed[i + 1])) {
        out.push_back('.');
      } else {
        gap = true;
      }
      continue;
    }
    if (gap && !out.empty()) out.push_back('-');
    gap = false;
    out.push_back(c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c);
    if (out.size() >= kMaxNoteNameLen) break;
  }
  return out;
}

}  // namespace

std::string litName(const std::string& author, const std::string& title) {
  std::string who = author;
  const size_t scheme = who.find("://");
  if (scheme != std::string::npos) who.erase(0, scheme + 3);
  const size_t end = who.find_first_of("/?#:");
  if (end != std::string::npos && (scheme != std::string::npos || who.find('.') < end)) who.resize(end);
  std::string folder = slug(who, true);
  if (folder.compare(0, 4, "www.") == 0) folder.erase(0, 4);
  const std::string name = slug(title, false);
  if (folder.empty() || name.empty()) return {};
  return std::string(kLitDir) + folder + "/" + name + ".mg";
}

namespace {
constexpr std::string_view kIndexEnd = "/index.mg";
}  // namespace

std::string bookIndexName(const std::string& name) {
  return name.substr(0, name.size() - 3) + std::string(kIndexEnd);
}

std::string bookName(const std::string& name) {
  return name.ends_with(kIndexEnd) ? name.substr(0, name.size() - kIndexEnd.size()) + ".mg" : name;
}

std::string litContent(const std::string& title) {
  const size_t from = title.find_first_not_of(' ');
  if (from == std::string::npos) return {};
  std::string out = "``attr:\ntitle \"";
  for (const char c : title.substr(from, title.find_last_not_of(' ') + 1 - from)) {
    if (c == '"' || c == '\\') out.push_back('\\');
    out.push_back(c);
  }
  return out + "\"\n``\n\n";
}

uint32_t crc32Update(uint32_t crc, const void* data, size_t len) {
  const auto* p = static_cast<const uint8_t*>(data);
  crc = ~crc;
  for (size_t i = 0; i < len; ++i) {
    crc ^= p[i];
    for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}

std::string urlEncode(const std::string& value) {
  static const char kHex[] = "0123456789ABCDEF";
  std::string out;
  out.reserve(value.size() * 3);
  for (const char c : value) {
    const auto u = static_cast<unsigned char>(c);
    const bool unreserved = (u >= '0' && u <= '9') || (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') || u == '-' ||
                            u == '_' || u == '.' || u == '~';
    if (unreserved) {
      out.push_back(c);
    } else {
      out.push_back('%');
      out.push_back(kHex[u >> 4]);
      out.push_back(kHex[u & 15]);
    }
  }
  return out;
}

bool nameLess(const std::string& a, const std::string& b) {
  const size_t n = a.size() < b.size() ? a.size() : b.size();
  for (size_t i = 0; i < n; ++i) {
    auto fold = [](char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c; };
    const char x = fold(a[i]);
    const char y = fold(b[i]);
    if (x != y) return static_cast<unsigned char>(x) < static_cast<unsigned char>(y);
  }
  if (a.size() != b.size()) return a.size() < b.size();
  return a < b;
}

}  // namespace xcore

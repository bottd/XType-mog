#include "xcore/NoteList.h"

#include <algorithm>
#include <utility>

#include "xcore/Util.h"

namespace xcore {

namespace {

char low(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; }
bool digit(char c) { return c >= '0' && c <= '9'; }
bool letter(char c) { return low(c) >= 'a' && low(c) <= 'z'; }

int compareRuns(const std::string& a, size_t aFrom, size_t aTo, const std::string& b, size_t bFrom, size_t bTo) {
  if (aTo - aFrom != bTo - bFrom) return aTo - aFrom < bTo - bFrom ? -1 : 1;
  for (; aFrom < aTo; ++aFrom, ++bFrom) {
    const auto x = static_cast<unsigned char>(low(a[aFrom]));
    const auto y = static_cast<unsigned char>(low(b[bFrom]));
    if (x != y) return x < y ? -1 : 1;
  }
  return 0;
}

// Compares piece by piece: a run of digits by value and, in an id, a run of
// letters by length first. Anything else is a piece of its own.
int comparePieces(const std::string& a, size_t i, size_t aEnd, const std::string& b, size_t j, size_t bEnd, bool id) {
  auto rank = [](char c) { return digit(c) ? 1 : letter(c) ? 2 : 0; };
  auto pieceEnd = [&](const std::string& s, size_t at, size_t end) {
    size_t to = at + 1;
    if (digit(s[at])) {
      while (to < end && digit(s[to])) ++to;
    } else if (id && letter(s[at])) {
      while (to < end && letter(s[to])) ++to;
    }
    return to;
  };
  while (i < aEnd && j < bEnd) {
    if (rank(a[i]) != rank(b[j])) return rank(a[i]) < rank(b[j]) ? -1 : 1;
    const size_t aTo = pieceEnd(a, i, aEnd);
    const size_t bTo = pieceEnd(b, j, bEnd);
    if (digit(a[i])) {
      while (i + 1 < aTo && a[i] == '0') ++i;
      while (j + 1 < bTo && b[j] == '0') ++j;
    }
    if (const int order = compareRuns(a, i, aTo, b, j, bTo)) return order;
    i = aTo;
    j = bTo;
  }
  return (i < aEnd ? 1 : 0) - (j < bEnd ? 1 : 0);
}

constexpr size_t kIdFrom = 7;  // after "zettel/"

// Where the id of "zettel/<id>..." ends, or 0 if it has none.
size_t idEnd(const std::string& name) {
  if (!isMogName(name) || name.compare(0, kIdFrom, "zettel/") != 0 || !digit(name[kIdFrom])) return 0;
  if (name.find('/', kIdFrom) != std::string::npos) return 0;
  return std::min(name.find_first_of("-_", kIdFrom), name.size() - 3);
}

bool isJournal(const std::string& name) { return name.compare(0, 9, "journals/") == 0; }

std::string lower(std::string s) {
  for (char& c : s) c = low(c);
  return s;
}

}  // namespace

bool noteLess(const std::string& a, const std::string& b) {
  const size_t aId = idEnd(a);
  const size_t bId = idEnd(b);
  if ((aId != 0) != (bId != 0)) return aId != 0;
  if (aId != 0) {
    if (const int order = comparePieces(a, kIdFrom, aId, b, kIdFrom, bId, true)) return order < 0;
  }
  if (const int order = comparePieces(a, 0, a.size(), b, 0, b.size(), false)) return order < 0;
  return a < b;
}

NotePage::NotePage(const std::string& dir, std::string after, size_t limit)
    : after_(std::move(after)), limit_(limit), newestFirst_(isJournal(dir)) {}

bool NotePage::before(const std::string& a, const std::string& b) const {
  return newestFirst_ ? noteLess(b, a) : noteLess(a, b);
}

void NotePage::add(const std::string& name) {
  if (limit_ == 0 || (!after_.empty() && !before(after_, name))) return;
  const auto at = std::lower_bound(names.begin(), names.end(), name,
                                   [this](const std::string& a, const std::string& b) { return before(a, b); });
  if (at == names.end() ? names.size() == limit_ : *at == name) return;
  names.insert(at, name);
  if (names.size() > limit_) names.pop_back();
}

NoteFinder::NoteFinder(const std::string& query, size_t limit) : limit_(limit) {
  std::string word;
  for (const char c : lower(query) + " ") {
    if (c != ' ') {
      word.push_back(c);
    } else if (!word.empty()) {
      words_.push_back(std::move(word));
      word.clear();
    }
  }
}

bool NoteFinder::better(const Match& a, const Match& b) {
  if (a.rank != b.rank) return a.rank < b.rank;
  const bool aDay = isJournal(a.name);
  if (aDay != isJournal(b.name)) return !aDay;
  return aDay ? noteLess(b.name, a.name) : noteLess(a.name, b.name);
}

void NoteFinder::add(const std::string& name) {
  if (words_.empty() || limit_ == 0 || !isMogName(name)) return;
  const std::string path = lower(name.substr(0, name.size() - 3));
  std::string date;
  if (isJournal(path)) {
    date = path.substr(9);
    std::replace(date.begin(), date.end(), '/', '-');
  }
  for (const std::string& word : words_) {
    if (path.find(word) == std::string::npos && date.find(word) == std::string::npos) return;
  }
  const size_t in = date.empty() ? path.find(words_[0], path.rfind('/') + 1) : date.find(words_[0]);
  const size_t start = date.empty() ? path.rfind('/') + 1 : 0;
  Match match{in == start ? 0 : in != std::string::npos ? 1 : 2, name};
  const auto at = std::lower_bound(best_.begin(), best_.end(), match, better);
  if (at == best_.end() && best_.size() == limit_) return;
  best_.insert(at, std::move(match));
  if (best_.size() > limit_) best_.pop_back();
}

std::vector<std::string> NoteFinder::names() const {
  std::vector<std::string> out;
  out.reserve(best_.size());
  for (const Match& match : best_) out.push_back(match.name);
  return out;
}

}  // namespace xcore

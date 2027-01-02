#include "xcore/NoteList.h"

#include <algorithm>
#include <cstdio>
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

constexpr size_t kIdFrom = kZettelDir.size();

// Where the id of "zettel/<id>..." ends, or 0 if it has none.
size_t idEnd(const std::string& name) {
  if (!isMogName(name) || !name.starts_with(kZettelDir) || !digit(name[kIdFrom])) return 0;
  if (name.find('/', kIdFrom) != std::string::npos) return 0;
  return std::min(name.find_first_of("-_", kIdFrom), name.size() - 3);
}

bool isJournal(const std::string& name) { return name.starts_with(kJournalDir); }

std::string lower(std::string s) {
  for (char& c : s) c = low(c);
  return s;
}

// The words of a query in small letters, parted by any of `separators`.
std::vector<std::string> splitWords(const std::string& query, const char* separators) {
  std::vector<std::string> words;
  const std::string text = lower(query);
  for (size_t at = text.find_first_not_of(separators); at != std::string::npos;) {
    const size_t end = text.find_first_of(separators, at);
    words.push_back(text.substr(at, end - at));
    at = text.find_first_not_of(separators, end);
  }
  return words;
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

NoteFinder::NoteFinder(const std::string& query, size_t limit)
    : words_(splitWords(query, " ")), limit_(limit) {}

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
    date = path.substr(kJournalDir.size());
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

namespace {

constexpr size_t kLitFrom = kLitDir.size();
bool isLit(const std::string& name) { return isMogName(name) && name.starts_with(kLitDir); }

// "what-files_know" as "What Files Know".
std::string titleCase(const std::string& words) {
  std::string out;
  bool start = true;
  for (const char c : words) {
    if (c == '-' || c == '_' || c == ' ') {
      start = true;
      continue;
    }
    if (start && !out.empty()) out.push_back(' ');
    out.push_back(start && c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c);
    start = false;
  }
  return out.empty() ? words : out;
}

std::string dayLabel(const std::string& name) {
  const std::string date = journalDate(name);
  int year = 0, month = 0, day = 0;
  if (std::sscanf(date.c_str(), "%d-%d-%d", &year, &month, &day) != 3) return {};
  static const char* const kDays[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
  static const char* const kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  static const int kShift[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
  const int y = month < 3 ? year - 1 : year;
  const int weekday = (y + y / 4 - y / 100 + y / 400 + kShift[month - 1] + day) % 7;
  char out[40];
  std::snprintf(out, sizeof(out), "%s, %s %d, %d", kDays[weekday], kMonths[month - 1], day, year);
  return out;
}

// How far a word is from a text, both in small letters; -1 if it is not there.
int distance(const std::string& text, const std::string& word) {
  auto inWord = [](char c) { return letter(c) || digit(c) || static_cast<unsigned char>(c) >= 0x80; };
  bool within = false;
  for (size_t at = text.find(word); at != std::string::npos; at = text.find(word, at + 1)) {
    if (at == 0 || !inWord(text[at - 1])) return 0;
    within = true;
  }
  if (within) return 1;
  // Its letters in order, from the start of a word and not far apart ("dgtl" for
  // "digital"): the closer together the better. Anything looser finds "plato" in
  // "applications".
  size_t best = std::string::npos;
  for (size_t from = text.find(word[0]); from != std::string::npos; from = text.find(word[0], from + 1)) {
    size_t at = from;
    size_t k = 1;
    while (k < word.size() && (at = text.find(word[k], at + 1)) != std::string::npos) ++k;
    if (k < word.size()) break;  // nor from any later start
    if (from == 0 || !inWord(text[from - 1])) best = std::min(best, at - from + 1 - word.size());
  }
  return best > 2 * word.size() ? -1 : 2 + static_cast<int>(best);
}

}  // namespace

NoteLabel noteLabel(const std::string& name) {
  if (!isMogName(name)) return {name, {}};
  if (isJournal(name)) {
    std::string day = dayLabel(name);
    if (!day.empty()) return {std::move(day), {}};
  }
  const std::string whole = isLit(name) ? bookName(name) : name;
  const std::string path = whole.substr(0, whole.size() - 3);
  if (const size_t cut = idEnd(name); cut != 0 && cut + 1 < path.size()) {
    return {path.substr(kIdFrom, cut - kIdFrom) + " " + titleCase(path.substr(cut + 1)), {}};
  }
  if (!isLit(name)) return {path, {}};
  const size_t author = path.find('/', kLitFrom);
  if (author == std::string::npos) return {titleCase(path.substr(kLitFrom)), {}};
  const std::string from = path.substr(kLitFrom, author - kLitFrom);
  const size_t work = path.find('/', author + 1);
  const std::string title = titleCase(path.substr(author + 1, work == std::string::npos ? work : work - author - 1));
  if (work == std::string::npos) return {title, from};
  return {titleCase(path.substr(path.rfind('/') + 1)) + " (" + title + ")", from};
}

void LitFinder::add(const std::string& name) {
  if (isLit(name) && names_.size() < UINT16_MAX) names_.push_back(name);
}

void LitFinder::ready() {
  // A book's own note comes before those in its folder.
  std::sort(names_.begin(), names_.end(), [](const std::string& a, const std::string& b) {
    const bool books = a.ends_with("/index.mg") || b.ends_with("/index.mg");
    if (!books) return noteLess(a, b);  // no copies for nearly all of them
    const std::string x = bookName(a), y = bookName(b);
    return x == y ? a < b : noteLess(x, y);
  });
}

std::vector<uint16_t> LitFinder::find(const std::string& query) const {
  // '-' and '/' part words in the names, so they do in what is typed.
  const std::vector<std::string> words = splitWords(query, " -_/");
  std::vector<std::pair<int, uint16_t>> found;
  for (size_t i = 0; i < names_.size(); ++i) {
    const std::string text = lower(names_[i].substr(kLitFrom, names_[i].size() - kLitFrom - 3));
    int sum = 0;
    for (const std::string& w : words) {
      const int d = distance(text, w);
      if (d < 0) {
        sum = -1;
        break;
      }
      sum += d;
    }
    if (sum >= 0) found.emplace_back(sum, static_cast<uint16_t>(i));
  }
  std::sort(found.begin(), found.end());  // equals stay in the order of the names
  std::vector<uint16_t> out;
  out.reserve(found.size());
  for (const auto& f : found) out.push_back(f.second);
  return out;
}

}  // namespace xcore

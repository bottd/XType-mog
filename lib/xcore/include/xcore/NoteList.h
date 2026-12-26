// The order Mog notes are listed in, and finding one by name. Both keep only the
// notes to show in memory, however many the card holds.
#pragma once
#include <cstddef>
#include <string>
#include <vector>

namespace xcore {

// Zettels in folgezettel order, as chalet-ui and fz have it: a note before its
// branches, numbers by value, letters by length and then alphabetically (1a,
// 1a2, 1a10, 1z, 1aa, 2, 10). Other names after them, numbers in them by value.
bool noteLess(const std::string& a, const std::string& b);

// One page of a folder: the first `limit` names that come after `after` ("" for
// the start). Journals list newest first.
class NotePage {
 public:
  NotePage(const std::string& dir, std::string after, size_t limit);
  void add(const std::string& name);  // any order; a name twice counts once
  std::vector<std::string> names;

 private:
  bool before(const std::string& a, const std::string& b) const;
  std::string after_;
  size_t limit_;
  bool newestFirst_;
};

// The best `limit` notes whose path, or date for a journal day ("2026-12-26"),
// holds every word of the query. File names that start with its first word come
// first, then those that hold it; zettels before journal days.
class NoteFinder {
 public:
  NoteFinder(const std::string& query, size_t limit);
  void add(const std::string& name);
  std::vector<std::string> names() const;

 private:
  struct Match {
    int rank;
    std::string name;
  };
  static bool better(const Match& a, const Match& b);
  std::vector<std::string> words_;
  size_t limit_;
  std::vector<Match> best_;
};

}  // namespace xcore

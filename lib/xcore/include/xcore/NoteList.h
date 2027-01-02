// The order Mog notes are listed in, and finding one by name. Both keep only the
// notes to show in memory, however many the card holds.
#pragma once
#include <cstddef>
#include <cstdint>
#include <deque>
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

// A note's name as the menus show it: "1a4 What Files Know", "Sat, Dec 26, 2026",
// "The Shallows" from "carr". Words come from the file name, capitalized as in
// chalet-ui. Inside a book's folder the book follows: "6 Replication (Data Systems)".
struct NoteLabel {
  std::string name;
  std::string from;  // a literature note's author or domain, else ""
};
NoteLabel noteLabel(const std::string& name);

// Finds among literature notes as the query is typed. All their names are kept,
// so that a key press need not read the card.
class LitFinder {
 public:
  void add(const std::string& name);  // other notes are ignored
  void ready();                       // call once all are added
  // The notes that hold every word of the query, as places for name(): words that
  // start with it first, then those that hold it, then those that start with its
  // first letter and have the rest close behind, in order. All notes, by author, when nothing is typed.
  std::vector<uint16_t> find(const std::string& query) const;
  const std::string& name(size_t at) const { return names_[at]; }
  size_t size() const { return names_.size(); }

 private:
  std::deque<std::string> names_;  // in small blocks: the device rarely has a large one free
};

}  // namespace xcore

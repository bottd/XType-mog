// Two-way sync of Mog notes with the chalet: what to do with each note, given
// its text here, its text there, and the text both had after the last sync.
// Portable: the card and the network are behind SyncIo, so the rules are tested
// on a computer against a pretend server.
//
// A text is known by its revision, the SHA-256 of its bytes in hex. "" stands
// for no note; a note with nothing but blanks in it counts as none, so one that
// was opened and left empty is never sent.
//
// Reading every note to learn its revision is most of the work of a sync. The
// record of the last one also has each file's stamp, a number made from its size
// and time of change: while that is the same, so is the text. 0 is no stamp.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "xcore/Util.h"

namespace xcore {

// The notes that sync: "journals/YYYY/MM/DD.mg", "zettel/<id>-<slug>.mg" and all in "lit/".
bool isChaletName(const std::string& path);
// Where they all are.
inline constexpr std::string_view kSyncedFolders[] = {kJournalDir, kZettelDir, kLitDir};

enum class SyncAction { None, InSync, Download, Upload, Conflict, Remove };
SyncAction syncAction(const std::string& local, const std::string& base, const std::string& remote);

enum class SyncStep {
  Ok,
  Later,  // this note could not be synced now; go on with the others
  Stop,   // nothing more can be done (no network, the card failed)
};

struct SyncIo {
  virtual ~SyncIo() = default;
  // The server's list and the record of the last sync, a line at a time from the
  // start: "<revision> <path>", in byte order of the path; the record's lines may
  // have a stamp of 8 hex digits between. The server's list ends with
  // "end <count>". False at the end.
  virtual void rewind() = 0;
  virtual bool remoteLine(std::string& line) = 0;
  virtual bool baseLine(std::string& line) = 0;
  // Every note on the card once, in any order, with its stamp.
  virtual bool nextLocal(std::string& path, uint32_t& stamp) = 0;
  virtual bool localRevision(const std::string& path, std::string& revision) = 0;  // false: unreadable

  // Puts the server's text in place of the card's, whole or not at all.
  virtual SyncStep download(const std::string& path, std::string& revision, uint32_t& stamp) = 0;
  // Saves the card's text over `expected` ("" for a new note), and only over it.
  virtual SyncStep upload(const std::string& path, const std::string& expected) = 0;
  // Moves the card's copy out of the synced folders, keeping its text.
  virtual bool setAside(const std::string& path, bool conflict) = 0;
  // Adds a line to the record of this sync; called in byte order of the path.
  virtual bool record(const std::string& line) = 0;
  // Called before each note; false stops the sync.
  virtual bool proceed(size_t done, size_t total) = 0;
};

struct SyncSummary {
  bool listComplete = false;  // false: the server's list was cut short, and nothing was done
  bool finished = false;      // every note was looked at
  bool recorded = true;       // the new record is whole and can replace the old one
  int downloaded = 0;
  int uploaded = 0;
  int conflicts = 0;
  int removed = 0;
  int later = 0;
};
SyncSummary syncNotes(SyncIo& io);

}  // namespace xcore

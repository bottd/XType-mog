#include "xcore/ChaletSync.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <deque>

#include "xcore/Util.h"

namespace xcore {

namespace {

constexpr size_t kRevisionLen = 64;
constexpr size_t kStampLen = 8;
// New notes sent in one sync; the next one sends the rest.
constexpr size_t kMaxFresh = 200;

struct Line {
  bool some = false;
  std::string path;
  std::string revision;
  uint32_t stamp = 0;
};

bool parseLine(const std::string& text, Line& out) {
  if (text.size() < kRevisionLen + 2 || text[kRevisionLen] != ' ') return false;
  for (size_t i = 0; i < kRevisionLen; ++i) {
    const char c = text[i];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  }
  size_t at = kRevisionLen + 1;
  char* end = nullptr;
  out.stamp = 0;
  if (text.size() > at + kStampLen && text[at + kStampLen] == ' ') {
    const std::string stamp = text.substr(at, kStampLen);
    out.stamp = static_cast<uint32_t>(std::strtoul(stamp.c_str(), &end, 16));
    if (*end != '\0') return false;
    at += kStampLen + 1;
  }
  out.path = text.substr(at);
  out.revision = text.substr(0, kRevisionLen);
  return isChaletName(out.path);
}

// The next note of a list. Lines that are not one, or are out of order, are
// passed over: a damaged record then only means its notes have no known base.
void advance(SyncIo& io, bool remote, Line& at) {
  const std::string last = at.path;
  std::string text;
  at.some = false;
  while (remote ? io.remoteLine(text) : io.baseLine(text)) {
    Line next;
    if (!parseLine(text, next) || (!last.empty() && next.path <= last)) continue;
    next.some = true;
    at = std::move(next);
    return;
  }
}

// FNV-1a of the path without its case, which the card's file names ignore.
uint64_t pathKey(const std::string& path) {
  uint64_t h = 14695981039346656037ULL;
  for (const char c : path) {
    const char low = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
    h = (h ^ static_cast<unsigned char>(low)) * 1099511628211ULL;
  }
  return h;
}

// The keys of every known note. In small blocks (a deque), because the device
// rarely has a large one free, and running out of memory restarts it.
using Keys = std::deque<uint64_t>;

// The stamps of the files on the card, by path. Half a key is enough to find one
// by: a mix-up of two notes would need their stamps to be the same as well.
class Stamps {
 public:
  void add(uint64_t key, uint32_t stamp) { all_.push_back({half(key), stamp}); }
  void ready() { std::sort(all_.begin(), all_.end(), [](const One& a, const One& b) { return a.key < b.key; }); }
  uint32_t of(const std::string& path) const {
    const uint32_t key = half(pathKey(path));
    const auto at = std::lower_bound(all_.begin(), all_.end(), key, [](const One& a, uint32_t k) { return a.key < k; });
    return at != all_.end() && at->key == key ? at->stamp : 0;
  }

 private:
  struct One {
    uint32_t key;
    uint32_t stamp;
  };
  static uint32_t half(uint64_t key) { return static_cast<uint32_t>(key ^ (key >> 32)); }
  std::deque<One> all_;
};

// Whether the server's list came through whole, and how many notes it has.
bool checkRemote(SyncIo& io, Keys& keys) {
  std::string text;
  std::string last;
  size_t count = 0;
  while (io.remoteLine(text)) {
    if (text.compare(0, 4, "end ") == 0) {
      return text == "end " + std::to_string(count) && !io.remoteLine(text);
    }
    if (text.size() < kRevisionLen + 2) return false;
    const std::string path = text.substr(kRevisionLen + 1);
    if (count > 0 && path <= last) return false;
    last = path;
    keys.push_back(pathKey(path));
    ++count;
  }
  return false;
}

}  // namespace

bool isChaletName(const std::string& path) {
  if (!isMogName(path) || path.size() > 200) return false;
  for (const char c : path) {
    const auto u = static_cast<unsigned char>(c);
    if (u < 0x20 || u == 0x7F || std::string("\"*:<>?|\\").find(c) != std::string::npos) return false;
  }
  if (path.starts_with(kJournalDir)) return !journalDate(path).empty();
  if (path.starts_with(kLitDir)) {
    // Any depth: a book can have a folder of chapters. FAT drops a dot or a space at
    // the end of a folder's name.
    for (size_t from = kLitDir.size(); from <= path.size();) {
      const size_t to = std::min(path.find('/', from), path.size());
      if (to == from || path[from] == '.' || path[to - 1] == '.' || path[to - 1] == ' ') return false;
      from = to + 1;
    }
    return true;
  }
  if (!path.starts_with(kZettelDir)) return false;
  const std::string name = path.substr(kZettelDir.size(), path.size() - kZettelDir.size() - 3);
  if (name.empty() || name[0] < '0' || name[0] > '9' || name.find('/') != std::string::npos) return false;
  const size_t cut = name.find_first_of("-_");
  return cut != std::string::npos && name.find_first_not_of("-_", cut) != std::string::npos;
}

SyncAction syncAction(const std::string& local, const std::string& base, const std::string& remote) {
  if (local == remote) return local.empty() ? SyncAction::None : SyncAction::InSync;
  if (local.empty()) return SyncAction::Download;  // deleting here does not delete there
  if (remote.empty()) return local == base ? SyncAction::Remove : SyncAction::Upload;
  if (base == remote) return SyncAction::Upload;
  if (base == local) return SyncAction::Download;
  return SyncAction::Conflict;
}

SyncSummary syncNotes(SyncIo& io) {
  SyncSummary sum;
  Line remote;
  Line base;
  std::vector<std::string> fresh;  // on the card, in neither list
  Stamps stamps;
  size_t total = 0;
  {
    Keys keys;
    io.rewind();
    if (!checkRemote(io, keys)) return sum;
    sum.listComplete = true;
    total = keys.size();
    std::sort(keys.begin(), keys.end());
    // Nearly every note of the last sync is in the server's list too: once is enough.
    const auto listed = static_cast<Keys::difference_type>(keys.size());
    for (advance(io, false, base); base.some; advance(io, false, base)) {
      const uint64_t key = pathKey(base.path);
      if (!std::binary_search(keys.begin(), keys.begin() + listed, key)) keys.push_back(key);
    }
    std::sort(keys.begin(), keys.end());
    std::string path;
    uint32_t stamp = 0;
    while (io.nextLocal(path, stamp)) {
      if (!isChaletName(path)) continue;
      const uint64_t key = pathKey(path);
      stamps.add(key, stamp);
      if (fresh.size() < kMaxFresh && !std::binary_search(keys.begin(), keys.end(), key)) fresh.push_back(path);
    }
    stamps.ready();
    std::sort(fresh.begin(), fresh.end());
    total += fresh.size();
  }

  io.rewind();
  remote = Line{};
  base = Line{};
  advance(io, true, remote);
  advance(io, false, base);
  size_t nextFresh = 0;
  size_t done = 0;
  bool stopped = false;
  auto record = [&](const std::string& path, const std::string& revision, uint32_t stamp) {
    if (revision.empty()) return;
    char hex[kStampLen + 3];
    std::snprintf(hex, sizeof(hex), " %08x ", static_cast<unsigned>(stamp));
    if (!io.record(revision + hex + path)) sum.recorded = false;
  };

  while (remote.some || base.some || nextFresh < fresh.size()) {
    std::string path;
    auto consider = [&](const std::string& p) {
      if (path.empty() || p < path) path = p;
    };
    if (remote.some) consider(remote.path);
    if (base.some) consider(base.path);
    if (nextFresh < fresh.size()) consider(fresh[nextFresh]);
    std::string there;
    std::string before;
    uint32_t beforeStamp = 0;
    if (remote.some && remote.path == path) {
      there = remote.revision;
      advance(io, true, remote);
    }
    if (base.some && base.path == path) {
      before = base.revision;
      beforeStamp = base.stamp;
      advance(io, false, base);
    }
    if (nextFresh < fresh.size() && fresh[nextFresh] == path) ++nextFresh;

    if (!stopped && !io.proceed(done, total)) stopped = true;
    ++done;
    if (stopped) {
      record(path, before, beforeStamp);  // as it was: the next sync takes it up
      continue;
    }
    std::string here;
    uint32_t stamp = stamps.of(path);
    if (stamp != 0 && stamp == beforeStamp) {
      here = before;
    } else if (!io.localRevision(path, here)) {
      ++sum.later;
      record(path, before, beforeStamp);
      continue;
    }

    const SyncAction action = syncAction(here, before, there);
    SyncStep step = SyncStep::Ok;
    std::string now;     // both have this text afterwards
    std::string failed = before;  // the base to keep if the step fails
    switch (action) {
      case SyncAction::None:
        break;
      case SyncAction::InSync:
        now = here;
        break;
      case SyncAction::Download:
        step = io.download(path, now, stamp);
        if (step == SyncStep::Ok) ++sum.downloaded;
        break;
      case SyncAction::Upload:
        step = io.upload(path, there);
        now = here;
        if (step == SyncStep::Ok) ++sum.uploaded;
        break;
      case SyncAction::Conflict:
        if (!io.setAside(path, true)) {
          step = SyncStep::Later;
          break;
        }
        ++sum.conflicts;
        step = io.download(path, now, stamp);
        failed.clear();
        break;
      case SyncAction::Remove:
        if (io.setAside(path, false)) {
          ++sum.removed;
        } else {
          step = SyncStep::Later;
        }
        break;
    }
    if (step == SyncStep::Ok) {
      record(path, now, stamp);
    } else {
      ++sum.later;
      record(path, failed, beforeStamp);
      if (step == SyncStep::Stop) stopped = true;
    }
  }
  sum.finished = !stopped;
  return sum;
}

}  // namespace xcore

#include "Chalet.h"

#include <Arduino.h>
#include <SDCardManager.h>
#include <mbedtls/sha256.h>

#include <vector>

#include "Net.h"
#include "Storage.h"
#include "xcore/ChaletSync.h"
#include "xcore/Util.h"

namespace chalet {

namespace {

constexpr const char* kListPath = "/XType/chalet-list.tmp";
constexpr const char* kBasePath = "/XType/chalet-sync.txt";
constexpr const char* kNextPath = "/XType/chalet-sync.txt.tmp";
constexpr size_t kMaxLine = 400;

std::string hex(const unsigned char* bytes, size_t n) {
  static const char kDigits[] = "0123456789abcdef";
  std::string out;
  out.reserve(n * 2);
  for (size_t i = 0; i < n; ++i) {
    out.push_back(kDigits[bytes[i] >> 4]);
    out.push_back(kDigits[bytes[i] & 15]);
  }
  return out;
}

// The revision of a file, or "" if it holds nothing but blanks.
bool fileRevision(const std::string& path, std::string& revision) {
  revision.clear();
  FsFile f = SdMan.open(path.c_str(), O_RDONLY);
  if (!f) return false;
  mbedtls_sha256_context sha;
  mbedtls_sha256_init(&sha);
  mbedtls_sha256_starts(&sha, 0);
  unsigned char chunk[512];
  bool blank = true;
  int n = 0;
  while ((n = f.read(chunk, sizeof(chunk))) > 0) {
    for (int i = 0; blank && i < n; ++i) blank = chunk[i] == ' ' || (chunk[i] >= '\t' && chunk[i] <= '\r');
    mbedtls_sha256_update(&sha, chunk, static_cast<size_t>(n));
  }
  f.close();
  unsigned char digest[32];
  mbedtls_sha256_finish(&sha, digest);
  mbedtls_sha256_free(&sha);
  if (n < 0) return false;
  if (!blank) revision = hex(digest, sizeof(digest));
  return true;
}

// A number that changes when a file does, from its size and time of change; 0 if
// it was written while the time was not known, when all files get the same one.
uint32_t stampOf(FsFile& f) {
  uint16_t date = 0;
  uint16_t time = 0;
  if (!f.getModifyDateTime(&date, &time) || FS_YEAR(date) < 2024) return 0;
  const uint32_t parts[] = {date, time, static_cast<uint32_t>(f.fileSize())};
  const uint32_t stamp = xcore::crc32Update(0, parts, sizeof(parts));
  return stamp != 0 ? stamp : 1;
}

// A text file read a line at a time.
class Lines {
 public:
  void open(const char* path) {
    file_.close();
    at_ = have_ = 0;
    file_ = SdMan.open(path, O_RDONLY);
  }
  bool next(std::string& line) {
    line.clear();
    bool any = false;
    for (;;) {
      if (at_ == have_) {
        const int n = file_ ? file_.read(chunk_, sizeof(chunk_)) : 0;
        if (n <= 0) return any;
        have_ = static_cast<size_t>(n);
        at_ = 0;
      }
      const char c = chunk_[at_++];
      if (c == '\n') return true;
      any = true;
      if (line.size() < kMaxLine) line.push_back(c);
    }
  }
  void close() { file_.close(); }

 private:
  FsFile file_;
  char chunk_[256];
  size_t at_ = 0;
  size_t have_ = 0;
};

std::string failureText(const net::Response& r) {
  switch (r.error) {
    case net::ErrorKind::WifiLost:
      return "The Wi-Fi connection was lost.";
    case net::ErrorKind::DnsFailed:
      return "The server's name could not be found. Check that this network has internet.";
    case net::ErrorKind::TlsCert:
    case net::ErrorKind::TlsHandshake:
      return "A secure connection could not be made. The network may need a sign-in page cleared first.";
    case net::ErrorKind::LowMemory:
      return "There was not enough memory left. Restart the device and try again.";
    case net::ErrorKind::None:
      break;
    default:
      return "The connection to the server failed. Try again closer to the router.";
  }
  if (r.status == 401) return "The server refused this device's token. It may have been revoked.";
  if (r.status == 404) return "The sync address is not right, or device sync is turned off on the server.";
  if (r.status == 429) return "The server asked for a pause. Try again in a minute.";
  return "The server answered with an error (" + std::to_string(r.status) + ").";
}

class DeviceIo : public xcore::SyncIo {
 public:
  DeviceIo(Ui& ui, const storage::ChaletLogin& login) : ui_(ui), url_(login.url.c_str()), token_(login.token.c_str()) {}

  bool begin() {
    folders_.assign(std::begin(xcore::kSyncedFolders), std::end(xcore::kSyncedFolders));
    FsFile list = SdMan.open(kListPath, O_RDWR | O_CREAT | O_TRUNC);
    if (!list) return cardFailed();
    const net::Response r = net::download(url_ + "/sync", token_, list);
    const bool closed = list.close();
    if (!r.ok()) {
      failure = failureText(r);
      return false;
    }
    if (!closed) return cardFailed();
    SdMan.recoverWrittenFile(kBasePath);
    next_ = SdMan.open(kNextPath, O_WRONLY | O_CREAT | O_TRUNC);
    return next_ ? true : cardFailed();
  }

  // Puts the new record in place of the old one, if it is whole.
  bool finish(bool whole) {
    remote_.close();
    base_.close();
    SdMan.remove(kListPath);
    const bool ok = next_.sync() && next_.close() && whole;
    if (!ok) {
      next_.close();
      SdMan.remove(kNextPath);
      return false;
    }
    return SdMan.replaceFile(kNextPath, kBasePath);
  }

  void rewind() override {
    remote_.open(kListPath);
    base_.open(kBasePath);
  }
  bool remoteLine(std::string& line) override { return remote_.next(line); }
  bool baseLine(std::string& line) override { return base_.next(line); }

  // Straight through the folders: finding a file by its name in a large one is slow.
  bool nextLocal(std::string& path, uint32_t& stamp) override {
    for (;;) {
      if (!dir_) {
        if (folders_.empty()) return false;
        folder_ = folders_.back();
        folders_.pop_back();
        dir_ = SdMan.open((std::string(storage::kNotesDir) + "/" + folder_.substr(0, folder_.size() - 1)).c_str());
        if (!dir_) continue;
      }
      FsFile f;
      if (!f.openNext(&dir_, O_RDONLY)) {
        dir_.close();
        continue;
      }
      char name[256];
      const size_t len = f.getName(name, sizeof(name));
      const bool isDir = f.isDirectory();
      stamp = isDir ? 0 : stampOf(f);
      f.close();
      if (len == 0 || name[0] == '.') continue;
      path = folder_ + name;
      if (!isDir) return true;
      folders_.push_back(path + "/");
    }
  }

  bool localRevision(const std::string& path, std::string& revision) override {
    revision.clear();
    const std::string file = storage::notePath(path);
    SdMan.recoverWrittenFile(file.c_str());
    if (SdMan.exists(file.c_str()) && !fileRevision(file, revision)) return false;
    local_ = revision;
    return true;
  }

  xcore::SyncStep download(const std::string& path, std::string& revision, uint32_t& stamp) override {
    const std::string file = storage::notePath(path);
    const std::string tmp = file + ".tmp";
    if (!storage::makeFolders(path)) return stopForCard();
    FsFile f = SdMan.open(tmp.c_str(), O_RDWR | O_CREAT | O_TRUNC);
    if (!f) return stopForCard();
    const net::Response r = net::download(address(path), token_, f);
    const bool written = f.sync() && f.close();
    if (!r.ok()) {
      f.close();
      SdMan.remove(tmp.c_str());
      return failed(path, r);
    }
    if (!written || !fileRevision(tmp, revision) || !SdMan.replaceFile(tmp.c_str(), file.c_str())) {
      SdMan.remove(tmp.c_str());
      return stopForCard();
    }
    f = SdMan.open(file.c_str(), O_RDONLY);
    stamp = f ? stampOf(f) : 0;
    f.close();
    return xcore::SyncStep::Ok;
  }

  xcore::SyncStep upload(const std::string& path, const std::string& expected) override {
    FsFile f = SdMan.open(storage::notePath(path).c_str(), O_RDONLY);
    if (!f) return stopForCard();
    const net::Response r = net::upload("PUT", address(path), token_, "text/plain; charset=utf-8", f,
                                        static_cast<size_t>(f.fileSize()), expected.empty() ? "empty" : expected.c_str());
    f.close();
    // An answer lost on the way makes the save look refused the second time.
    if (!r.ok() && !(r.status == 409 && r.body == local_.c_str())) return failed(path, r);
    return xcore::SyncStep::Ok;
  }

  bool setAside(const std::string& path, bool conflict) override {
    const std::string dir = conflict ? "conflicts/" : "removed/";
    std::string flat = path.substr(0, path.size() - 3);
    for (char& c : flat) {
      if (c == '/') c = '-';
    }
    if (!storage::makeFolders(dir + flat + ".mg")) return false;
    for (int n = 1; n < 1000; ++n) {
      const std::string name = dir + flat + (n == 1 ? "" : " " + std::to_string(n)) + ".mg";
      if (storage::noteExists(name)) continue;
      return SdMan.rename(storage::notePath(path).c_str(), storage::notePath(name).c_str());
    }
    return false;
  }

  bool record(const std::string& line) override {
    return next_.write(line.data(), line.size()) == line.size() && next_.write("\n", 1) == 1;
  }

  bool proceed(size_t done, size_t total) override {
    if (ui_.cancelled()) {
      cancelled = true;
      return false;
    }
    const uint32_t now = millis();
    if (shownMs_ == 0 || now - shownMs_ > 3000) {  // the screen is slow
      shownMs_ = now;
      char line[64];
      snprintf(line, sizeof(line), "Checking note %u of %u...", static_cast<unsigned>(done + 1),
               static_cast<unsigned>(total));
      ui_.status(line);
    }
    return true;
  }

  std::string failure;  // the first thing that went wrong
  bool cancelled = false;

 private:
  String address(const std::string& path) const {
    String out = url_ + "/sync/";
    size_t from = 0;
    for (size_t i = 0; i <= path.size(); ++i) {
      if (i < path.size() && path[i] != '/') continue;
      out += xcore::urlEncode(path.substr(from, i - from)).c_str();
      if (i < path.size()) out += '/';
      from = i + 1;
    }
    return out;
  }
  bool cardFailed() {
    if (failure.empty()) failure = "The SD card could not be written. Check that it is seated and not full.";
    return false;
  }
  xcore::SyncStep stopForCard() {
    cardFailed();
    return xcore::SyncStep::Stop;
  }
  // A note the server will not take, or that has just changed there, waits for
  // the next sync; anything else would fail for every note after it too.
  xcore::SyncStep failed(const std::string& path, const net::Response& r) {
    const bool justThis = r.status == 400 || r.status == 404 || r.status == 409 || r.status == 413 || r.status == 422;
    Serial.printf("[chalet] %s: status %d\n", path.c_str(), r.status);
    if (justThis) return xcore::SyncStep::Later;
    if (failure.empty()) failure = failureText(r);
    return xcore::SyncStep::Stop;
  }

  Ui& ui_;
  String url_;
  String token_;
  Lines remote_;
  Lines base_;
  FsFile next_;
  std::vector<std::string> folders_;
  std::string folder_;
  FsFile dir_;
  std::string local_;  // the revision last asked for
  uint32_t shownMs_ = 0;
};

std::string count(int n, const char* what) { return std::to_string(n) + " " + what; }

}  // namespace

bool configured() {
  const storage::ChaletLogin login = storage::loadChaletLogin();
  return !login.url.empty() && !login.token.empty();
}

std::string setUp(const std::string& url, const std::string& token) {
  std::string base = url;
  while (!base.empty() && base.back() == '/') base.pop_back();
  if (base.compare(0, 8, "https://") != 0 || base.size() < 12) return "the address must start with https://";
  if (token.size() < 32) return "the token is too short";
  return storage::saveChaletLogin({base, token}) ? "" : "the settings storage could not be written";
}

void forget() { storage::saveChaletLogin({}); }

uint32_t lastSyncedAt() { return storage::chaletSyncedAt(); }

Result sync(Ui& ui, const std::vector<std::string>& recent) {
  Result res;
  res.title = "Sync did not finish";
  ui.status("Asking the chalet for its notes...");
  DeviceIo io(ui, storage::loadChaletLogin());
  if (!io.begin()) {
    SdMan.remove(kListPath);
    res.message = io.failure;
    return res;
  }
  net::closeConnections();  // its memory is needed while the lists are compared; reopened for the first note
  const xcore::SyncSummary sum = xcore::syncNotes(io);
  const bool recorded = io.finish(sum.listComplete && sum.recorded);
  net::closeConnections();
  if (!sum.listComplete) {
    res.message = "The list of notes did not arrive whole. Nothing was changed; try again.";
    return res;
  }

  std::string text = count(sum.uploaded, "sent, ") + count(sum.downloaded, "received.");
  if (sum.uploaded + sum.downloaded + sum.conflicts + sum.removed + sum.later == 0) text = "Everything is up to date.";
  if (sum.conflicts > 0) {
    text += "\n\n" + count(sum.conflicts, sum.conflicts == 1 ? "note" : "notes") +
            " had changed in both places. The chalet's text is in the note; what you wrote here is under "
            "All notes, conflicts.";
  }
  if (sum.removed > 0) {
    text += "\n\n" + count(sum.removed, sum.removed == 1 ? "note is" : "notes are") +
            " gone from the chalet. The copies here are under All notes, removed.";
  }
  if (sum.later > 0 && sum.finished) {
    text += "\n\n" + count(sum.later, sum.later == 1 ? "note" : "notes") + " could not be synced this time.";
  }
  if (!io.failure.empty()) {
    text = io.failure + "\n\n" + text;
  } else if (io.cancelled) {
    res.title = "Sync cancelled";
  } else if (!recorded) {
    text = "The record of this sync could not be written to the SD card.\n\n" + text;
  }
  res.message = text;
  res.ok = sum.finished && recorded;
  res.conflicts = sum.conflicts;
  const uint32_t now = storage::now();
  if (!res.ok || now == 0) return res;
  storage::setChaletSyncedAt(now);
  if (sum.later == 0) storage::setChaletPending(false);
  std::vector<storage::SyncRecord> records;
  for (const std::string& name : recent) {
    if (!xcore::isChaletName(name) || !storage::noteExists(name)) continue;
    const uint32_t words = storage::countWordsInFile(storage::notePath(name));
    if (words == 0) continue;  // blank: not sent
    storage::recordSaved(name, words, 0);  // the text may be the chalet's now; when it was saved here stays
    records.push_back({name, words, now});
  }
  storage::recordSynced(records);
  return res;
}

}  // namespace chalet

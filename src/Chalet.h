// Two-way sync of Mog notes with the chalet, through chalet-ui's device route.
// What is done with each note is decided in xcore/ChaletSync.h.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace chalet {

// Callbacks from the sync run into the UI.
struct Ui {
  virtual ~Ui() = default;
  virtual void status(const char* line) = 0;  // one line of progress
  virtual bool cancelled() = 0;               // polled between notes; true stops the sync
};

struct Result {
  bool ok = false;
  int conflicts = 0;
  std::string title;    // on failure
  std::string message;  // what to tell the user (always set)
};

// The address and token are kept in the chip's own storage, never on the card.
bool configured();
// "" if saved, else what is wrong. The address must be https.
std::string setUp(const std::string& url, const std::string& token);
void forget();
uint32_t lastSyncedAt();

// Wi-Fi must be connected and the clock set. `recent` names the notes whose
// word count and time of sync the menus show.
Result sync(Ui& ui, const std::vector<std::string>& recent);

}  // namespace chalet

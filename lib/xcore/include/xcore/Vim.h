// Vim keys for a plain-text note: normal, insert and visual modes over an Editor.
//
// Keys that are not Vim's (in insert mode, nearly all of them) are left to the
// caller, which calls settle() after acting on one. j and k go by lines on the
// screen, since a paragraph is one line of the file; operators and 0, ^, $, G
// go by lines of the file.
//
// Commands: h j k l w b e W B E 0 ^ $ gg G { } f F t T ; , n N, counts;
// d c y with those or with iw aw ip ap and i/a of quotes and brackets; dd cc yy
// D C Y x X s S r ~ J p P u Ctrl-R . i a I A o O v V; Ctrl-D/U/F/B; / and ?;
// :w :q :wq :x :<line>, ZZ. No registers, macros or marks.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

#include "xcore/Editor.h"
#include "xcore/HidKeyboard.h"
#include "xcore/TextBuffer.h"

namespace xcore {

class Vim {
 public:
  enum class Mode : uint8_t { Normal, Insert, Visual, VisualLine };
  // The most text one command may cut or copy. The undo history of a device
  // without PSRAM holds little more, and memory in one piece is as scarce.
  static constexpr size_t kMaxCut = 10 * 1024;

  struct Result {
    bool handled = false;
    bool edited = false;
    bool full = false;    // the note has no room for it
    bool jumped = false;  // moved by pages
    bool save = false;
    bool leave = false;
    const char* problem = nullptr;  // something to tell the user
  };

  Vim(Editor& editor, const TextBuffer& buf, std::string& clipboard) : ed_(editor), buf_(buf), reg_(clipboard) {}

  void reset();  // a note was opened: normal mode
  Result key(const KeyEvent& ev);
  void settle();  // something else moved the cursor, selected or edited

  Mode mode() const { return mode_; }
  bool visual() const { return mode_ == Mode::Visual || mode_ == Mode::VisualLine; }
  bool prompting() const { return prompt_ != 0; }
  // For the status bar: the mode and what is typed of a command, or the prompt.
  std::string label() const;

 private:
  enum class Parse : uint8_t { Done, More, Bad };
  struct Target {
    size_t from = 0;
    size_t to = 0;
    bool linewise = false;
    bool inclusive = false;
    bool motion = false;  // of an operator, rather than a text object or a selection
  };

  // Text.
  size_t lineStart(size_t p) const;
  size_t lineEnd(size_t p) const;
  size_t firstNonBlank(size_t p) const;
  size_t sameColumn(size_t line, size_t as) const;  // on the line at `line`, as far in as `as` is on its own
  size_t next(size_t p) const;
  size_t prev(size_t p) const;
  int classAt(size_t p, bool big) const;
  bool emptyLineAt(size_t p) const;
  size_t wordForward(size_t p, bool big, bool stopAtLineEnd) const;
  size_t wordBack(size_t p, bool big) const;
  size_t wordEnd(size_t p, bool big, bool stay) const;
  size_t paragraph(size_t p, bool forward) const;
  bool findChar(size_t from, char how, const std::string& what, int count, size_t& to) const;
  bool find(size_t from, bool forward, size_t& to) const;

  // Commands.
  Parse motion(const std::string& cmd, size_t& i, int count, bool counted, char op, size_t from, Target& t);
  bool object(char kind, char what, size_t at, Target& t) const;
  bool objects(char kind, char what, int count, size_t at, Target& t) const;
  Parse runNormal(const std::string& cmd, Result& r);
  Parse runVisual(const std::string& cmd, Result& r);
  void operate(char op, Target t, Result& r);
  bool yank(size_t a, size_t b, bool linewise, Result& r);
  void erase(size_t a, size_t b, Result& r);
  void replace(size_t a, size_t b, const std::string& text, Result& r);
  void put(bool after, int count, Result& r);
  void join(size_t at, int lines, Result& r);
  void swapCase(size_t a, size_t b, Result& r);
  void repeat(Result& r);
  void runPrompt(Result& r);
  void enterInsert(size_t at);
  void leaveInsert();
  void leaveVisual(size_t at);
  void clamp();
  void showSelection();

  Editor& ed_;
  const TextBuffer& buf_;
  std::string& reg_;
  size_t regLines_ = 0;  // size of reg_ when whole lines were put in it, else 0
  Mode mode_ = Mode::Normal;
  std::string cmd_;  // keys of a command not yet complete
  char prompt_ = 0;  // ':', '/' or '?'
  std::string promptText_;
  std::string search_;
  bool searchForward_ = true;
  char charHow_ = 0;  // the last f, F, t or T
  std::string charWhat_;
  size_t anchor_ = 0;  // visual mode: where it began, and the character it is at
  size_t head_ = 0;
  // For ".": the last change, and what was typed in insert mode after it.
  std::string lastCmd_;
  std::string lastInsert_;
  std::string typed_;
  bool typedWhole_ = false;  // typed_ is all that was done in this insert mode
};

}  // namespace xcore

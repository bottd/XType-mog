#include "xcore/Vim.h"

#include <algorithm>
#include <cstdlib>
#include <utility>

namespace xcore {

namespace {

constexpr int kMaxCount = 9999;
constexpr size_t kMaxTyped = 1024;
constexpr const char* kTooMuch = "That is more text than can be cut or copied at once.";

bool continuation(char c) { return (static_cast<unsigned char>(c) & 0xC0) == 0x80; }
char low(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; }

// Reads a count at `i`; a leading 0 is a motion, not a count.
int readCount(const std::string& s, size_t& i, bool& counted) {
  int n = 0;
  counted = false;
  while (i < s.size() && s[i] >= (counted ? '0' : '1') && s[i] <= '9') {
    n = std::min(kMaxCount, n * 10 + (s[i++] - '0'));
    counted = true;
  }
  return counted ? n : 1;
}

// The character that starts at `i`, whole.
std::string charAt(const std::string& s, size_t i) {
  size_t to = i + 1;
  while (to < s.size() && continuation(s[to])) ++to;
  return s.substr(i, to - i);
}

}  // namespace

void Vim::reset() {
  mode_ = Mode::Normal;
  ed_.endUndoGroup();
  cmd_.clear();
  prompt_ = 0;
  promptText_.clear();
  clamp();
}

std::string Vim::label() const {
  if (prompt_) return prompt_ + promptText_ + "_";
  const char* name = mode_ == Mode::Insert ? "INSERT" : mode_ == Mode::Normal ? "NORMAL" : "VISUAL";
  return cmd_.empty() ? name : std::string(name) + " " + cmd_;
}

// --- Text -------------------------------------------------------------------------

size_t Vim::lineStart(size_t p) const {
  while (p > 0 && buf_.at(p - 1) != '\n') --p;
  return p;
}
size_t Vim::lineEnd(size_t p) const {
  while (p < buf_.size() && buf_.at(p) != '\n') ++p;
  return p;
}
size_t Vim::firstNonBlank(size_t p) const {
  size_t at = lineStart(p);
  while (at < buf_.size() && (buf_.at(at) == ' ' || buf_.at(at) == '\t')) ++at;
  return at;
}
size_t Vim::sameColumn(size_t line, size_t as) const {
  size_t p = lineStart(line);
  for (size_t q = lineStart(as); q < as && p < lineEnd(line); q = next(q)) p = next(p);
  return p > lineStart(p) && p == lineEnd(p) ? prev(p) : p;
}
size_t Vim::next(size_t p) const {
  if (p < buf_.size()) ++p;
  while (p < buf_.size() && continuation(buf_.at(p))) ++p;
  return p;
}
size_t Vim::prev(size_t p) const {
  if (p > 0) --p;
  while (p > 0 && continuation(buf_.at(p))) --p;
  return p;
}

// 0 blank, 1 word, 2 punctuation (a word too for W, B and E).
int Vim::classAt(size_t p, bool big) const {
  const char c = buf_.at(p);
  if (c == ' ' || c == '\t' || c == '\n') return 0;
  const char l = low(c);
  const bool word = (l >= 'a' && l <= 'z') || (c >= '0' && c <= '9') || c == '_' || (static_cast<unsigned char>(c) & 0x80);
  return word || big ? 1 : 2;
}
bool Vim::emptyLineAt(size_t p) const {
  return p < buf_.size() && buf_.at(p) == '\n' && (p == 0 || buf_.at(p - 1) == '\n');
}

size_t Vim::wordForward(size_t p, bool big, bool stopAtLineEnd) const {
  const size_t size = buf_.size();
  if (p >= size) return size;
  const int kind = classAt(p, big);
  if (kind == 0) {
    p = next(p);
  } else {
    while (p < size && classAt(p, big) == kind) p = next(p);
    if (stopAtLineEnd && p == lineEnd(p)) return p;
  }
  while (p < size && classAt(p, big) == 0 && !emptyLineAt(p)) p = next(p);
  return p;
}
size_t Vim::wordBack(size_t p, bool big) const {
  if (p == 0) return 0;
  p = prev(p);
  while (p > 0 && classAt(p, big) == 0 && !emptyLineAt(p)) p = prev(p);
  if (classAt(p, big) == 0) return p;
  while (p > 0 && classAt(prev(p), big) == classAt(p, big)) p = prev(p);
  return p;
}
size_t Vim::wordEnd(size_t p, bool big, bool stay) const {
  const size_t size = buf_.size();
  if (p >= size) return size;
  if (!stay) p = next(p);
  while (p < size && classAt(p, big) == 0) p = next(p);
  if (p >= size) return size > 0 ? prev(size) : 0;
  while (next(p) < size && classAt(next(p), big) == classAt(p, big)) p = next(p);
  return p;
}

// The blank line after or before this paragraph, or the end or start of the note.
size_t Vim::paragraph(size_t p, bool forward) const {
  if (forward) {
    while (p < buf_.size() && emptyLineAt(p)) ++p;
    while (p < buf_.size() && !emptyLineAt(p)) ++p;
  } else {
    while (p > 0 && (emptyLineAt(p) || buf_.at(p - 1) == '\n')) --p;
    while (p > 0 && !emptyLineAt(p)) --p;
  }
  return p;
}

bool Vim::findChar(size_t from, char how, const std::string& what, int count, size_t& to) const {
  const bool forward = how == 'f' || how == 't';
  const size_t start = lineStart(from);
  const size_t end = lineEnd(from);
  size_t p = from;
  for (; count > 0; --count) {
    for (;;) {
      if (forward ? next(p) >= end : p <= start) return false;
      p = forward ? next(p) : prev(p);
      size_t k = 0;
      while (k < what.size() && p + k < end && buf_.at(p + k) == what[k]) ++k;
      if (k == what.size()) break;
    }
  }
  to = how == 't' ? prev(p) : how == 'T' ? next(p) : p;
  return true;
}

// The next match of the search, going round at the ends. A search with no
// capitals finds either.
bool Vim::find(size_t from, bool forward, size_t& to) const {
  const size_t size = buf_.size();
  if (search_.empty() || search_.size() > size) return false;
  const bool exact = std::any_of(search_.begin(), search_.end(), [](char c) { return c != low(c); });
  size_t p = from;
  for (size_t tried = 0; tried <= size; ++tried) {
    p = forward ? (p >= size ? 0 : p + 1) : (p == 0 ? size : p - 1);
    size_t k = 0;
    while (k < search_.size() && p + k < size &&
           (exact ? buf_.at(p + k) == search_[k] : low(buf_.at(p + k)) == search_[k])) {
      ++k;
    }
    if (k == search_.size()) {
      to = p;
      return true;
    }
  }
  return false;
}

// --- Motions ----------------------------------------------------------------------

Vim::Parse Vim::motion(const std::string& cmd, size_t& i, int count, bool counted, char op, size_t from, Target& t) {
  const size_t size = buf_.size();
  const char c = cmd[i++];
  t = {from, from};
  auto lineNumber = [&](int n) {
    size_t p = 0;
    while (--n > 0 && lineEnd(p) < size) p = lineEnd(p) + 1;
    return p;
  };
  auto lines = [&](size_t to) {
    t.linewise = true;
    t.to = op ? to : sameColumn(to, from);
    return Parse::Done;
  };
  switch (c) {
    case 'h':
      while (count-- > 0 && t.to > lineStart(from)) t.to = prev(t.to);
      return Parse::Done;
    case 'l':
    case ' ':
      while (count-- > 0 && t.to < lineEnd(from)) t.to = next(t.to);
      return Parse::Done;
    case 'j':
    case 'k':
      // With an operator; on their own they go by lines on the screen.
      while (count-- > 0) {
        if (c == 'j' ? lineEnd(t.to) >= size : lineStart(t.to) == 0) {
          if (t.to == from) return Parse::Bad;
          break;
        }
        t.to = c == 'j' ? lineEnd(t.to) + 1 : lineStart(t.to) - 1;
      }
      t.linewise = true;
      return Parse::Done;
    case 'w':
    case 'W':
      if (op == 'c' && from < size && classAt(from, c == 'W') != 0) {
        for (int n = 0; n < count; ++n) t.to = wordEnd(t.to, c == 'W', n == 0);
        t.inclusive = true;
        return Parse::Done;
      }
      // An operator does not take the line break after the last word with it.
      while (count-- > 0) t.to = wordForward(t.to, c == 'W', op != 0 && count == 0);
      return Parse::Done;
    case 'b':
    case 'B':
      while (count-- > 0) {
        if (t.to == 0 && op) return Parse::Bad;
        t.to = wordBack(t.to, c == 'B');
      }
      return Parse::Done;
    case 'e':
    case 'E':
      while (count-- > 0) t.to = wordEnd(t.to, c == 'E', false);
      t.inclusive = true;
      return Parse::Done;
    case '0':
      t.to = lineStart(from);
      return Parse::Done;
    case '^':
      t.to = firstNonBlank(from);
      return Parse::Done;
    case '$':
      while (--count > 0 && lineEnd(t.to) < size) t.to = lineEnd(t.to) + 1;
      t.to = lineEnd(t.to);
      return Parse::Done;
    case 'G':
      return lines(counted ? lineNumber(count) : lineStart(size));
    case 'g':
      if (i >= cmd.size()) return Parse::More;
      if (cmd[i] != 'g') return Parse::Bad;
      ++i;
      return lines(lineNumber(counted ? count : 1));
    case '{':
    case '}':
      while (count-- > 0) {
        if (op && t.to == (c == '}' ? size : 0)) return Parse::Bad;
        t.to = paragraph(t.to, c == '}');
      }
      return Parse::Done;
    case 'f':
    case 'F':
    case 't':
    case 'T':
      if (i >= cmd.size()) return Parse::More;
      charHow_ = c;
      charWhat_ = charAt(cmd, i);
      i += charWhat_.size();
      t.inclusive = c == 'f' || c == 't';
      return findChar(from, c, charWhat_, count, t.to) ? Parse::Done : Parse::Bad;
    case ';':
    case ',': {
      if (!charHow_) return Parse::Bad;
      const bool upper = charHow_ < 'a';
      const char how = c == ';' ? charHow_ : static_cast<char>(upper ? charHow_ + 32 : charHow_ - 32);
      t.inclusive = how == 'f' || how == 't';
      return findChar(from, how, charWhat_, count, t.to) ? Parse::Done : Parse::Bad;
    }
    case 'n':
    case 'N':
      while (count-- > 0) {
        if (!find(t.to, (c == 'n') == searchForward_, t.to)) return Parse::Bad;
      }
      return Parse::Done;
    default:
      return Parse::Bad;
  }
}

bool Vim::object(char kind, char what, size_t at, Target& t) const {
  const size_t size = buf_.size();
  const bool around = kind == 'a';
  if (at >= size) return false;
  t = {at, at};
  if (what == 'w' || what == 'W') {
    const bool big = what == 'W';
    const size_t start = lineStart(at);
    const size_t end = lineEnd(at);
    if (at == end) return false;
    const int cls = classAt(at, big);
    while (t.from > start && classAt(prev(t.from), big) == cls) t.from = prev(t.from);
    while (t.to < end && classAt(t.to, big) == cls) t.to = next(t.to);
    if (!around) return true;
    const size_t bare = t.to;
    if (cls == 0) {
      const int word = t.to < end ? classAt(t.to, big) : 0;
      while (t.to < end && classAt(t.to, big) == word) t.to = next(t.to);
    } else {
      while (t.to < end && classAt(t.to, big) == 0) t.to = next(t.to);
      if (t.to == bare) {
        while (t.from > start && classAt(prev(t.from), big) == 0) t.from = prev(t.from);
      }
    }
    return true;
  }
  if (what == 'p') {
    const bool blank = emptyLineAt(at);
    auto same = [&](size_t p) { return emptyLineAt(p) == blank; };
    t.from = lineStart(at);
    while (t.from > 0 && same(lineStart(t.from - 1))) t.from = lineStart(t.from - 1);
    t.to = lineStart(at);
    while (lineEnd(t.to) + 1 < size && same(lineEnd(t.to) + 1)) t.to = lineEnd(t.to) + 1;
    if (around) {
      while (lineEnd(t.to) + 1 < size && emptyLineAt(lineEnd(t.to) + 1) != blank) t.to = lineEnd(t.to) + 1;
    }
    t.linewise = true;
    return true;
  }
  char open = what;
  char close = what;
  switch (what) {
    case '"':
    case '\'':
    case '`':
      break;
    case '(':
    case ')':
    case 'b':
      open = '(', close = ')';
      break;
    case '[':
    case ']':
      open = '[', close = ']';
      break;
    case '{':
    case '}':
    case 'B':
      open = '{', close = '}';
      break;
    case '<':
    case '>':
      open = '<', close = '>';
      break;
    default:
      return false;
  }
  size_t a = 0;
  size_t b = 0;
  if (open == close) {
    // The pair on this line that the cursor is in, or else the next one.
    const size_t end = lineEnd(at);
    bool found = false;
    for (size_t p = lineStart(at); p < end && !found; ++p) {
      if (buf_.at(p) != open) continue;
      a = p;
      for (b = p + 1; b < end && buf_.at(b) != close;) ++b;
      if (b >= end) return false;
      found = b >= at;
      p = b;
    }
    if (!found) return false;
  } else {
    int depth = 0;
    a = at;
    bool found = false;
    for (;; --a) {
      if (buf_.at(a) == close && a != at) ++depth;
      if (buf_.at(a) == open && depth-- == 0) found = true;
      if (found || a == 0) break;
    }
    // Not in one: the next, as Neovim does.
    for (size_t p = at; !found && p < size; ++p) {
      if (buf_.at(p) == open) a = p, found = true;
    }
    if (!found) return false;
    depth = 0;
    for (b = a + 1; b < size && (buf_.at(b) != close || depth > 0); ++b) {
      if (buf_.at(b) == open) ++depth;
      if (buf_.at(b) == close) --depth;
    }
    if (b >= size) return false;
  }
  t.from = around ? a : a + 1;
  t.to = around ? b + 1 : b;
  return true;
}

// A count takes that many, one after another.
bool Vim::objects(char kind, char what, int count, size_t at, Target& t) const {
  if (!object(kind, what, at, t)) return false;
  const bool chain = what == 'w' || what == 'W' || what == 'p';
  if (!chain && count > 1) return false;
  while (--count > 0) {
    const size_t after = t.linewise ? lineEnd(t.to) + 1 : t.to;
    Target more;
    if (after >= buf_.size() || !object(kind, what, after, more)) return false;
    t.to = more.to;
  }
  return true;
}

// --- Changes ----------------------------------------------------------------------

bool Vim::yank(size_t a, size_t b, bool linewise, Result& r) {
  if (b - a > kMaxCut) {
    r.problem = kTooMuch;
    return false;
  }
  std::string text(b - a, '\0');
  if (b > a) buf_.copy(a, b - a, &text[0]);
  if (linewise && (text.empty() || text.back() != '\n')) text.push_back('\n');
  reg_ = std::move(text);
  regLines_ = linewise ? reg_.size() : 0;
  return true;
}

void Vim::erase(size_t a, size_t b, Result& r) {
  ed_.moveTo(a);
  if (b <= a) return;
  ed_.moveTo(b, true);
  if (ed_.del()) r.edited = true;
}

// One step to undo.
void Vim::replace(size_t a, size_t b, const std::string& text, Result& r) {
  if (text.empty()) return erase(a, b, r);
  ed_.moveTo(a);
  if (b > a) ed_.moveTo(b, true);
  if (ed_.insert(text.data(), text.size())) {
    r.edited = true;
  } else {
    ed_.moveTo(a);
    r.full = true;
  }
}

void Vim::operate(char op, Target t, Result& r) {
  size_t a = std::min(t.from, t.to);
  size_t b = std::max(t.from, t.to);
  if (t.motion && !t.linewise && !t.inclusive && b > a && b == lineStart(b)) {
    // Ending at the start of a line, it leaves that line's break; beginning at
    // or before the text of its own line, it takes whole lines.
    --b;
    if (a <= firstNonBlank(a)) {
      t.linewise = true;
      t.to = t.from <= a ? b : a;
      if (t.from > a) t.from = b;
    }
  }
  if (t.linewise) {
    a = lineStart(a);
    b = lineEnd(b);
    const bool last = b >= buf_.size();
    size_t column = 0;
    for (size_t q = lineStart(ed_.cursor()); q < ed_.cursor(); q = next(q)) ++column;
    if (!yank(a, last ? b : b + 1, true, r)) return;
    if (op == 'y') {
      const size_t at = ed_.cursor();
      if (t.from != at) {
        ed_.moveTo(a);  // a text object or a selection
      } else if (t.to < t.from) {
        ed_.moveTo(sameColumn(a, at));
      }
    } else if (op == 'c') {
      erase(a, b, r);
      enterInsert(a);
    } else {
      // The last line goes with the line break before it.
      erase(last && a > 0 ? a - 1 : a, last ? b : b + 1, r);
      ed_.moveTo(last && a > 0 ? lineStart(buf_.size()) : std::min(a, buf_.size()));
      if (column > 0) {
        size_t p = ed_.cursor();
        const size_t end = lineEnd(p);
        for (size_t k = 0; k < column && next(p) < end; ++k) p = next(p);
        ed_.moveTo(std::min(p, end));
      }
    }
    return;
  }
  if (t.inclusive) b = next(b);
  if (b > a || op == 'c') {
    if (b > a && !yank(a, b, false, r)) return;
    if (op == 'y') {
      ed_.moveTo(a);
    } else {
      erase(a, b, r);
      if (op == 'c') enterInsert(a);
    }
  }
}

void Vim::put(bool after, int count, Result& r) {
  if (reg_.empty()) return;
  const bool lines = regLines_ != 0 && regLines_ == reg_.size() && reg_.back() == '\n';
  const size_t at = ed_.cursor();
  for (; count > 0 && !r.full; --count) {
    if (lines) {
      const size_t end = lineEnd(at);
      const bool atEnd = after && end >= buf_.size();
      const size_t to = !after ? lineStart(at) : atEnd ? end : end + 1;
      replace(to, to, atEnd ? "\n" + reg_.substr(0, reg_.size() - 1) : reg_, r);
      if (!r.full) ed_.moveTo(firstNonBlank(atEnd ? to + 1 : to));
    } else {
      const size_t to = after && at < lineEnd(at) ? next(at) : at;
      if (reg_.size() * static_cast<size_t>(count) > kMaxCut && count > 1) {
        r.problem = kTooMuch;
        return;
      }
      std::string text;
      while (count-- > 0) text += reg_;
      replace(to, to, text, r);
      if (!r.full) ed_.moveTo(prev(to + text.size()));
      return;
    }
  }
}

void Vim::join(size_t at, int lines, Result& r) {
  while (lines-- > 0) {
    const size_t end = lineEnd(at);
    if (end >= buf_.size()) return;
    size_t to = end + 1;
    while (to < buf_.size() && (buf_.at(to) == ' ' || buf_.at(to) == '\t')) ++to;
    const bool bare = end == lineStart(at) || buf_.at(end - 1) == ' ' || to == lineEnd(to);
    if (bare) {
      erase(end, to, r);
    } else {
      replace(end, to, " ", r);
    }
    ed_.moveTo(end);
  }
}

void Vim::swapCase(size_t a, size_t b, Result& r) {
  if (b <= a) return;
  if (b - a > kMaxCut) {
    r.problem = kTooMuch;
    return;
  }
  std::string text(b - a, '\0');
  buf_.copy(a, b - a, &text[0]);
  for (char& c : text) {
    const char l = low(c);
    if (l >= 'a' && l <= 'z') c = static_cast<char>(c ^ 32);
  }
  replace(a, b, text, r);
}

// --- Modes ------------------------------------------------------------------------

void Vim::enterInsert(size_t at) {
  ed_.moveTo(at);
  mode_ = Mode::Insert;
  typed_.clear();
  typedWhole_ = true;
}

void Vim::leaveInsert() {
  mode_ = Mode::Normal;
  ed_.endUndoGroup();
  lastInsert_ = typedWhole_ ? std::move(typed_) : std::string();
  typed_.clear();
  const size_t at = ed_.selStart();
  ed_.moveTo(at > lineStart(at) ? prev(at) : at);
}

void Vim::leaveVisual(size_t at) {
  mode_ = Mode::Normal;
  ed_.moveTo(std::min(at, buf_.size()));
}

// In normal mode the cursor is on a character, not after the last one of a line.
void Vim::clamp() {
  const size_t at = ed_.cursor();
  if (!ed_.hasSelection() && at > lineStart(at) && at == lineEnd(at)) ed_.moveTo(prev(at), false, true);
}

void Vim::showSelection() {
  const size_t size = buf_.size();
  anchor_ = std::min(anchor_, size);
  head_ = std::min(head_, size);
  size_t a = std::min(anchor_, head_);
  size_t b = std::max(anchor_, head_);
  if (mode_ == Mode::VisualLine) {
    a = lineStart(a);
    b = std::min(lineEnd(b) + 1, size);
  } else {
    b = next(b);
  }
  const bool forward = head_ >= anchor_;
  ed_.moveTo(forward ? a : b, false, true);
  ed_.moveTo(forward ? b : a, true, true);
}

void Vim::settle() {
  if (mode_ == Mode::Insert) return;
  if (!ed_.hasSelection()) {
    mode_ = Mode::Normal;
    clamp();
  } else if (mode_ == Mode::Normal) {
    // Selected some other way (Cmd+A, Shift and an arrow): go on from there.
    mode_ = Mode::Visual;
    const bool forward = ed_.cursor() == ed_.selEnd();
    anchor_ = forward ? ed_.selStart() : prev(ed_.selEnd());
    head_ = forward ? prev(ed_.selEnd()) : ed_.selStart();
    cmd_.clear();
  }
}

// --- Normal mode --------------------------------------------------------------------

Vim::Parse Vim::runNormal(const std::string& cmd, Result& r) {
  size_t i = 0;
  bool counted = false;
  int count = readCount(cmd, i, counted);
  if (i >= cmd.size()) return Parse::More;
  const char c = cmd[i];
  const size_t at = ed_.cursor();
  const size_t end = lineEnd(at);
  auto ahead = [&](int n) {
    size_t p = at;
    while (n-- > 0 && p < end) p = next(p);
    return p;
  };

  if (c == 'd' || c == 'c' || c == 'y') {
    if (++i >= cmd.size()) return Parse::More;
    bool again = false;
    const int second = readCount(cmd, i, again);
    if (i >= cmd.size()) return Parse::More;
    count = std::min(kMaxCount, count * second);
    Target t;
    if (cmd[i] == c) {
      t = {at, at, true};
      if (count > 1 && end >= buf_.size()) return Parse::Bad;
      while (--count > 0 && lineEnd(t.to) < buf_.size()) t.to = lineEnd(t.to) + 1;
    } else if (cmd[i] == 'i' || cmd[i] == 'a') {
      if (i + 1 >= cmd.size()) return Parse::More;
      if (!objects(cmd[i], cmd[i + 1], count, at, t)) return Parse::Bad;
    } else {
      const Parse p = motion(cmd, i, count, counted || again, c, at, t);
      if (p != Parse::Done) return p;
      t.motion = true;
    }
    operate(c, t, r);
    return Parse::Done;
  }

  switch (c) {
    case 'j':
    case 'k':
      while (count-- > 0) c == 'j' ? ed_.down() : ed_.up();
      return Parse::Done;
    case 'g':
      if (i + 1 < cmd.size() && (cmd[i + 1] == 'j' || cmd[i + 1] == 'k')) {
        while (count-- > 0) cmd[i + 1] == 'j' ? ed_.down() : ed_.up();
        return Parse::Done;
      }
      break;
    case 'i':
      enterInsert(at);
      return Parse::Done;
    case 'a':
      enterInsert(ahead(1));
      return Parse::Done;
    case 'I':
      enterInsert(firstNonBlank(at));
      return Parse::Done;
    case 'A':
      enterInsert(end);
      return Parse::Done;
    case 'o':
    case 'O': {
      const size_t to = c == 'o' ? end : lineStart(at);
      replace(to, to, "\n", r);
      if (!r.full) enterInsert(c == 'o' ? to + 1 : to);
      return Parse::Done;
    }
    case 'x':
      operate('d', {at, ahead(count)}, r);
      return Parse::Done;
    case 'X': {
      size_t p = at;
      while (count-- > 0 && p > lineStart(at)) p = prev(p);
      operate('d', {p, at}, r);
      return Parse::Done;
    }
    case 's':
      operate('c', {at, ahead(count)}, r);
      return Parse::Done;
    case 'S':
      return runNormal((counted ? std::to_string(count) : "") + "cc", r);
    case 'D':
      operate('d', {at, end}, r);
      return Parse::Done;
    case 'C':
      operate('c', {at, end}, r);
      return Parse::Done;
    case 'Y':  // as Neovim has it: to the end of the line
      operate('y', {at, end}, r);
      return Parse::Done;
    case 'r': {
      if (i + 1 >= cmd.size()) return Parse::More;
      size_t p = at;
      const std::string one = charAt(cmd, i + 1);
      std::string text;
      for (int n = 0; n < count; ++n) {
        if (p >= end) return Parse::Bad;
        p = next(p);
        text += one;
      }
      replace(at, p, text, r);
      if (!r.full) ed_.moveTo(prev(at + text.size()));
      return Parse::Done;
    }
    case '~': {
      const size_t to = ahead(count);
      swapCase(at, to, r);
      return Parse::Done;
    }
    case 'J':
      join(at, std::max(1, count - 1), r);
      return Parse::Done;
    case 'p':
    case 'P':
      put(c == 'p', count, r);
      return Parse::Done;
    case 'u':
      while (count-- > 0 && ed_.undo()) r.edited = true;
      return Parse::Done;
    case '.':
      repeat(r);
      return Parse::Done;
    case 'v':
    case 'V':
      if (buf_.size() == 0) return Parse::Bad;
      mode_ = c == 'v' ? Mode::Visual : Mode::VisualLine;
      anchor_ = head_ = at;
      showSelection();
      return Parse::Done;
    case ':':
    case '/':
    case '?':
      prompt_ = c;
      promptText_.clear();
      return Parse::Done;
    case 'Z':
      if (i + 1 >= cmd.size()) return Parse::More;
      if (cmd[i + 1] != 'Z') return Parse::Bad;
      r.leave = true;
      return Parse::Done;
    default:
      break;
  }
  Target t;
  const Parse p = motion(cmd, i, count, counted, 0, at, t);
  if (p == Parse::Done) ed_.moveTo(t.to);
  return p;
}

void Vim::repeat(Result& r) {
  if (lastCmd_.empty()) return;
  const std::string cmd = lastCmd_;
  const std::string typed = lastInsert_;
  runNormal(cmd, r);
  if (mode_ != Mode::Insert) return;
  for (size_t i = 0; i < typed.size() && !r.full;) {
    if (typed[i] == '\b') {
      if (ed_.backspace()) r.edited = true;
      ++i;
      continue;
    }
    size_t to = i;
    while (to < typed.size() && typed[to] != '\b') ++to;
    if (ed_.insert(typed.data() + i, to - i)) {
      r.edited = true;
    } else {
      r.full = true;
    }
    i = to;
  }
  typed_ = typed;
  leaveInsert();
}

// --- Visual mode --------------------------------------------------------------------

Vim::Parse Vim::runVisual(const std::string& cmd, Result& r) {
  size_t i = 0;
  bool counted = false;
  int count = readCount(cmd, i, counted);
  if (i >= cmd.size()) return Parse::More;
  const char c = cmd[i];
  const bool lines = mode_ == Mode::VisualLine;
  const size_t a = ed_.selStart();
  const size_t b = ed_.selEnd();
  auto change = [&](char op) {
    const Target t = lines ? Target{a, b > a ? b - 1 : b, true} : Target{a, b};
    if (b - a > kMaxCut) {
      r.problem = kTooMuch;  // still selected
      return;
    }
    leaveVisual(lines && op != 'y' ? head_ : a);
    operate(op, t, r);
  };
  switch (c) {
    case 'd':
    case 'x':
      change('d');
      return Parse::Done;
    case 'c':
    case 's':
      change('c');
      return Parse::Done;
    case 'y':
      change('y');
      return Parse::Done;
    case 'p':
    case 'P': {
      std::string text = reg_;
      const bool whole = !text.empty() && regLines_ != 0 && regLines_ == reg_.size();
      if (!yank(a, b, lines, r)) return Parse::Done;  // what is replaced can be put elsewhere
      if (whole && !lines) text.insert(0, 1, '\n');
      if (lines && (text.empty() || text.back() != '\n') && b > 0 && buf_.at(b - 1) == '\n') text.push_back('\n');
      leaveVisual(a);
      replace(a, b, text, r);
      if (!r.full) ed_.moveTo(a);
      return Parse::Done;
    }
    case '~':
      leaveVisual(a);
      swapCase(a, b, r);
      if (!r.full) ed_.moveTo(a);
      return Parse::Done;
    case 'J': {
      int n = 0;
      for (size_t p = a; p + 1 < b; ++p) n += buf_.at(p) == '\n' ? 1 : 0;
      leaveVisual(a);
      join(a, std::max(1, n), r);
      return Parse::Done;
    }
    case 'o':
      std::swap(anchor_, head_);
      showSelection();
      return Parse::Done;
    case 'v':
    case 'V': {
      const Mode want = c == 'v' ? Mode::Visual : Mode::VisualLine;
      if (mode_ == want) {
        leaveVisual(head_);
      } else {
        mode_ = want;
        showSelection();
      }
      return Parse::Done;
    }
    case ':':
    case '/':
    case '?':
      prompt_ = c;
      promptText_.clear();
      return Parse::Done;
    case 'i':
    case 'a': {
      if (i + 1 >= cmd.size()) return Parse::More;
      Target t;
      if (!objects(c, cmd[i + 1], count, head_, t)) return Parse::Bad;
      if (t.to <= t.from && !t.linewise) return Parse::Bad;
      mode_ = t.linewise ? Mode::VisualLine : Mode::Visual;
      anchor_ = t.from;
      head_ = t.linewise ? t.to : prev(t.to);
      showSelection();
      return Parse::Done;
    }
    default:
      break;
  }
  if (c == 'j' || c == 'k' || (c == 'g' && i + 1 < cmd.size() && (cmd[i + 1] == 'j' || cmd[i + 1] == 'k'))) {
    const bool down = c == 'j' || (c == 'g' && cmd[i + 1] == 'j');
    ed_.moveTo(head_, false, true);
    while (count-- > 0) down ? ed_.down() : ed_.up();
    head_ = ed_.cursor();
  } else {
    Target t;
    const Parse p = motion(cmd, i, count, counted, 0, head_, t);
    if (p != Parse::Done) return p;
    head_ = t.to;
  }
  showSelection();
  return Parse::Done;
}

// --- The prompt -----------------------------------------------------------------------

void Vim::runPrompt(Result& r) {
  const char kind = prompt_;
  const std::string text = std::move(promptText_);
  prompt_ = 0;
  promptText_.clear();
  if (kind != ':') {
    if (!text.empty()) search_ = text;
    searchForward_ = kind == '/';
    size_t to = 0;
    if (!find(visual() ? head_ : ed_.cursor(), searchForward_, to)) {
      r.problem = "Nothing in this note matches.";
    } else if (visual()) {
      head_ = to;
      showSelection();
    } else {
      ed_.moveTo(to);
    }
    return;
  }
  if (text.empty()) return;
  if (text.find_first_not_of("0123456789") == std::string::npos) {
    if (visual()) leaveVisual(head_);
    runNormal((text == "0" ? "1" : text.substr(std::min(text.find_first_not_of('0'), text.size() - 1))) + "G", r);
  } else if (text == "w" || text == "w!") {
    r.save = true;
  } else if (text == "q" || text == "q!" || text == "wq" || text == "wq!" || text == "x") {
    r.save = r.leave = true;  // notes are always saved
  } else {
    r.problem = "Not a command here. There is :w, :q, :wq, :x and :<line number>.";
  }
}

// --- Keys --------------------------------------------------------------------------------

Vim::Result Vim::key(const KeyEvent& ev) {
  Result r;
  const bool escape = ev.key == Key::Escape || (ev.key == Key::Char && ev.ctrl && ev.ch == '[');
  char utf8[4];
  const size_t n = ev.key == Key::Char && !ev.ctrl && !ev.alt ? keyEventUtf8(ev, utf8) : 0;

  if (prompt_) {
    if (n == 0 && !escape && ev.key != Key::Enter && ev.key != Key::Backspace) return r;
    r.handled = true;
    if (n > 0) {
      if (promptText_.size() < 60) promptText_.append(utf8, n);
    } else if (ev.key == Key::Enter) {
      runPrompt(r);
    } else if (escape || promptText_.empty()) {
      prompt_ = 0;
      promptText_.clear();
    } else {
      size_t to = promptText_.size() - 1;
      while (to > 0 && continuation(promptText_[to])) --to;
      promptText_.resize(to);
    }
    if (mode_ == Mode::Normal) clamp();
    return r;
  }

  if (mode_ == Mode::Insert) {
    if (escape) {
      r.handled = true;
      leaveInsert();
    } else if (ev.key == Key::Char && ev.ctrl && low(ev.ch) == 'w') {
      r.handled = true;
      typedWhole_ = false;
      r.edited = ed_.deleteWordBack();
    } else if (ed_.hasSelection()) {
      typedWhole_ = false;
    } else if (n > 0) {
      typed_.append(utf8, n);
    } else if (ev.key == Key::Enter) {
      typed_.push_back('\n');
    } else if (ev.key == Key::Tab) {
      typed_.append("    ");
    } else if (ev.key == Key::Backspace && !ev.ctrl && !ev.alt) {
      typed_.push_back('\b');
    } else {
      typedWhole_ = false;
    }
    if (typed_.size() > kMaxTyped) {
      typed_.clear();
      typed_.shrink_to_fit();
      typedWhole_ = false;
    }
    return r;
  }

  if (escape) {
    r.handled = true;
    if (cmd_.empty() && visual()) leaveVisual(head_);
    cmd_.clear();
    clamp();
    return r;
  }

  if (ev.key == Key::Char && ev.ctrl && !ev.shift && !ev.alt) {
    const char c = low(ev.ch);
    if (c == 'r') {
      r.handled = true;
      if (!visual()) r.edited = ed_.redo();
    } else if (c == 'd' || c == 'u' || c == 'f' || c == 'b') {
      r.handled = r.jumped = true;
      if (visual()) ed_.moveTo(head_, false, true);
      for (int k = c == 'f' || c == 'b' ? 2 : 1; k > 0; --k) c == 'd' || c == 'f' ? ed_.pageDown() : ed_.pageUp();
      if (visual()) {
        head_ = ed_.cursor();
        showSelection();
      }
    }
    if (r.handled) {
      cmd_.clear();
      if (!visual()) clamp();
    }
    return r;
  }

  std::string keys;
  if (n > 0) {
    keys.assign(utf8, n);
  } else if (!ev.ctrl && !ev.alt && !(ev.shift && !visual())) {
    switch (ev.key) {
      case Key::Left:
      case Key::Backspace:
        keys = "h";
        break;
      case Key::Right:
        keys = "l";
        break;
      case Key::Up:
        keys = "k";
        break;
      case Key::Down:
      case Key::Enter:
        keys = "j";
        break;
      case Key::Home:
        keys = "0";
        break;
      case Key::End:
        keys = "$";
        break;
      case Key::Delete:
        keys = "x";
        break;
      default:
        break;
    }
  }
  if (keys.empty()) {
    r.handled = ev.key == Key::Tab || ev.key == Key::Enter || ev.key == Key::Backspace || ev.key == Key::Delete;
    cmd_.clear();
    return r;
  }

  r.handled = true;
  cmd_ += keys;
  const std::string cmd = cmd_;
  const bool wasVisual = visual();
  ed_.beginUndoGroup();
  const Parse p = wasVisual ? runVisual(cmd, r) : runNormal(cmd, r);
  if (mode_ != Mode::Insert) ed_.endUndoGroup();
  if (p == Parse::More && cmd_.size() < 16) return r;
  cmd_.clear();
  if (wasVisual && (r.edited || mode_ == Mode::Insert)) lastCmd_.clear();  // "." does not repeat these
  if (p == Parse::Done && !wasVisual && !prompt_) {
    // "." and "u" are not changes of their own.
    const std::string bare = cmd.substr(std::min(cmd.find_first_not_of("0123456789"), cmd.size() - 1));
    if ((r.edited || mode_ == Mode::Insert) && bare != "." && bare != "u") {
      lastCmd_ = cmd;
      lastInsert_.clear();
    }
  }
  if (mode_ == Mode::Normal) clamp();
  return r;
}

}  // namespace xcore

// Small portable helpers: note names, CRC32, URL encoding.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace xcore {

inline constexpr size_t kMaxNoteNameLen = 60;

// Turns typed text into a safe file name (without extension): keeps letters,
// digits, spaces and a few punctuation marks, drops everything else (path
// separators, control characters, non-ASCII), collapses runs of spaces, and trims
// leading/trailing spaces and dots. Returns "" if nothing usable remains.
std::string sanitizeNoteName(const std::string& raw);

// --- Mog notes ---------------------------------------------------------------
// A Mog note's name is its path below the notes folder, with its extension
// ("journals/2026/12/26.mg"), the path it has in the chalet. Other notes are
// named without folder or extension.
bool isMogName(const std::string& name);
// The chalet's folders of notes that this device writes.
inline constexpr std::string_view kJournalDir = "journals/";
inline constexpr std::string_view kZettelDir = "zettel/";
inline constexpr std::string_view kLitDir = "lit/";
// "journals/YYYY/MM/DD.mg", or "" if there is no such day.
std::string journalName(int year, int month, int day);
// The journal name for a typed "YYYY-MM-DD"; "" if it is not a day.
std::string journalNameFromDate(const std::string& typed);
// The other way: "YYYY-MM-DD" of a journal name; "" if it is not a day's.
std::string journalDate(const std::string& name);
// "zettel/<id>-<slug>.mg" from typed text such as "1a4 new note". As in fz the
// id starts with a digit and ends at the first '-' or '_'. "" if not usable.
std::string zettelName(const std::string& typed);
// "lit/<author>/<title>.mg", a literature note. The author is a last name or a
// domain; of a pasted address only the domain is kept ("https://nix.dev/a" is
// "nix.dev"). Both are written small, with '-' between words, as chalet-ui does.
// "" if nothing usable is left of either.
std::string litName(const std::string& author, const std::string& title);
// A book can be a folder, its own note the index.mg in it: "lit/a/b/index.mg" for
// "lit/a/b.mg", and the other way (any other name comes back as it is).
std::string bookIndexName(const std::string& name);
std::string bookName(const std::string& name);
// What a new literature note starts with: its title as typed, in Mog's attributes.
std::string litContent(const std::string& title);

// Incremental CRC-32 (IEEE). Start with crc = 0.
uint32_t crc32Update(uint32_t crc, const void* data, size_t len);

// application/x-www-form-urlencoded encoding of a value.
std::string urlEncode(const std::string& value);

// Case-insensitive ASCII comparison for sorting note names; ties break by bytes.
bool nameLess(const std::string& a, const std::string& b);

}  // namespace xcore

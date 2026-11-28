#pragma once

#include <stddef.h>
#include <stdint.h>

// The node's pattern matcher: a small backtracking matcher with a step
// budget and a frame budget, over UTF-16 code units. It runs the news
// pipeline's patterns (news_text.cpp) and the AI reply filter's
// secret-request patterns (ai_reply.cpp); the latter makes it
// security-relevant (docs/compat-decisions.md#js-regex).
//
// Supported syntax, and nothing else (Compile refuses the rest). A pattern
// matches code unit by code unit; there is no Unicode mode, so a character
// outside the Basic Multilingual Plane is two units.
//   literals      any character; `\` before punctuation makes it literal
//   escapes       \t \n \r \f \v, \xHH, \uHHHH
//   classes       \d \D (0-9), \w \W (0-9 A-Z a-z _), \s \S (white space:
//                 U+0009 to U+000D, U+0020, U+00A0, U+1680, U+2000 to U+200A,
//                 U+2028, U+2029, U+202F, U+205F, U+3000, U+FEFF);
//                 [...] and [^...] with ranges and the class escapes
//   any           `.` matches every unit but the line terminators U+000A,
//                 U+000D, U+2028 and U+2029
//   anchors       `^` and `$` at the ends of the text only (no multi-line
//                 mode); \b and \B at a \w boundary
//   groups        (...) capturing, (?:...) not capturing; `|` alternation
//   repetition    greedy or lazy `*` `+` `?` `{m}` `{m,}` `{m,n}` on a
//                 single-character atom; greedy or lazy `?` on any atom or
//                 group that cannot match the empty text
//   lookahead     (?=X) where X is one character or class
//   flags         `i` (case-insensitive) and `g` (recorded in Program::global
//                 for callers that iterate matches)
// Under the i flag letters are folded in ASCII only, and every letter of the
// pattern must be ASCII; the only non-ASCII pattern units accepted under i
// are the caseless U+00BB and U+201C that the news patterns use.
//
// Limits: matching is bounded by kStepBudget steps and kMaxFrames backtrack
// frames per Exec; exhausting either is reported as kBudget, never as a
// match or a miss (no news pattern comes near it on a 4 MiB feed). A program
// has at most kMaxInstructions instructions, kMaxClasses classes of
// kMaxClassRanges ranges and kMaxGroups groups.
// Ownership: programs are carved from the caller's ProgramPool, and a Match
// is the caller's; nothing is allocated. A compiled Program is immutable and
// may be shared between threads. Guest-safe.
namespace fortis::codec::bounded_regex {

constexpr size_t kMaxInstructions = 1024;  // per program
constexpr size_t kMaxClasses = 16;         // per program
constexpr size_t kMaxClassRanges = 24;
constexpr size_t kMaxGroups = 10;  // group 0 plus nine capturing groups
constexpr size_t kMaxFrames = 1024;
constexpr uint64_t kStepBudget = 400000000ULL;

struct Range {
  uint16_t first;
  uint16_t last;
};

struct CharClass {
  Range ranges[kMaxClassRanges];
  uint8_t range_count;
  bool negated;
};

struct Instruction {
  uint8_t op;
  uint8_t flags;
  uint16_t x;
  uint16_t y;
  uint16_t z;
};

// Caller storage that compiled programs are carved from, so each program
// takes exactly the instructions and classes it needs.
struct ProgramPool {
  Instruction* code = nullptr;
  size_t code_capacity = 0;
  size_t code_used = 0;
  CharClass* classes = nullptr;
  size_t class_capacity = 0;
  size_t class_used = 0;
};

struct Program {
  const Instruction* code = nullptr;
  uint16_t code_length = 0;
  const CharClass* classes = nullptr;
  uint8_t class_count = 0;
  uint8_t group_count = 1;  // including group 0
  bool global = false;
  bool ignore_case = false;
};

// False when the pattern uses unsupported syntax or exceeds a bound (the
// pool is then left unchanged). `source` is UTF-8; `flags` is a subset of "gi".
bool Compile(const char* source, const char* flags, ProgramPool* pool, Program* program);

struct Match {
  size_t start = 0;
  size_t end = 0;
  // Group k spans [group_start[k], group_end[k]) when group_matched[k].
  size_t group_start[kMaxGroups]{};
  size_t group_end[kMaxGroups]{};
  bool group_matched[kMaxGroups]{};
};

enum class MatchOutcome : uint8_t { kNoMatch, kMatch, kBudget };

// The first match starting at or after `from`.
MatchOutcome Exec(const Program& program, const uint16_t* text, size_t length, size_t from,
            Match* match);

}  // namespace fortis::codec::bounded_regex

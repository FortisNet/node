#pragma once

#include <stddef.h>

// The node's one case mapping: ASCII only. A-Z and a-z change; every other
// byte, including every non-ASCII character, is copied unchanged ("ß" stays
// "ß", "É" stays "É", U+212A KELVIN SIGN is not "k"). The node has no Unicode
// case tables: identifiers (coin ids, network ids, addresses, news ids) are
// ASCII, and search text, news text and display symbols are folded in ASCII
// only (docs/compat-decisions.md#js-case).
//
// Ownership: the caller owns both buffers; nothing is allocated or retained.
// Failure: false when the input is not valid UTF-8 or the output (plus a
// terminating NUL) does not fit in `capacity`; the output is then
// unspecified. Limits: the output always has the input's length, so a
// capacity of length + 1 never fails for valid UTF-8. `output` may equal
// `input`. Guest-safe.
namespace fortis::codec {

bool AsciiToUpperCase(const char* input, size_t length, char* output, size_t capacity, size_t* output_length);
bool AsciiToLowerCase(const char* input, size_t length, char* output, size_t capacity, size_t* output_length);

}  // namespace fortis::codec

#include "ascii_case.h"

#include <stdint.h>

#include "utf8.h"

namespace fortis::codec {
namespace {

bool ascii_case(const char* input, size_t length, char* output, size_t capacity, size_t* output_length, bool upper) {
  if (!utf8::Valid(reinterpret_cast<const uint8_t*>(input), length)) return false;
  if (capacity <= length) return false;  // keep room for the NUL
  for (size_t i = 0; i < length; ++i) {
    const char c = input[i];
    output[i] = upper ? (c >= 'a' && c <= 'z' ? static_cast<char>(c - 0x20) : c)
                      : (c >= 'A' && c <= 'Z' ? static_cast<char>(c + 0x20) : c);
  }
  output[length] = '\0';
  if (output_length) *output_length = length;
  return true;
}

}  // namespace

bool AsciiToUpperCase(const char* input, size_t length, char* output, size_t capacity, size_t* output_length) {
  return ascii_case(input, length, output, capacity, output_length, true);
}

bool AsciiToLowerCase(const char* input, size_t length, char* output, size_t capacity, size_t* output_length) {
  return ascii_case(input, length, output, capacity, output_length, false);
}

}  // namespace fortis::codec

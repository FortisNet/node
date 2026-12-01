#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace fortis::codec::sandbox {
/** Local-only protocol. No descriptors, host paths, environment or commands beyond these operations.
 * Codes 4 to 7 were added later without a new magic value: a broker that does
 * not know a code answers BadRequest, and Features tells a caller beforehand
 * what a broker supports.
 */
enum class Operation : uint8_t {
  Start = 1,
  Status = 2,
  Stop = 3,
  Output = 4,    ///< Body "ID POSITION". Reply: one JSON line, a newline, then raw output bytes.
  Extend = 5,    ///< Body "ID TOTAL_SECONDS": the job's whole time limit, counted from its start.
  Remove = 6,    ///< Body ID. Deletes a finished job's record and output.
  Features = 7,  ///< Body "features". Reply: protocol, operations, request versions and limits.
};
inline constexpr uint8_t kLastOperation = 7;
/// Accepted means a durable job exists, not that its application is ready or succeeded.
enum class ReplyCode : uint8_t {
  Ok = 0,
  Accepted = 1,
  NotFound = 2,
  Conflict = 3,
  Denied = 4,
  Busy = 5,
  BadRequest = 6,
  Unavailable = 7
};
inline constexpr size_t kRequestLimit = 16384;
inline constexpr size_t kReplyLimit = 8192;
/// A job ID is at most 48 bytes; Output and Extend add a space and a decimal number.
inline constexpr size_t kIdLimit = 48;
inline constexpr size_t kArgumentLimit = kIdLimit + 1 + 20;
/// Output bytes in one reply, and the largest Output reply: a status line of at most 256 bytes before them.
inline constexpr size_t kOutputChunk = 65536;
inline constexpr size_t kOutputReplyLimit = kOutputChunk + 256;
/// The largest reply to `operation`.
inline constexpr size_t ReplyLimit(Operation operation) {
  return operation == Operation::Output ? kOutputReplyLimit : kReplyLimit;
}
/// The largest request body of the operation with this code.
inline constexpr size_t RequestLimit(uint8_t code) {
  return code == 1 ? kRequestLimit : code == 4 || code == 5 ? kArgumentLimit : kIdLimit;
}
using Header = std::array<uint8_t, 12>;

/// Encode fixed framing; inputs must have a nonempty bounded body. No borrowed data survives.
inline Header Encode(bool reply, uint8_t code, uint32_t length) {
  return {'F',
          'S',
          'B',
          '1',
          static_cast<uint8_t>(reply ? 1 : 0),
          code,
          0,
          0,
          static_cast<uint8_t>(length >> 24),
          static_cast<uint8_t>(length >> 16),
          static_cast<uint8_t>(length >> 8),
          static_cast<uint8_t>(length)};
}
/** Reject wrong direction/version/reserved bits, unsupported codes and overflowing lengths. Outputs change only on
 * success. `reply_limit` bounds a reply's body: pass ReplyLimit of the operation that was sent.
 */
inline bool Decode(const Header& input, bool reply, uint8_t& code, uint32_t& length, size_t reply_limit = kReplyLimit) {
  if (input[0] != 'F' || input[1] != 'S' || input[2] != 'B' || input[3] != '1' || input[4] != (reply ? 1 : 0) ||
      input[6] || input[7])
    return false;
  const auto value = (uint32_t{input[8]} << 24) | (uint32_t{input[9]} << 16) | (uint32_t{input[10]} << 8) | input[11];
  if (!value || (reply ? input[5] > 7 || value > reply_limit
                       : input[5] < 1 || input[5] > kLastOperation || value > RequestLimit(input[5])))
    return false;
  code = input[5];
  length = value;
  return true;
}
}  // namespace fortis::codec::sandbox

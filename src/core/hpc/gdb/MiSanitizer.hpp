// Defensive sanitizer for untrusted or deeply nested GDB/MI records and user
// watch/console expressions.
//
// Enforces hard ceilings on payload length (`MAX_PAYLOAD_BYTES`) and tuple/list
// nesting depth (`MAX_MI_NESTING_DEPTH`), rejects embedded NUL bytes, newline
// command chaining, and shell metacharacters, and hex-escapes control bytes
// prior to downstream MI parsing.

#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace gridlock::core {

// Validates and scrubs raw GDB/MI response strings and user-supplied debugger
// expressions against parser exhaustion and command injection.
class MiSanitizer {
 public:
  // Maximum permitted `{` / `[` nesting depth before an MI packet is dropped.
  static constexpr size_t MAX_MI_NESTING_DEPTH = 32;
  // Maximum permitted byte length of a single MI record before truncation.
  static constexpr size_t MAX_PAYLOAD_BYTES = 65536;

  // Outcome of sanitizing a raw GDB/MI line or expression.
  struct SanitizationResult {
    // Scrubbed payload safe for downstream MI or REPL handling.
    std::string sanitizedPayload;
    // True if the input exceeded `MAX_PAYLOAD_BYTES` and was truncated.
    bool wasTruncated = false;
    // True if the packet was rejected entirely.
    bool dropped = false;
    // True if tuple/list nesting exceeded `MAX_MI_NESTING_DEPTH`.
    bool depthExceeded = false;
  };

  // Sanitizes `payload` by truncating oversized inputs and rejecting excessive
  // nesting, embedded NUL bytes, shell metacharacters, and newline chaining.
  static SanitizationResult sanitize(std::string_view payload);

  // Returns true when `input` is free of NUL bytes, newlines, ASCII control
  // characters, and shell metacharacters and is safe for GDB/MI interpolation.
  static bool isSafeUserInput(std::string_view input);
};

}  // namespace gridlock::core

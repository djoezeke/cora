Implement a high-performance C++20 source file loader and upfront UTF-8 validator that prepares raw file buffers for a zero-copy, byte-level lexer.

Architectural Context

• Language: C++20
• Lexer Contract: The downstream lexer operates on a NUL-terminated buffer (data[len] == '\0') with uint32_t byte-offset spans. It assumes the input is strictly valid UTF-8, allowing it to skip multi-byte UTF-8 sequences inside comments/strings and jump over invalid non-ASCII code points outside literals without per-character UTF-8 decoding or bounds checks.

Requirements

1. SourceBuffer Representation:
	• Design an owning SourceBuffer class (or struct) that manages a heap-allocated, NUL-terminated char buffer (size() + 1 bytes, where data()[size()] == '\0') and exposes a std::string_view over the logical content (excluding the trailing sentinel).
	• Enforce a maximum file size limit of UINT32_MAX - 1 bytes so uint32_t byte offsets and sentinel indexing never overflow.
2. BOM Handling:
	• Detect a leading UTF-8 Byte Order Mark (0xEF 0xBB 0xBF) at byte offset 0.
	• Strip it cleanly so the returned std::string_view begins immediately after the BOM without shifting error offsets improperly (or track the BOM offset if needed for diagnostics).
	• Reject UTF-16 (FF FE, FE FF) and UTF-32 (FF FE 00 00, 00 00 FE FF) BOMs immediately with a clear encoding error.
3. Strict Upfront UTF-8 Validation:
	• Validate the entire remaining byte sequence as strict UTF-8 (rejecting overlong encodings, UTF-16 surrogate halves U+D800..U+DFFF, code points > U+10FFFF, truncated multi-byte sequences, and stray continuation bytes 0x80..0xBF).
	• Provide a clean, self-contained C++20 implementation (using fast ASCII SWAR word-at-a-time fast paths, with an optional #ifdef hook to delegate to simdutf::validate_utf8_with_errors if available).
	• On validation failure, return the exact uint32_t byte offset of the first invalid byte so the compiler can report a precise diagnostic.
4. Embedded NUL (0x00) Policy:
	• Include a configurable option (or explicit check) to either allow embedded 0x00 bytes (for languages like Rust where NUL is valid in strings/comments) or reject them during validation with the byte offset of the offending NUL.
5. Error Handling & Deliverables:
	• Use a clean result type (std::expected or a lightweight Result<SourceBuffer, LoadError> struct containing error kind and uint32_t byte offset—no exceptions).
	• Include unit tests covering: pure ASCII, multi-byte UTF-8 (2-, 3-, and 4-byte sequences), UTF-8/UTF-16/UTF-32 BOMs, overlong encodings, surrogate code points, truncated sequences at EOF, embedded NULs, and empty files.
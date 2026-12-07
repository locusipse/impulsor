/// @file
/// @brief A local SHA-256 (FIPS 180-4) for the engine-free terminal library (architecture 5.2).
///
/// The host readers and the driver digest screens, replies, prompts and fixture files with this, so the library
/// links no engine. The spelling is the engine's `sha256_hex`, byte for byte: the evidence digests stay comparable.
export module impulsor.digest;

import std;

namespace impulsor::digest {

/// Lowercase hexadecimal SHA-256 (FIPS 180-4) of the bytes of `text`; the same spelling as the engine's `sha256_hex`.
/// @param text The bytes to hash.
/// @return 64 lowercase hexadecimal characters.
export auto sha256_hex(std::string_view text) -> std::string;

} // namespace impulsor::digest

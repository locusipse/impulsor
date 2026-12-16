/**
 * @file
 * @brief Implements SHA-256 as FIPS 180-4, section 6.2, describes it.
 * @see impulsor.digest
 */
module impulsor.digest;

import std;

/// @cond internal
namespace impulsor::digest {
namespace {

constexpr auto round_constants = std::array<std::uint32_t, 64>{
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
    0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U, 0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
    0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
    0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U, 0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
    0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U, 0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
    0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
    0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U, 0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U,
};

constexpr auto block_size = std::size_t{64};

auto rotate_right(std::uint32_t value, int count) -> std::uint32_t {
  return std::rotr(value, count);
}

// Folds one 64-byte block into the running hash.
void compress(std::array<std::uint32_t, 8>& state, std::span<std::uint8_t const, block_size> block) {
  auto schedule = std::array<std::uint32_t, 64>{};
  for (auto i = std::size_t{}; i < 16; ++i) {
    schedule[i] = (std::uint32_t{block[i * 4]} << 24U) | (std::uint32_t{block[i * 4 + 1]} << 16U) |
                  (std::uint32_t{block[i * 4 + 2]} << 8U) | std::uint32_t{block[i * 4 + 3]};
  }
  for (auto i = std::size_t{16}; i < 64; ++i) {
    auto const s0 = rotate_right(schedule[i - 15], 7) ^ rotate_right(schedule[i - 15], 18) ^ (schedule[i - 15] >> 3U);
    auto const s1 = rotate_right(schedule[i - 2], 17) ^ rotate_right(schedule[i - 2], 19) ^ (schedule[i - 2] >> 10U);
    schedule[i]   = schedule[i - 16] + s0 + schedule[i - 7] + s1;
  }
  auto [a, b, c, d, e, f, g, h] = state;
  for (auto i = std::size_t{}; i < 64; ++i) {
    auto const big1   = rotate_right(e, 6) ^ rotate_right(e, 11) ^ rotate_right(e, 25);
    auto const choose = (e & f) ^ (~e & g);
    auto const first  = h + big1 + choose + round_constants[i] + schedule[i];
    auto const big0   = rotate_right(a, 2) ^ rotate_right(a, 13) ^ rotate_right(a, 22);
    auto const major  = (a & b) ^ (a & c) ^ (b & c);
    auto const second = big0 + major;
    h                 = g;
    g                 = f;
    f                 = e;
    e                 = d + first;
    d                 = c;
    c                 = b;
    b                 = a;
    a                 = first + second;
  }
  state[0] += a;
  state[1] += b;
  state[2] += c;
  state[3] += d;
  state[4] += e;
  state[5] += f;
  state[6] += g;
  state[7] += h;
}

} // namespace

auto sha256_hex(std::string_view text) -> std::string {
  auto       state = std::array<std::uint32_t, 8>{0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
                                                  0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U};
  auto const bytes = std::as_bytes(std::span{text});
  auto const whole = bytes.size() / block_size;
  auto       block = std::array<std::uint8_t, block_size>{};
  for (auto i = std::size_t{}; i < whole; ++i) {
    std::memcpy(block.data(), bytes.data() + i * block_size, block_size);
    compress(state, block);
  }

  // The tail: the remaining bytes, one 0x80 byte, zeros, then the message length in bits as 64 big-endian bits. It
  // takes one block when the remainder and the 9 fixed bytes fit in 64, and two otherwise.
  auto const rest = bytes.size() - whole * block_size;
  auto       tail = std::array<std::uint8_t, 2 * block_size>{};
  if (rest > 0) {
    std::memcpy(tail.data(), bytes.data() + whole * block_size, rest);
  }
  tail[rest]           = 0x80U;
  auto const tail_size = rest + 9 <= block_size ? block_size : 2 * block_size;
  auto const bits      = static_cast<std::uint64_t>(bytes.size()) * 8U;
  for (auto i = std::size_t{}; i < 8; ++i) {
    tail[tail_size - 1 - i] = static_cast<std::uint8_t>(bits >> (8U * i));
  }
  for (auto offset = std::size_t{}; offset < tail_size; offset += block_size) {
    std::memcpy(block.data(), tail.data() + offset, block_size);
    compress(state, block);
  }

  auto out = std::string{};
  out.reserve(64);
  for (auto const word : state) {
    out += std::format("{:08x}", word);
  }
  return out;
}

} // namespace impulsor::digest
/// @endcond

// The cryptography of docs/PROTOCOL.md, on mbed TLS (part of ESP-IDF; the host tests build the same version).
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string>

struct Env;

namespace crypto {
void sha256(const uint8_t *data, size_t n, uint8_t out[32]);
std::string hex(const uint8_t *data, size_t n);
bool unhex(const std::string &text, uint8_t *out, size_t n);   // exactly 2n hex digits
std::string base64(const uint8_t *data, size_t n);
bool unbase64(const std::string &text, uint8_t *out, size_t n);  // exactly n bytes

// Pairing: a fresh X25519 key pair, the shared secret with the phone's public key, and from it the
// 32-byte key by HKDF-SHA256 (salt the frame id, info "inkyFrame pair 1").
bool pair(Env &env, const uint8_t phonePublic[32], const std::string &frameId, uint8_t framePublic[32], uint8_t key[32]);

// AES-256-GCM with a 12-byte nonce, a 16-byte tag after the ciphertext and one byte of additional data.
void seal(const uint8_t key[32], const uint8_t nonce[12], uint8_t aad, const uint8_t *in, size_t n, uint8_t *out);
bool open(const uint8_t key[32], const uint8_t nonce[12], uint8_t aad, const uint8_t *in, size_t n, uint8_t *out);  // n includes the tag
}  // namespace crypto

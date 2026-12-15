#include "crypto.h"

#include <string.h>

#include "env.h"
#include "mbedtls/base64.h"
#include "mbedtls/ecdh.h"
#include "mbedtls/gcm.h"
#include "mbedtls/md.h"
#include "mbedtls/sha256.h"

namespace crypto {

void sha256(const uint8_t *data, size_t n, uint8_t out[32]) { mbedtls_sha256_ret(data, n, out, 0); }

std::string hex(const uint8_t *data, size_t n) {
  static const char digits[] = "0123456789abcdef";
  std::string s;
  s.reserve(n * 2);
  for (size_t i = 0; i < n; i++) {
    s += digits[data[i] >> 4];
    s += digits[data[i] & 15];
  }
  return s;
}

static int nibble(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

bool unhex(const std::string &text, uint8_t *out, size_t n) {
  if (text.size() != n * 2) return false;
  for (size_t i = 0; i < n; i++) {
    int hi = nibble(text[2 * i]), lo = nibble(text[2 * i + 1]);
    if (hi < 0 || lo < 0) return false;
    out[i] = (hi << 4) | lo;
  }
  return true;
}

std::string base64(const uint8_t *data, size_t n) {
  size_t len = 0;
  std::string s((n + 2) / 3 * 4 + 1, '\0');
  mbedtls_base64_encode((unsigned char *)&s[0], s.size(), &len, data, n);
  s.resize(len);
  return s;
}

bool unbase64(const std::string &text, uint8_t *out, size_t n) {
  uint8_t buf[64];
  size_t len = 0;
  if (text.size() > 88) return false;
  if (mbedtls_base64_decode(buf, sizeof(buf), &len, (const unsigned char *)text.data(), text.size()) != 0 || len != n) return false;
  memcpy(out, buf, n);
  return true;
}

static int rng(void *ctx, unsigned char *out, size_t n) {
  ((Env *)ctx)->random(out, n);
  return 0;
}

static void hmac(const uint8_t *key, size_t keyLen, const uint8_t *data, size_t n, uint8_t out[32]) {
  mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), key, keyLen, data, n, out);
}

bool pair(Env &env, const uint8_t phonePublic[32], const std::string &frameId, uint8_t framePublic[32], uint8_t key[32]) {
  mbedtls_ecp_group grp;
  mbedtls_mpi d, z;
  mbedtls_ecp_point mine, theirs;
  mbedtls_ecp_group_init(&grp);
  mbedtls_mpi_init(&d);
  mbedtls_mpi_init(&z);
  mbedtls_ecp_point_init(&mine);
  mbedtls_ecp_point_init(&theirs);
  uint8_t u[32], secret[32];
  memcpy(u, phonePublic, 32);
  u[31] &= 0x7F;   // RFC 7748: the top bit of a u-coordinate is ignored
  bool ok = mbedtls_ecp_group_load(&grp, MBEDTLS_ECP_DP_CURVE25519) == 0 &&
            mbedtls_ecdh_gen_public(&grp, &d, &mine, rng, &env) == 0 &&
            mbedtls_mpi_read_binary_le(&theirs.X, u, 32) == 0 && mbedtls_mpi_lset(&theirs.Z, 1) == 0 &&
            mbedtls_ecdh_compute_shared(&grp, &z, &theirs, &d, rng, &env) == 0 &&
            mbedtls_mpi_write_binary_le(&mine.X, framePublic, 32) == 0 && mbedtls_mpi_write_binary_le(&z, secret, 32) == 0;
  mbedtls_ecp_group_free(&grp);
  mbedtls_mpi_free(&d);
  mbedtls_mpi_free(&z);
  mbedtls_ecp_point_free(&mine);
  mbedtls_ecp_point_free(&theirs);
  if (!ok) return false;
  // HKDF-SHA256 (RFC 5869), one block of output
  uint8_t prk[32], block[32];
  hmac((const uint8_t *)frameId.data(), frameId.size(), secret, 32, prk);
  static const char info[] = "inkyFrame pair 1";
  uint8_t msg[sizeof(info)];
  memcpy(msg, info, sizeof(info) - 1);
  msg[sizeof(info) - 1] = 1;
  hmac(prk, 32, msg, sizeof(msg), block);
  memcpy(key, block, 32);
  memset(secret, 0, sizeof(secret));
  memset(prk, 0, sizeof(prk));
  return true;
}

void seal(const uint8_t key[32], const uint8_t nonce[12], uint8_t aad, const uint8_t *in, size_t n, uint8_t *out) {
  mbedtls_gcm_context gcm;
  mbedtls_gcm_init(&gcm);
  mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key, 256);
  mbedtls_gcm_crypt_and_tag(&gcm, MBEDTLS_GCM_ENCRYPT, n, nonce, 12, &aad, 1, in, out, 16, out + n);
  mbedtls_gcm_free(&gcm);
}

bool open(const uint8_t key[32], const uint8_t nonce[12], uint8_t aad, const uint8_t *in, size_t n, uint8_t *out) {
  if (n < 16) return false;
  mbedtls_gcm_context gcm;
  mbedtls_gcm_init(&gcm);
  mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key, 256);
  int rc = mbedtls_gcm_auth_decrypt(&gcm, n - 16, nonce, 12, &aad, 1, in + n - 16, 16, in, out);
  mbedtls_gcm_free(&gcm);
  return rc == 0;
}

}  // namespace crypto

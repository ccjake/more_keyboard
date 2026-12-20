#include "crypto_cng.h"

#include <windows.h>
#include <bcrypt.h>

#include <cstdint>
#include <memory>
#include <vector>

namespace mk::win {
namespace {

using mk::sync::Bytes;

constexpr ULONG kShaLen = 32;
constexpr ULONG kGcmTagLen = 16;
constexpr ULONG kP256Len = 32;
constexpr ULONG kPubUncompressed = 65;

void wipeVec(std::vector<UCHAR>& v) {
  if (!v.empty()) SecureZeroMemory(v.data(), v.size());
  v.clear();
}

void wipeBytes(Bytes& b) {
  if (!b.empty()) SecureZeroMemory(b.data(), b.size());
  b.clear();
}

PUCHAR ptrOf(Bytes& b) {
  static UCHAR dummy = 0;
  return b.empty() ? &dummy : b.data();
}

PUCHAR ptrOf(const Bytes& b) {
  static UCHAR dummy = 0;
  return b.empty() ? &dummy : const_cast<PUCHAR>(b.data());
}

bool toUlong(std::size_t n, ULONG& out) {
  if (n > static_cast<std::size_t>(ULONG_MAX)) return false;
  out = static_cast<ULONG>(n);
  return true;
}

struct HashHandle {
  BCRYPT_HASH_HANDLE h = nullptr;
  ~HashHandle() {
    if (h != nullptr) BCryptDestroyHash(h);
  }
  HashHandle() = default;
  HashHandle(const HashHandle&) = delete;
  HashHandle& operator=(const HashHandle&) = delete;
};

struct KeyHandle {
  BCRYPT_KEY_HANDLE h = nullptr;
  ~KeyHandle() {
    if (h != nullptr) BCryptDestroyKey(h);
  }
  KeyHandle() = default;
  KeyHandle(const KeyHandle&) = delete;
  KeyHandle& operator=(const KeyHandle&) = delete;
};

struct SecretHandle {
  BCRYPT_SECRET_HANDLE h = nullptr;
  ~SecretHandle() {
    if (h != nullptr) BCryptDestroySecret(h);
  }
  SecretHandle() = default;
  SecretHandle(const SecretHandle&) = delete;
  SecretHandle& operator=(const SecretHandle&) = delete;
};

class CngCrypto : public mk::sync::Crypto {
 public:
  CngCrypto() = default;
  CngCrypto(const CngCrypto&) = delete;
  CngCrypto& operator=(const CngCrypto&) = delete;

  ~CngCrypto() override { close(); }

  bool init() {
    close();
    NTSTATUS st = BCryptOpenAlgorithmProvider(&sha_, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
    if (!BCRYPT_SUCCESS(st)) return false;
    st = BCryptOpenAlgorithmProvider(&hmac_, BCRYPT_SHA256_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG);
    if (!BCRYPT_SUCCESS(st)) {
      close();
      return false;
    }
    st = BCryptOpenAlgorithmProvider(&ecdh_, BCRYPT_ECDH_P256_ALGORITHM, nullptr, 0);
    if (!BCRYPT_SUCCESS(st)) {
      close();
      return false;
    }
    st = BCryptOpenAlgorithmProvider(&aes_, BCRYPT_AES_ALGORITHM, nullptr, 0);
    if (!BCRYPT_SUCCESS(st)) {
      close();
      return false;
    }
    st = BCryptSetProperty(aes_, BCRYPT_CHAINING_MODE,
                           reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_GCM)),
                           static_cast<ULONG>(sizeof(BCRYPT_CHAIN_MODE_GCM)), 0);
    if (!BCRYPT_SUCCESS(st)) {
      close();
      return false;
    }
    ULONG hashLen = 0;
    if (!propUlong(sha_, BCRYPT_HASH_LENGTH, hashLen) || hashLen != kShaLen) {
      close();
      return false;
    }
    if (!propUlong(hmac_, BCRYPT_HASH_LENGTH, hashLen) || hashLen != kShaLen) {
      close();
      return false;
    }
    if (!propUlong(sha_, BCRYPT_OBJECT_LENGTH, shaObjLen_)) {
      close();
      return false;
    }
    if (!propUlong(hmac_, BCRYPT_OBJECT_LENGTH, hmacObjLen_)) {
      close();
      return false;
    }
    if (!propUlong(aes_, BCRYPT_OBJECT_LENGTH, aesObjLen_)) {
      close();
      return false;
    }
    return true;
  }

  bool random(std::size_t size, Bytes& out) override {
    out.clear();
    ULONG cb = 0;
    if (!toUlong(size, cb)) return false;
    if (size == 0) return true;
    out.resize(size);
    const NTSTATUS st =
        BCryptGenRandom(nullptr, out.data(), cb, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (!BCRYPT_SUCCESS(st)) {
      wipeBytes(out);
      return false;
    }
    return true;
  }

  bool sha256(const Bytes& data, Bytes& out) override {
    out.clear();
    return hash(sha_, shaObjLen_, nullptr, 0, data, out);
  }

  bool hmacSha256(const Bytes& key, const Bytes& data, Bytes& out) override {
    out.clear();
    ULONG cbKey = 0;
    if (!toUlong(key.size(), cbKey)) return false;
    return hash(hmac_, hmacObjLen_, ptrOf(key), cbKey, data, out);
  }

  bool generateKeyPair(Bytes& privateKey, Bytes& publicKey) override {
    privateKey.clear();
    publicKey.clear();
    KeyHandle key;
    NTSTATUS st = BCryptGenerateKeyPair(ecdh_, &key.h, 256, 0);
    if (!BCRYPT_SUCCESS(st)) return false;
    st = BCryptFinalizeKeyPair(key.h, 0);
    if (!BCRYPT_SUCCESS(st)) return false;

    std::vector<UCHAR> privBlob;
    std::vector<UCHAR> pubBlob;
    if (!exportBlob(key.h, BCRYPT_ECCPRIVATE_BLOB, privBlob) ||
        !exportBlob(key.h, BCRYPT_ECCPUBLIC_BLOB, pubBlob)) {
      wipeVec(privBlob);
      wipeVec(pubBlob);
      return false;
    }
    if (pubBlob.size() != sizeof(BCRYPT_ECCKEY_BLOB) + 2 * kP256Len) {
      wipeVec(privBlob);
      wipeVec(pubBlob);
      return false;
    }
    const auto* hdr = reinterpret_cast<const BCRYPT_ECCKEY_BLOB*>(pubBlob.data());
    if (hdr->dwMagic != BCRYPT_ECDH_PUBLIC_P256_MAGIC || hdr->cbKey != kP256Len) {
      wipeVec(privBlob);
      wipeVec(pubBlob);
      return false;
    }
    publicKey.resize(kPubUncompressed);
    publicKey[0] = 0x04;
    const UCHAR* xy = pubBlob.data() + sizeof(BCRYPT_ECCKEY_BLOB);
    for (ULONG i = 0; i < 2 * kP256Len; ++i) publicKey[1 + i] = xy[i];
    privateKey.assign(privBlob.begin(), privBlob.end());
    wipeVec(privBlob);
    wipeVec(pubBlob);
    return true;
  }

  bool agree(const Bytes& privateKey, const Bytes& peerPublic, Bytes& secret) override {
    secret.clear();
    if (peerPublic.size() != kPubUncompressed || peerPublic[0] != 0x04) return false;
    if (privateKey.empty()) return false;

    std::vector<UCHAR> pubBlob(sizeof(BCRYPT_ECCKEY_BLOB) + 2 * kP256Len);
    auto* hdr = reinterpret_cast<BCRYPT_ECCKEY_BLOB*>(pubBlob.data());
    hdr->dwMagic = BCRYPT_ECDH_PUBLIC_P256_MAGIC;
    hdr->cbKey = kP256Len;
    UCHAR* xy = pubBlob.data() + sizeof(BCRYPT_ECCKEY_BLOB);
    for (ULONG i = 0; i < 2 * kP256Len; ++i) xy[i] = peerPublic[1 + i];

    KeyHandle priv;
    KeyHandle peer;
    SecretHandle shared;
    ULONG cbPriv = 0;
    if (!toUlong(privateKey.size(), cbPriv)) {
      wipeVec(pubBlob);
      return false;
    }
    NTSTATUS st = BCryptImportKeyPair(ecdh_, nullptr, BCRYPT_ECCPRIVATE_BLOB, &priv.h, ptrOf(privateKey),
                                      cbPriv, 0);
    if (!BCRYPT_SUCCESS(st)) {
      wipeVec(pubBlob);
      return false;
    }
    st = BCryptImportKeyPair(ecdh_, nullptr, BCRYPT_ECCPUBLIC_BLOB, &peer.h, pubBlob.data(),
                             static_cast<ULONG>(pubBlob.size()), 0);
    wipeVec(pubBlob);
    if (!BCRYPT_SUCCESS(st)) return false;
    st = BCryptSecretAgreement(priv.h, peer.h, &shared.h, 0);
    if (!BCRYPT_SUCCESS(st)) return false;

    ULONG cb = 0;
    st = BCryptDeriveKey(shared.h, BCRYPT_KDF_RAW_SECRET, nullptr, nullptr, 0, &cb, 0);
    if (!BCRYPT_SUCCESS(st) || cb != kP256Len) return false;
    std::vector<UCHAR> raw(cb);
    st = BCryptDeriveKey(shared.h, BCRYPT_KDF_RAW_SECRET, nullptr, raw.data(), cb, &cb, 0);
    if (!BCRYPT_SUCCESS(st) || cb != kP256Len) {
      wipeVec(raw);
      return false;
    }
    secret.resize(kP256Len);
    for (ULONG i = 0; i < kP256Len; ++i) secret[i] = raw[kP256Len - 1 - i];
    wipeVec(raw);
    return true;
  }

  bool seal(const Bytes& key, const Bytes& nonce, const Bytes& extra, const Bytes& plain,
            Bytes& out) override {
    out.clear();
    return gcm(true, key, nonce, extra, plain, out);
  }

  bool open(const Bytes& key, const Bytes& nonce, const Bytes& extra, const Bytes& sealed,
            Bytes& out) override {
    out.clear();
    if (sealed.size() < kGcmTagLen) return false;
    return gcm(false, key, nonce, extra, sealed, out);
  }

 private:
  BCRYPT_ALG_HANDLE sha_ = nullptr;
  BCRYPT_ALG_HANDLE hmac_ = nullptr;
  BCRYPT_ALG_HANDLE ecdh_ = nullptr;
  BCRYPT_ALG_HANDLE aes_ = nullptr;
  ULONG shaObjLen_ = 0;
  ULONG hmacObjLen_ = 0;
  ULONG aesObjLen_ = 0;

  void close() {
    if (aes_ != nullptr) {
      BCryptCloseAlgorithmProvider(aes_, 0);
      aes_ = nullptr;
    }
    if (ecdh_ != nullptr) {
      BCryptCloseAlgorithmProvider(ecdh_, 0);
      ecdh_ = nullptr;
    }
    if (hmac_ != nullptr) {
      BCryptCloseAlgorithmProvider(hmac_, 0);
      hmac_ = nullptr;
    }
    if (sha_ != nullptr) {
      BCryptCloseAlgorithmProvider(sha_, 0);
      sha_ = nullptr;
    }
  }

  static bool propUlong(BCRYPT_ALG_HANDLE alg, LPCWSTR name, ULONG& value) {
    ULONG cb = 0;
    const NTSTATUS st =
        BCryptGetProperty(alg, name, reinterpret_cast<PUCHAR>(&value), sizeof(value), &cb, 0);
    return BCRYPT_SUCCESS(st) && cb == sizeof(value);
  }

  static bool exportBlob(BCRYPT_KEY_HANDLE key, LPCWSTR type, std::vector<UCHAR>& blob) {
    ULONG cb = 0;
    NTSTATUS st = BCryptExportKey(key, nullptr, type, nullptr, 0, &cb, 0);
    if (!BCRYPT_SUCCESS(st) || cb == 0) return false;
    blob.assign(cb, 0);
    st = BCryptExportKey(key, nullptr, type, blob.data(), cb, &cb, 0);
    if (!BCRYPT_SUCCESS(st)) {
      wipeVec(blob);
      return false;
    }
    blob.resize(cb);
    return true;
  }

  bool hash(BCRYPT_ALG_HANDLE alg, ULONG objLen, PUCHAR secret, ULONG cbSecret, const Bytes& data,
            Bytes& out) {
    ULONG cbData = 0;
    if (!toUlong(data.size(), cbData) || objLen == 0) return false;
    std::vector<UCHAR> obj(objLen);
    bool ok = false;
    {
      HashHandle hh;
      NTSTATUS st = BCryptCreateHash(alg, &hh.h, obj.data(), objLen, secret, cbSecret, 0);
      if (BCRYPT_SUCCESS(st)) {
        st = BCryptHashData(hh.h, ptrOf(data), cbData, 0);
      }
      if (BCRYPT_SUCCESS(st)) {
        out.resize(kShaLen);
        st = BCryptFinishHash(hh.h, out.data(), kShaLen, 0);
        ok = BCRYPT_SUCCESS(st);
      }
    }
    wipeVec(obj);
    if (!ok) wipeBytes(out);
    return ok;
  }

  bool importAes(const Bytes& key, KeyHandle& kh, std::vector<UCHAR>& obj) {
    if (aesObjLen_ == 0) return false;
    obj.assign(aesObjLen_, 0);
    ULONG cbKey = 0;
    if (!toUlong(key.size(), cbKey)) return false;
    const NTSTATUS st =
        BCryptGenerateSymmetricKey(aes_, &kh.h, obj.data(), aesObjLen_, ptrOf(key), cbKey, 0);
    return BCRYPT_SUCCESS(st);
  }

  bool gcm(bool encrypt, const Bytes& key, const Bytes& nonce, const Bytes& extra, const Bytes& input,
           Bytes& out) {
    if (key.size() != 32 || nonce.size() != 12) return false;
    ULONG cbExtra = 0;
    ULONG cbNonce = 0;
    ULONG cbIn = 0;
    if (!toUlong(extra.size(), cbExtra) || !toUlong(nonce.size(), cbNonce) || !toUlong(input.size(), cbIn)) {
      return false;
    }

    std::vector<UCHAR> obj;
    Bytes nonceCopy = nonce;
    Bytes extraCopy = extra;
    bool ok = false;
    {
      KeyHandle kh;
      if (importAes(key, kh, obj)) {
        BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO auth;
        BCRYPT_INIT_AUTH_MODE_INFO(auth);
        auth.pbNonce = ptrOf(nonceCopy);
        auth.cbNonce = cbNonce;
        auth.pbAuthData = ptrOf(extraCopy);
        auth.cbAuthData = cbExtra;

        if (encrypt) {
          Bytes tag(kGcmTagLen, 0);
          auth.pbTag = tag.data();
          auth.cbTag = kGcmTagLen;
          out.resize(input.size() + kGcmTagLen);
          ULONG cbOut = 0;
          const NTSTATUS st =
              BCryptEncrypt(kh.h, ptrOf(input), cbIn, &auth, nullptr, 0, ptrOf(out), cbIn, &cbOut, 0);
          if (BCRYPT_SUCCESS(st) && cbOut == cbIn) {
            for (ULONG i = 0; i < kGcmTagLen; ++i) out[input.size() + i] = tag[i];
            ok = true;
          }
          wipeBytes(tag);
        } else {
          const std::size_t plainLen = input.size() - kGcmTagLen;
          ULONG cbPlain = 0;
          if (toUlong(plainLen, cbPlain)) {
            Bytes tag(input.end() - static_cast<std::ptrdiff_t>(kGcmTagLen), input.end());
            Bytes cipher(input.begin(), input.begin() + static_cast<std::ptrdiff_t>(plainLen));
            auth.pbTag = ptrOf(tag);
            auth.cbTag = kGcmTagLen;
            out.resize(plainLen);
            ULONG cbOut = 0;
            const NTSTATUS st = BCryptDecrypt(kh.h, ptrOf(cipher), cbPlain, &auth, nullptr, 0,
                                              ptrOf(out), cbPlain, &cbOut, 0);
            if (BCRYPT_SUCCESS(st) && cbOut == cbPlain) ok = true;
            wipeBytes(tag);
            wipeBytes(cipher);
          }
        }
      }
    }

    wipeVec(obj);
    wipeBytes(nonceCopy);
    wipeBytes(extraCopy);
    if (!ok) wipeBytes(out);
    return ok;
  }
};

}  // namespace

std::unique_ptr<mk::sync::Crypto> makeCrypto() {
  auto crypto = std::make_unique<CngCrypto>();
  if (!crypto->init()) return nullptr;
  return crypto;
}

}  // namespace mk::win

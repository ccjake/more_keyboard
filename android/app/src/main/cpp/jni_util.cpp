#include "jni_util.h"

#include <climits>

namespace {

JavaVM* g_vm = nullptr;
jclass g_crypto = nullptr;
jmethodID g_random = nullptr;
jmethodID g_sha256 = nullptr;
jmethodID g_hmac = nullptr;
jmethodID g_generate = nullptr;
jmethodID g_agree = nullptr;
jmethodID g_seal = nullptr;
jmethodID g_open = nullptr;

class JniCrypto final : public mk::sync::Crypto {
 public:
  bool random(std::size_t size, mk::sync::Bytes& out) override {
    out.clear();
    if (size > static_cast<std::size_t>(INT32_MAX) || g_crypto == nullptr || g_random == nullptr) {
      return false;
    }
    bool attached = false;
    JNIEnv* env = envNow(&attached);
    if (env == nullptr) return false;
    jobject result = env->CallStaticObjectMethod(g_crypto, g_random, static_cast<jint>(size));
    const bool ok = copyJavaResult(env, result, out) && out.size() == size;
    if (!ok) wipeBytes(out);
    detachIf(attached);
    return ok;
  }

  bool sha256(const mk::sync::Bytes& data, mk::sync::Bytes& out) override {
    return hashCall(g_sha256, data, out);
  }

  bool hmacSha256(const mk::sync::Bytes& key, const mk::sync::Bytes& data, mk::sync::Bytes& out) override {
    out.clear();
    if (g_crypto == nullptr || g_hmac == nullptr) return false;
    bool attached = false;
    JNIEnv* env = envNow(&attached);
    if (env == nullptr) return false;
    jbyteArray keyArr = toJavaBytes(env, key);
    jbyteArray dataArr = toJavaBytes(env, data);
    bool ok = false;
    if (keyArr != nullptr && dataArr != nullptr) {
      jobject result = env->CallStaticObjectMethod(g_crypto, g_hmac, keyArr, dataArr);
      ok = copyJavaResult(env, result, out) && out.size() == 32;
    } else {
      clearFailed(env);
    }
    if (keyArr != nullptr) env->DeleteLocalRef(keyArr);
    if (dataArr != nullptr) env->DeleteLocalRef(dataArr);
    if (!ok) wipeBytes(out);
    detachIf(attached);
    return ok;
  }

  bool generateKeyPair(mk::sync::Bytes& privateKey, mk::sync::Bytes& publicKey) override {
    privateKey.clear();
    publicKey.clear();
    if (g_crypto == nullptr || g_generate == nullptr) return false;
    bool attached = false;
    JNIEnv* env = envNow(&attached);
    if (env == nullptr) return false;
    jobject result = env->CallStaticObjectMethod(g_crypto, g_generate);
    bool ok = false;
    if (result != nullptr && !failed(env)) {
      auto array = static_cast<jobjectArray>(result);
      const jsize n = env->GetArrayLength(array);
      if (!failed(env) && n == 2) {
        jobject priv = env->GetObjectArrayElement(array, 0);
        jobject pub = env->GetObjectArrayElement(array, 1);
        if (!failed(env) && priv != nullptr && pub != nullptr) {
          ok = fromJavaBytes(env, static_cast<jbyteArray>(priv), privateKey) &&
               fromJavaBytes(env, static_cast<jbyteArray>(pub), publicKey) && publicKey.size() == 65 &&
               publicKey[0] == 4;
        } else {
          clearFailed(env);
        }
        if (priv != nullptr) env->DeleteLocalRef(priv);
        if (pub != nullptr) env->DeleteLocalRef(pub);
      } else {
        clearFailed(env);
      }
      env->DeleteLocalRef(result);
    } else {
      clearFailed(env);
    }
    if (!ok) {
      wipeBytes(privateKey);
      wipeBytes(publicKey);
    }
    detachIf(attached);
    return ok;
  }

  bool agree(const mk::sync::Bytes& privateKey, const mk::sync::Bytes& peerPublic,
             mk::sync::Bytes& secret) override {
    secret.clear();
    if (g_crypto == nullptr || g_agree == nullptr) return false;
    bool attached = false;
    JNIEnv* env = envNow(&attached);
    if (env == nullptr) return false;
    jbyteArray privArr = toJavaBytes(env, privateKey);
    jbyteArray pubArr = toJavaBytes(env, peerPublic);
    bool ok = false;
    if (privArr != nullptr && pubArr != nullptr) {
      jobject result = env->CallStaticObjectMethod(g_crypto, g_agree, privArr, pubArr);
      ok = copyJavaResult(env, result, secret) && secret.size() == 32;
    } else {
      clearFailed(env);
    }
    if (privArr != nullptr) env->DeleteLocalRef(privArr);
    if (pubArr != nullptr) env->DeleteLocalRef(pubArr);
    if (!ok) wipeBytes(secret);
    detachIf(attached);
    return ok;
  }

  bool seal(const mk::sync::Bytes& key, const mk::sync::Bytes& nonce, const mk::sync::Bytes& extra,
            const mk::sync::Bytes& plain, mk::sync::Bytes& out) override {
    return gcmCall(g_seal, key, nonce, extra, plain, out);
  }

  bool open(const mk::sync::Bytes& key, const mk::sync::Bytes& nonce, const mk::sync::Bytes& extra,
            const mk::sync::Bytes& sealed, mk::sync::Bytes& out) override {
    return gcmCall(g_open, key, nonce, extra, sealed, out);
  }

 private:
  bool hashCall(jmethodID method, const mk::sync::Bytes& data, mk::sync::Bytes& out) {
    out.clear();
    if (g_crypto == nullptr || method == nullptr) return false;
    bool attached = false;
    JNIEnv* env = envNow(&attached);
    if (env == nullptr) return false;
    jbyteArray dataArr = toJavaBytes(env, data);
    bool ok = false;
    if (dataArr != nullptr) {
      jobject result = env->CallStaticObjectMethod(g_crypto, method, dataArr);
      ok = copyJavaResult(env, result, out) && out.size() == 32;
      env->DeleteLocalRef(dataArr);
    } else {
      clearFailed(env);
    }
    if (!ok) wipeBytes(out);
    detachIf(attached);
    return ok;
  }

  bool gcmCall(jmethodID method, const mk::sync::Bytes& key, const mk::sync::Bytes& nonce,
               const mk::sync::Bytes& extra, const mk::sync::Bytes& data, mk::sync::Bytes& out) {
    out.clear();
    if (g_crypto == nullptr || method == nullptr) return false;
    bool attached = false;
    JNIEnv* env = envNow(&attached);
    if (env == nullptr) return false;
    jbyteArray keyArr = toJavaBytes(env, key);
    jbyteArray nonceArr = toJavaBytes(env, nonce);
    jbyteArray extraArr = toJavaBytes(env, extra);
    jbyteArray dataArr = toJavaBytes(env, data);
    bool ok = false;
    if (keyArr != nullptr && nonceArr != nullptr && extraArr != nullptr && dataArr != nullptr) {
      jobject result = env->CallStaticObjectMethod(g_crypto, method, keyArr, nonceArr, extraArr, dataArr);
      ok = copyJavaResult(env, result, out);
    } else {
      clearFailed(env);
    }
    if (keyArr != nullptr) env->DeleteLocalRef(keyArr);
    if (nonceArr != nullptr) env->DeleteLocalRef(nonceArr);
    if (extraArr != nullptr) env->DeleteLocalRef(extraArr);
    if (dataArr != nullptr) env->DeleteLocalRef(dataArr);
    if (!ok) wipeBytes(out);
    detachIf(attached);
    return ok;
  }
};

JniCrypto g_cryptoImpl;

}  // namespace

void wipeBytes(mk::sync::Bytes& data) {
  if (!data.empty()) {
    volatile std::uint8_t* p = data.data();
    for (std::size_t i = 0; i < data.size(); ++i) p[i] = 0;
  }
  data.clear();
}

void wipeRaw(void* data, std::size_t size) {
  if (data == nullptr || size == 0) return;
  volatile std::uint8_t* p = static_cast<std::uint8_t*>(data);
  for (std::size_t i = 0; i < size; ++i) p[i] = 0;
}

bool failed(JNIEnv* env) { return env != nullptr && env->ExceptionCheck() == JNI_TRUE; }

void clearFailed(JNIEnv* env) {
  if (failed(env)) env->ExceptionClear();
}

JNIEnv* envNow(bool* attached) {
  if (attached != nullptr) *attached = false;
  if (g_vm == nullptr) return nullptr;
  JNIEnv* env = nullptr;
  const jint rc = g_vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
  if (rc == JNI_OK) return env;
  if (rc != JNI_EDETACHED) return nullptr;
  if (g_vm->AttachCurrentThread(&env, nullptr) != JNI_OK) return nullptr;
  if (attached != nullptr) *attached = true;
  return env;
}

void detachIf(bool attached) {
  if (attached && g_vm != nullptr) g_vm->DetachCurrentThread();
}

jbyteArray toJavaBytes(JNIEnv* env, const std::uint8_t* data, std::size_t size) {
  if (env == nullptr || size > static_cast<std::size_t>(INT32_MAX)) return nullptr;
  const jsize length = static_cast<jsize>(size);
  jbyteArray array = env->NewByteArray(length);
  if (array == nullptr || failed(env)) {
    clearFailed(env);
    return nullptr;
  }
  if (length > 0 && data != nullptr) {
    env->SetByteArrayRegion(array, 0, length, reinterpret_cast<const jbyte*>(data));
    if (failed(env)) {
      clearFailed(env);
      env->DeleteLocalRef(array);
      return nullptr;
    }
  }
  return array;
}

jbyteArray toJavaBytes(JNIEnv* env, const mk::sync::Bytes& data) {
  return toJavaBytes(env, data.empty() ? nullptr : data.data(), data.size());
}

jbyteArray toJavaBytes(JNIEnv* env, const std::string& text) {
  return toJavaBytes(env, reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
}

bool fromJavaBytes(JNIEnv* env, jbyteArray array, mk::sync::Bytes& out) {
  out.clear();
  if (env == nullptr || array == nullptr) return false;
  const jsize length = env->GetArrayLength(array);
  if (failed(env) || length < 0) {
    clearFailed(env);
    return false;
  }
  if (length == 0) return true;
  out.resize(static_cast<std::size_t>(length));
  env->GetByteArrayRegion(array, 0, length, reinterpret_cast<jbyte*>(out.data()));
  if (failed(env)) {
    clearFailed(env);
    wipeBytes(out);
    return false;
  }
  return true;
}

bool fromJavaBytes(JNIEnv* env, jbyteArray array, std::string& out) {
  mk::sync::Bytes bytes;
  if (!fromJavaBytes(env, array, bytes)) return false;
  out.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
  wipeBytes(bytes);
  return true;
}

bool copyJavaResult(JNIEnv* env, jobject result, mk::sync::Bytes& out) {
  out.clear();
  if (result == nullptr || failed(env)) {
    clearFailed(env);
    return false;
  }
  const bool ok = fromJavaBytes(env, static_cast<jbyteArray>(result), out);
  env->DeleteLocalRef(result);
  return ok;
}

void appendU32(mk::sync::Bytes& out, std::uint32_t value) {
  out.push_back(static_cast<std::uint8_t>(value >> 24));
  out.push_back(static_cast<std::uint8_t>(value >> 16));
  out.push_back(static_cast<std::uint8_t>(value >> 8));
  out.push_back(static_cast<std::uint8_t>(value));
}

void appendBlob(mk::sync::Bytes& out, const std::uint8_t* data, std::size_t size) {
  appendU32(out, static_cast<std::uint32_t>(size));
  if (size > 0 && data != nullptr) out.insert(out.end(), data, data + size);
}

void appendBlob(mk::sync::Bytes& out, const mk::sync::Bytes& data) {
  appendBlob(out, data.empty() ? nullptr : data.data(), data.size());
}

void appendBlob(mk::sync::Bytes& out, const std::string& text) {
  appendBlob(out, reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
}

bool cacheClass(JNIEnv* env, const char* name, jclass& out) {
  jclass local = env->FindClass(name);
  if (local == nullptr || failed(env)) {
    clearFailed(env);
    return false;
  }
  out = static_cast<jclass>(env->NewGlobalRef(local));
  env->DeleteLocalRef(local);
  if (out == nullptr || failed(env)) {
    clearFailed(env);
    out = nullptr;
    return false;
  }
  return true;
}

bool cacheMethod(JNIEnv* env, jclass cls, const char* name, const char* sig, jmethodID& out, bool isStatic) {
  out = isStatic ? env->GetStaticMethodID(cls, name, sig) : env->GetMethodID(cls, name, sig);
  if (out == nullptr || failed(env)) {
    clearFailed(env);
    out = nullptr;
    return false;
  }
  return true;
}

mk::sync::Crypto& jniCrypto() { return g_cryptoImpl; }

bool jniInitCrypto(JNIEnv* env) {
  if (env == nullptr) return false;
  return cacheClass(env, "io/github/ccjake/morekeyboard/SyncCrypto", g_crypto) &&
         cacheMethod(env, g_crypto, "random", "(I)[B", g_random, true) &&
         cacheMethod(env, g_crypto, "sha256", "([B)[B", g_sha256, true) &&
         cacheMethod(env, g_crypto, "hmacSha256", "([B[B)[B", g_hmac, true) &&
         cacheMethod(env, g_crypto, "generateKeyPair", "()[[B", g_generate, true) &&
         cacheMethod(env, g_crypto, "agree", "([B[B)[B", g_agree, true) &&
         cacheMethod(env, g_crypto, "seal", "([B[B[B[B)[B", g_seal, true) &&
         cacheMethod(env, g_crypto, "open", "([B[B[B[B)[B", g_open, true);
}

extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void*) {
  g_vm = vm;
  JNIEnv* env = nullptr;
  if (vm == nullptr || vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK || env == nullptr) {
    return JNI_ERR;
  }
  if (!jniInitCrypto(env) || !jniInitSync(env)) return JNI_ERR;
  return JNI_VERSION_1_6;
}

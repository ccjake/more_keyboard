#include "mk/sync.h"

#include <jni.h>

#include <climits>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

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
jclass g_lookup = nullptr;
jmethodID g_lookupKey = nullptr;

std::mutex g_mutex;
jlong g_next = 1;

struct ChannelHolder {
  std::unique_ptr<mk::sync::Channel> channel;
  jobject keys = nullptr;
};

std::unordered_map<jlong, ChannelHolder> g_channels;
std::unordered_map<jlong, std::unique_ptr<mk::sync::ClipboardGate>> g_gates;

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

jlong nextHandle() {
  const jlong handle = g_next;
  ++g_next;
  if (g_next <= 0) g_next = 1;
  return handle;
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

void wipeEvent(mk::sync::Event& event) {
  if (!event.text.empty()) {
    wipeRaw(&event.text[0], event.text.size());
    event.text.clear();
  }
  wipeBytes(event.key);
}

mk::sync::Bytes encodeOutput(mk::sync::Output& output) {
  mk::sync::Bytes encoded;
  appendBlob(encoded, output.send);
  wipeBytes(output.send);
  for (auto& event : output.events) {
    encoded.push_back(static_cast<std::uint8_t>(event.kind));
    appendBlob(encoded, event.text);
    appendBlob(encoded, event.peer.id);
    appendBlob(encoded, event.peer.name);
    appendBlob(encoded, event.key);
    wipeEvent(event);
  }
  output.events.clear();
  return encoded;
}

jbyteArray emptyOutput(JNIEnv* env) {
  if (env == nullptr) return nullptr;
  jbyteArray array = env->NewByteArray(0);
  if (array == nullptr || failed(env)) {
    clearFailed(env);
    return nullptr;
  }
  return array;
}

jbyteArray outputBytes(JNIEnv* env, mk::sync::Output& output) {
  mk::sync::Bytes encoded = encodeOutput(output);
  jbyteArray array = toJavaBytes(env, encoded);
  wipeBytes(encoded);
  if (array == nullptr) return emptyOutput(env);
  return array;
}

ChannelHolder* findChannel(jlong handle) {
  if (handle == 0) return nullptr;
  const auto it = g_channels.find(handle);
  if (it == g_channels.end()) return nullptr;
  return &it->second;
}

mk::sync::ClipboardGate* findGate(jlong handle) {
  if (handle == 0) return nullptr;
  const auto it = g_gates.find(handle);
  if (it == g_gates.end()) return nullptr;
  return it->second.get();
}

mk::sync::Channel::KeyLookup makeLookup(jobject keys) {
  return [keys](const std::string& deviceId) -> mk::sync::Bytes {
    mk::sync::Bytes out;
    if (keys == nullptr || g_lookup == nullptr || g_lookupKey == nullptr) return out;
    bool attached = false;
    JNIEnv* env = envNow(&attached);
    if (env == nullptr) return out;
    jbyteArray idArr = toJavaBytes(env, deviceId);
    if (idArr == nullptr) {
      detachIf(attached);
      return out;
    }
    jobject result = env->CallObjectMethod(keys, g_lookupKey, idArr);
    env->DeleteLocalRef(idArr);
    if (result == nullptr || failed(env)) {
      clearFailed(env);
      detachIf(attached);
      return out;
    }
    if (!fromJavaBytes(env, static_cast<jbyteArray>(result), out) || out.size() != 32) wipeBytes(out);
    env->DeleteLocalRef(result);
    detachIf(attached);
    return out;
  };
}

jobject keepKeys(JNIEnv* env, jobject keys) {
  if (env == nullptr || keys == nullptr) return nullptr;
  jobject global = env->NewGlobalRef(keys);
  if (global == nullptr || failed(env)) {
    clearFailed(env);
    return nullptr;
  }
  return global;
}

void dropKeys(JNIEnv* env, jobject keys) {
  if (env != nullptr && keys != nullptr) env->DeleteGlobalRef(keys);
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

}  // namespace

extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void*) {
  g_vm = vm;
  JNIEnv* env = nullptr;
  if (vm == nullptr || vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK || env == nullptr) {
    return JNI_ERR;
  }
  if (!cacheClass(env, "io/github/ccjake/morekeyboard/SyncCrypto", g_crypto) ||
      !cacheMethod(env, g_crypto, "random", "(I)[B", g_random, true) ||
      !cacheMethod(env, g_crypto, "sha256", "([B)[B", g_sha256, true) ||
      !cacheMethod(env, g_crypto, "hmacSha256", "([B[B)[B", g_hmac, true) ||
      !cacheMethod(env, g_crypto, "generateKeyPair", "()[[B", g_generate, true) ||
      !cacheMethod(env, g_crypto, "agree", "([B[B)[B", g_agree, true) ||
      !cacheMethod(env, g_crypto, "seal", "([B[B[B[B)[B", g_seal, true) ||
      !cacheMethod(env, g_crypto, "open", "([B[B[B[B)[B", g_open, true) ||
      !cacheClass(env, "io/github/ccjake/morekeyboard/NativeSync$KeyLookup", g_lookup) ||
      !cacheMethod(env, g_lookup, "key", "([B)[B", g_lookupKey, false)) {
    return JNI_ERR;
  }
  return JNI_VERSION_1_6;
}

extern "C" JNIEXPORT jlong JNICALL Java_io_github_ccjake_morekeyboard_NativeSync_connect(
    JNIEnv* env, jclass, jbyteArray selfId, jbyteArray selfName, jbyteArray peerId, jobject keys) {
  try {
    std::string id;
    std::string name;
    std::string peer;
    if (!fromJavaBytes(env, selfId, id) || !fromJavaBytes(env, selfName, name) ||
        !fromJavaBytes(env, peerId, peer)) {
      return 0;
    }
    jobject global = keepKeys(env, keys);
    if (keys != nullptr && global == nullptr) return 0;
    ChannelHolder holder;
    holder.keys = global;
    holder.channel = std::make_unique<mk::sync::Channel>(
        mk::sync::Channel::connect(g_cryptoImpl, mk::sync::Device{id, name}, peer, makeLookup(global)));
    std::lock_guard<std::mutex> lock(g_mutex);
    const jlong handle = nextHandle();
    g_channels.emplace(handle, std::move(holder));
    return handle;
  } catch (...) {
    return 0;
  }
}

extern "C" JNIEXPORT jlong JNICALL Java_io_github_ccjake_morekeyboard_NativeSync_pair(JNIEnv* env, jclass,
                                                                                    jbyteArray selfId,
                                                                                    jbyteArray selfName) {
  try {
    std::string id;
    std::string name;
    if (!fromJavaBytes(env, selfId, id) || !fromJavaBytes(env, selfName, name)) return 0;
    ChannelHolder holder;
    holder.channel = std::make_unique<mk::sync::Channel>(
        mk::sync::Channel::pair(g_cryptoImpl, mk::sync::Device{id, name}));
    std::lock_guard<std::mutex> lock(g_mutex);
    const jlong handle = nextHandle();
    g_channels.emplace(handle, std::move(holder));
    return handle;
  } catch (...) {
    return 0;
  }
}

extern "C" JNIEXPORT jlong JNICALL Java_io_github_ccjake_morekeyboard_NativeSync_accept(
    JNIEnv* env, jclass, jbyteArray selfId, jbyteArray selfName, jobject keys, jboolean allowPairing) {
  try {
    std::string id;
    std::string name;
    if (!fromJavaBytes(env, selfId, id) || !fromJavaBytes(env, selfName, name)) return 0;
    jobject global = keepKeys(env, keys);
    if (keys != nullptr && global == nullptr) return 0;
    ChannelHolder holder;
    holder.keys = global;
    holder.channel = std::make_unique<mk::sync::Channel>(mk::sync::Channel::accept(
        g_cryptoImpl, mk::sync::Device{id, name}, makeLookup(global), allowPairing == JNI_TRUE));
    std::lock_guard<std::mutex> lock(g_mutex);
    const jlong handle = nextHandle();
    g_channels.emplace(handle, std::move(holder));
    return handle;
  } catch (...) {
    return 0;
  }
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_io_github_ccjake_morekeyboard_NativeSync_start(JNIEnv* env, jclass,
                                                                                          jlong channel) {
  try {
    std::lock_guard<std::mutex> lock(g_mutex);
    ChannelHolder* holder = findChannel(channel);
    if (holder == nullptr || !holder->channel) return emptyOutput(env);
    mk::sync::Output output = holder->channel->start();
    return outputBytes(env, output);
  } catch (...) {
    return emptyOutput(env);
  }
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_io_github_ccjake_morekeyboard_NativeSync_receive(
    JNIEnv* env, jclass, jlong channel, jbyteArray data, jint size) {
  try {
    mk::sync::Bytes bytes;
    if (size < 0) return emptyOutput(env);
    if (size > 0) {
      if (data == nullptr) return emptyOutput(env);
      const jsize length = env->GetArrayLength(data);
      if (failed(env) || length < size) {
        clearFailed(env);
        return emptyOutput(env);
      }
      bytes.resize(static_cast<std::size_t>(size));
      env->GetByteArrayRegion(data, 0, size, reinterpret_cast<jbyte*>(bytes.data()));
      if (failed(env)) {
        clearFailed(env);
        wipeBytes(bytes);
        return emptyOutput(env);
      }
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    ChannelHolder* holder = findChannel(channel);
    if (holder == nullptr || !holder->channel) {
      wipeBytes(bytes);
      return emptyOutput(env);
    }
    mk::sync::Output output =
        holder->channel->receive(bytes.empty() ? nullptr : bytes.data(), bytes.size());
    wipeBytes(bytes);
    return outputBytes(env, output);
  } catch (...) {
    return emptyOutput(env);
  }
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_io_github_ccjake_morekeyboard_NativeSync_confirm(
    JNIEnv* env, jclass, jlong channel, jboolean sameCode) {
  try {
    std::lock_guard<std::mutex> lock(g_mutex);
    ChannelHolder* holder = findChannel(channel);
    if (holder == nullptr || !holder->channel) return emptyOutput(env);
    mk::sync::Output output = holder->channel->confirm(sameCode == JNI_TRUE);
    return outputBytes(env, output);
  } catch (...) {
    return emptyOutput(env);
  }
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_io_github_ccjake_morekeyboard_NativeSync_sendText(
    JNIEnv* env, jclass, jlong channel, jbyteArray text) {
  try {
    std::string plain;
    if (!fromJavaBytes(env, text, plain)) return emptyOutput(env);
    std::lock_guard<std::mutex> lock(g_mutex);
    ChannelHolder* holder = findChannel(channel);
    if (holder == nullptr || !holder->channel) {
      if (!plain.empty()) wipeRaw(&plain[0], plain.size());
      return emptyOutput(env);
    }
    mk::sync::Output output = holder->channel->sendText(plain);
    if (!plain.empty()) wipeRaw(&plain[0], plain.size());
    return outputBytes(env, output);
  } catch (...) {
    return emptyOutput(env);
  }
}

extern "C" JNIEXPORT void JNICALL Java_io_github_ccjake_morekeyboard_NativeSync_destroy(JNIEnv* env, jclass,
                                                                                      jlong channel) {
  try {
    jobject keys = nullptr;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      const auto it = g_channels.find(channel);
      if (it == g_channels.end()) return;
      keys = it->second.keys;
      it->second.keys = nullptr;
      g_channels.erase(it);
    }
    dropKeys(env, keys);
  } catch (...) {
  }
}

extern "C" JNIEXPORT jlong JNICALL Java_io_github_ccjake_morekeyboard_NativeSync_createGate(JNIEnv*, jclass) {
  try {
    auto gate = std::make_unique<mk::sync::ClipboardGate>();
    std::lock_guard<std::mutex> lock(g_mutex);
    const jlong handle = nextHandle();
    g_gates.emplace(handle, std::move(gate));
    return handle;
  } catch (...) {
    return 0;
  }
}

extern "C" JNIEXPORT jboolean JNICALL Java_io_github_ccjake_morekeyboard_NativeSync_onLocal(
    JNIEnv* env, jclass, jlong gate, jbyteArray text, jboolean sensitive) {
  try {
    std::string plain;
    if (!fromJavaBytes(env, text, plain)) return JNI_FALSE;
    std::lock_guard<std::mutex> lock(g_mutex);
    mk::sync::ClipboardGate* holder = findGate(gate);
    const bool send = holder != nullptr && holder->onLocal(plain, sensitive == JNI_TRUE);
    if (!plain.empty()) wipeRaw(&plain[0], plain.size());
    return send ? JNI_TRUE : JNI_FALSE;
  } catch (...) {
    return JNI_FALSE;
  }
}

extern "C" JNIEXPORT jboolean JNICALL Java_io_github_ccjake_morekeyboard_NativeSync_onRemote(JNIEnv* env, jclass,
                                                                                           jlong gate,
                                                                                           jbyteArray text) {
  try {
    std::string plain;
    if (!fromJavaBytes(env, text, plain)) return JNI_FALSE;
    std::lock_guard<std::mutex> lock(g_mutex);
    mk::sync::ClipboardGate* holder = findGate(gate);
    const bool put = holder != nullptr && holder->onRemote(plain);
    if (!plain.empty()) wipeRaw(&plain[0], plain.size());
    return put ? JNI_TRUE : JNI_FALSE;
  } catch (...) {
    return JNI_FALSE;
  }
}

extern "C" JNIEXPORT void JNICALL Java_io_github_ccjake_morekeyboard_NativeSync_destroyGate(JNIEnv*, jclass,
                                                                                          jlong gate) {
  try {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_gates.erase(gate);
  } catch (...) {
  }
}

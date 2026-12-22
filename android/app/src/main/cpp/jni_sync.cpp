#include "jni_util.h"
#include "mk/sync.h"

#include <jni.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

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

jlong nextHandle() {
  const jlong handle = g_next;
  ++g_next;
  if (g_next <= 0) g_next = 1;
  return handle;
}

void wipeEvent(mk::sync::Event& event) {
  if (!event.text.empty()) {
    wipeRaw(&event.text[0], event.text.size());
    event.text.clear();
  }
  wipeBytes(event.data);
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
    appendBlob(encoded, event.data);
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

// missed: the device ids (32 characters each) one after the other.
std::vector<std::string> splitIds(JNIEnv* env, jbyteArray missed) {
  std::string joined;
  if (missed != nullptr && !fromJavaBytes(env, missed, joined)) joined.clear();
  std::vector<std::string> ids;
  for (std::size_t at = 0; at + 32 <= joined.size(); at += 32) ids.push_back(joined.substr(at, 32));
  return ids;
}

mk::sync::Channel::KeyLookup makeLookup(jobject keys) {
  return [keys](const std::string& deviceId, mk::sync::KeyKind kind) -> mk::sync::Bytes {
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
    jobject result = env->CallObjectMethod(keys, g_lookupKey, idArr, static_cast<jint>(kind));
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

bool readSelf(JNIEnv* env, jbyteArray selfId, jbyteArray selfName, jbyteArray identity, mk::sync::Self& self) {
  if (!fromJavaBytes(env, selfId, self.device.id) || !fromJavaBytes(env, selfName, self.device.name) ||
      !fromJavaBytes(env, identity, self.identity)) {
    wipeBytes(self.identity);
    return false;
  }
  return true;
}

void wipeSelf(mk::sync::Self& self) { wipeBytes(self.identity); }

bool keyKindOf(jint kind, mk::sync::KeyKind& out) {
  if (kind == static_cast<jint>(mk::sync::KeyKind::Old)) {
    out = mk::sync::KeyKind::Old;
    return true;
  }
  if (kind == static_cast<jint>(mk::sync::KeyKind::Identity)) {
    out = mk::sync::KeyKind::Identity;
    return true;
  }
  return false;
}

}  // namespace

bool jniInitSync(JNIEnv* env) {
  if (env == nullptr) return false;
  return cacheClass(env, "io/github/ccjake/morekeyboard/NativeSync$KeyLookup", g_lookup) &&
         cacheMethod(env, g_lookup, "key", "([BI)[B", g_lookupKey, false);
}

extern "C" JNIEXPORT jlong JNICALL Java_io_github_ccjake_morekeyboard_NativeSync_connect(
    JNIEnv* env, jclass, jbyteArray selfId, jbyteArray selfName, jbyteArray identity, jbyteArray peerId, jint kind,
    jobject keys, jint protocol) {
  try {
    mk::sync::Self self;
    std::string peer;
    mk::sync::KeyKind keyKind = mk::sync::KeyKind::Old;
    if (!readSelf(env, selfId, selfName, identity, self) || !fromJavaBytes(env, peerId, peer) ||
        !keyKindOf(kind, keyKind)) {
      wipeSelf(self);
      return 0;
    }
    jobject global = keepKeys(env, keys);
    if (keys != nullptr && global == nullptr) {
      wipeSelf(self);
      return 0;
    }
    ChannelHolder holder;
    holder.keys = global;
    holder.channel = std::make_unique<mk::sync::Channel>(
        mk::sync::Channel::connect(jniCrypto(), self, peer, keyKind, makeLookup(global), protocol));
    wipeSelf(self);
    std::lock_guard<std::mutex> lock(g_mutex);
    const jlong handle = nextHandle();
    g_channels.emplace(handle, std::move(holder));
    return handle;
  } catch (...) {
    return 0;
  }
}

extern "C" JNIEXPORT jlong JNICALL Java_io_github_ccjake_morekeyboard_NativeSync_pair(
    JNIEnv* env, jclass, jbyteArray selfId, jbyteArray selfName, jbyteArray identity, jint protocol) {
  try {
    mk::sync::Self self;
    if (!readSelf(env, selfId, selfName, identity, self)) {
      wipeSelf(self);
      return 0;
    }
    ChannelHolder holder;
    holder.channel = std::make_unique<mk::sync::Channel>(mk::sync::Channel::pair(jniCrypto(), self, protocol));
    wipeSelf(self);
    std::lock_guard<std::mutex> lock(g_mutex);
    const jlong handle = nextHandle();
    g_channels.emplace(handle, std::move(holder));
    return handle;
  } catch (...) {
    return 0;
  }
}

extern "C" JNIEXPORT jlong JNICALL Java_io_github_ccjake_morekeyboard_NativeSync_accept(
    JNIEnv* env, jclass, jbyteArray selfId, jbyteArray selfName, jbyteArray identity, jobject keys,
    jboolean allowPairing) {
  try {
    mk::sync::Self self;
    if (!readSelf(env, selfId, selfName, identity, self)) {
      wipeSelf(self);
      return 0;
    }
    jobject global = keepKeys(env, keys);
    if (keys != nullptr && global == nullptr) {
      wipeSelf(self);
      return 0;
    }
    ChannelHolder holder;
    holder.keys = global;
    holder.channel = std::make_unique<mk::sync::Channel>(
        mk::sync::Channel::accept(jniCrypto(), self, makeLookup(global), allowPairing == JNI_TRUE));
    wipeSelf(self);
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

extern "C" JNIEXPORT jbyteArray JNICALL Java_io_github_ccjake_morekeyboard_NativeSync_sendGroup(
    JNIEnv* env, jclass, jlong channel, jbyteArray list) {
  try {
    mk::sync::Bytes bytes;
    if (!fromJavaBytes(env, list, bytes)) return emptyOutput(env);
    std::lock_guard<std::mutex> lock(g_mutex);
    ChannelHolder* holder = findChannel(channel);
    if (holder == nullptr || !holder->channel) {
      wipeBytes(bytes);
      return emptyOutput(env);
    }
    mk::sync::Output output = holder->channel->sendGroup(bytes);
    wipeBytes(bytes);
    return outputBytes(env, output);
  } catch (...) {
    return emptyOutput(env);
  }
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_io_github_ccjake_morekeyboard_NativeSync_sendWords(
    JNIEnv* env, jclass, jlong channel, jbyteArray message) {
  try {
    mk::sync::Bytes bytes;
    if (!fromJavaBytes(env, message, bytes)) return emptyOutput(env);
    std::lock_guard<std::mutex> lock(g_mutex);
    ChannelHolder* holder = findChannel(channel);
    if (holder == nullptr || !holder->channel) {
      wipeBytes(bytes);
      return emptyOutput(env);
    }
    mk::sync::Output output = holder->channel->sendWords(bytes);
    wipeBytes(bytes);
    return outputBytes(env, output);
  } catch (...) {
    return emptyOutput(env);
  }
}

extern "C" JNIEXPORT jboolean JNICALL Java_io_github_ccjake_morekeyboard_NativeSync_startImage(JNIEnv*, jclass,
                                                                                             jlong channel, jlong gate) {
  try {
    std::lock_guard<std::mutex> lock(g_mutex);
    ChannelHolder* holder = findChannel(channel);
    mk::sync::ClipboardGate* from = findGate(gate);
    if (holder == nullptr || !holder->channel || from == nullptr) return JNI_FALSE;
    return holder->channel->startImage(from->localImage()) ? JNI_TRUE : JNI_FALSE;
  } catch (...) {
    return JNI_FALSE;
  }
}

extern "C" JNIEXPORT jboolean JNICALL Java_io_github_ccjake_morekeyboard_NativeSync_imagePending(JNIEnv*, jclass,
                                                                                               jlong channel) {
  try {
    std::lock_guard<std::mutex> lock(g_mutex);
    ChannelHolder* holder = findChannel(channel);
    return holder != nullptr && holder->channel && holder->channel->imagePending() ? JNI_TRUE : JNI_FALSE;
  } catch (...) {
    return JNI_FALSE;
  }
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_io_github_ccjake_morekeyboard_NativeSync_sendImagePart(JNIEnv* env, jclass,
                                                                                                  jlong channel) {
  try {
    std::lock_guard<std::mutex> lock(g_mutex);
    ChannelHolder* holder = findChannel(channel);
    if (holder == nullptr || !holder->channel) return emptyOutput(env);
    mk::sync::Output output = holder->channel->sendImagePart();
    return outputBytes(env, output);
  } catch (...) {
    return emptyOutput(env);
  }
}

extern "C" JNIEXPORT void JNICALL Java_io_github_ccjake_morekeyboard_NativeSync_dropImages(JNIEnv*, jclass, jlong channel) {
  try {
    std::lock_guard<std::mutex> lock(g_mutex);
    ChannelHolder* holder = findChannel(channel);
    if (holder != nullptr && holder->channel) holder->channel->dropImages();
  } catch (...) {
  }
}

extern "C" JNIEXPORT jint JNICALL Java_io_github_ccjake_morekeyboard_NativeSync_protocol(JNIEnv*, jclass, jlong channel) {
  try {
    std::lock_guard<std::mutex> lock(g_mutex);
    ChannelHolder* holder = findChannel(channel);
    return holder != nullptr && holder->channel ? holder->channel->protocol() : 0;
  } catch (...) {
    return 0;
  }
}

extern "C" JNIEXPORT jboolean JNICALL Java_io_github_ccjake_morekeyboard_NativeSync_words(JNIEnv*, jclass,
                                                                                        jlong channel) {
  try {
    std::lock_guard<std::mutex> lock(g_mutex);
    ChannelHolder* holder = findChannel(channel);
    if (holder == nullptr || !holder->channel) return JNI_FALSE;
    return holder->channel->words() ? JNI_TRUE : JNI_FALSE;
  } catch (...) {
    return JNI_FALSE;
  }
}

extern "C" JNIEXPORT jboolean JNICALL Java_io_github_ccjake_morekeyboard_NativeSync_silent(JNIEnv*, jclass,
                                                                                         jlong channel) {
  try {
    std::lock_guard<std::mutex> lock(g_mutex);
    ChannelHolder* holder = findChannel(channel);
    if (holder == nullptr || !holder->channel) return JNI_FALSE;
    return holder->channel->silent() ? JNI_TRUE : JNI_FALSE;
  } catch (...) {
    return JNI_FALSE;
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
    JNIEnv* env, jclass, jlong gate, jbyteArray text, jboolean sensitive, jbyteArray missed) {
  try {
    std::string plain;
    if (!fromJavaBytes(env, text, plain)) return JNI_FALSE;
    std::vector<std::string> ids = splitIds(env, missed);
    std::lock_guard<std::mutex> lock(g_mutex);
    mk::sync::ClipboardGate* holder = findGate(gate);
    const bool send = holder != nullptr && holder->onLocal(plain, sensitive == JNI_TRUE, std::move(ids));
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

extern "C" JNIEXPORT jbyteArray JNICALL Java_io_github_ccjake_morekeyboard_NativeSync_catchUp(JNIEnv* env, jclass,
                                                                                            jlong gate,
                                                                                            jbyteArray peer) {
  try {
    std::string id;
    if (!fromJavaBytes(env, peer, id)) return emptyOutput(env);
    std::string text;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      mk::sync::ClipboardGate* holder = findGate(gate);
      if (holder != nullptr) text = holder->catchUp(id);
    }
    if (text.empty()) return emptyOutput(env);
    mk::sync::Bytes bytes(text.begin(), text.end());
    wipeRaw(&text[0], text.size());
    jbyteArray array = toJavaBytes(env, bytes);
    wipeBytes(bytes);
    return array != nullptr ? array : emptyOutput(env);
  } catch (...) {
    return emptyOutput(env);
  }
}

extern "C" JNIEXPORT void JNICALL Java_io_github_ccjake_morekeyboard_NativeSync_lost(JNIEnv* env, jclass,
                                                                                    jlong gate, jbyteArray peer) {
  try {
    std::string id;
    if (!fromJavaBytes(env, peer, id)) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    mk::sync::ClipboardGate* holder = findGate(gate);
    if (holder != nullptr) holder->lost(id);
  } catch (...) {
  }
}

extern "C" JNIEXPORT jboolean JNICALL Java_io_github_ccjake_morekeyboard_NativeSync_onLocalImage(
    JNIEnv* env, jclass, jlong gate, jbyteArray image, jbyteArray missed) {
  try {
    mk::sync::Bytes bytes;
    if (!fromJavaBytes(env, image, bytes)) return JNI_FALSE;
    const auto shared = std::make_shared<const mk::sync::Bytes>(std::move(bytes));
    std::vector<std::string> ids = splitIds(env, missed);
    std::lock_guard<std::mutex> lock(g_mutex);
    mk::sync::ClipboardGate* holder = findGate(gate);
    return holder != nullptr && holder->onLocalImage(shared, std::move(ids)) ? JNI_TRUE : JNI_FALSE;
  } catch (...) {
    return JNI_FALSE;
  }
}

extern "C" JNIEXPORT jboolean JNICALL Java_io_github_ccjake_morekeyboard_NativeSync_onRemoteImage(
    JNIEnv* env, jclass, jlong gate, jbyteArray image) {
  try {
    mk::sync::Bytes bytes;
    if (!fromJavaBytes(env, image, bytes)) return JNI_FALSE;
    std::lock_guard<std::mutex> lock(g_mutex);
    mk::sync::ClipboardGate* holder = findGate(gate);
    return holder != nullptr && holder->onRemoteImage(bytes) ? JNI_TRUE : JNI_FALSE;
  } catch (...) {
    return JNI_FALSE;
  }
}

extern "C" JNIEXPORT jboolean JNICALL Java_io_github_ccjake_morekeyboard_NativeSync_catchUpImage(
    JNIEnv* env, jclass, jlong gate, jbyteArray peer) {
  try {
    std::string id;
    if (!fromJavaBytes(env, peer, id)) return JNI_FALSE;
    std::lock_guard<std::mutex> lock(g_mutex);
    mk::sync::ClipboardGate* holder = findGate(gate);
    return holder != nullptr && holder->catchUpImage(id) ? JNI_TRUE : JNI_FALSE;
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

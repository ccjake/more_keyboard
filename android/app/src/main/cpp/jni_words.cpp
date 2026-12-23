#include "jni_util.h"
#include "mk/user_words.h"

#include <jni.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

bool mkEngineSetUserWords(jlong engine, const mk::UserWords& words);
bool mkEngineClearUserWords(jlong engine);

namespace {

std::mutex g_mutex;
std::unordered_map<jlong, std::unique_ptr<mk::UserWords>> g_words;
jlong g_next = 1;

jlong nextHandle() {
  const jlong handle = g_next;
  ++g_next;
  if (g_next <= 0) g_next = 1;
  return handle;
}

mk::UserWords* findWords(jlong handle) {
  if (handle == 0) return nullptr;
  const auto it = g_words.find(handle);
  if (it == g_words.end()) return nullptr;
  return it->second.get();
}

mk::Lang langFromInt(jint lang) {
  if (lang == static_cast<jint>(mk::Lang::Chinese)) return mk::Lang::Chinese;
  if (lang == static_cast<jint>(mk::Lang::German)) return mk::Lang::German;
  if (lang == static_cast<jint>(mk::Lang::Raw)) return mk::Lang::Raw;
  return mk::Lang::None;
}

bool readKey(JNIEnv* env, jint lang, jbyteArray code, jbyteArray text, mk::WordKey& key) {
  key.lang = langFromInt(lang);
  return fromJavaBytes(env, code, key.code) && fromJavaBytes(env, text, key.text);
}

jbyteArray textsBytes(JNIEnv* env, const mk::UserWords& words) {
  mk::UserWords::Bytes encoded;
  const std::vector<mk::UserWords::Word> live = words.words();
  appendU32(encoded, static_cast<std::uint32_t>(live.size()));
  for (const mk::UserWords::Word& word : live) appendBlob(encoded, word.key.text);
  return toJavaBytes(env, encoded);
}

}  // namespace

extern "C" JNIEXPORT jlong JNICALL Java_io_github_ccjake_morekeyboard_NativeWords_create(JNIEnv* env, jclass,
                                                                                       jbyteArray selfId) {
  try {
    std::string id;
    if (!fromJavaBytes(env, selfId, id)) return 0;
    auto words = std::make_unique<mk::UserWords>(std::move(id));
    std::lock_guard<std::mutex> lock(g_mutex);
    const jlong handle = nextHandle();
    g_words.emplace(handle, std::move(words));
    return handle;
  } catch (...) {
    return 0;
  }
}

extern "C" JNIEXPORT jlong JNICALL Java_io_github_ccjake_morekeyboard_NativeWords_load(JNIEnv* env, jclass,
                                                                                     jbyteArray selfId,
                                                                                     jbyteArray stored) {
  try {
    std::string id;
    mk::UserWords::Bytes bytes;
    if (!fromJavaBytes(env, selfId, id) || !fromJavaBytes(env, stored, bytes)) {
      wipeBytes(bytes);
      return 0;
    }
    std::optional<mk::UserWords> loaded = mk::UserWords::load(std::move(id), bytes);
    wipeBytes(bytes);
    if (!loaded) return 0;
    auto words = std::make_unique<mk::UserWords>(std::move(*loaded));
    std::lock_guard<std::mutex> lock(g_mutex);
    const jlong handle = nextHandle();
    g_words.emplace(handle, std::move(words));
    return handle;
  } catch (...) {
    return 0;
  }
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_io_github_ccjake_morekeyboard_NativeWords_save(JNIEnv* env, jclass,
                                                                                          jlong words) {
  try {
    std::lock_guard<std::mutex> lock(g_mutex);
    mk::UserWords* holder = findWords(words);
    if (holder == nullptr) return nullptr;
    mk::UserWords::Bytes saved = holder->save();
    jbyteArray array = toJavaBytes(env, saved);
    wipeBytes(saved);
    return array;
  } catch (...) {
    return nullptr;
  }
}

extern "C" JNIEXPORT jboolean JNICALL Java_io_github_ccjake_morekeyboard_NativeWords_learn(
    JNIEnv* env, jclass, jlong words, jint lang, jbyteArray code, jbyteArray text, jlong nowMs) {
  try {
    mk::WordKey key;
    if (!readKey(env, lang, code, text, key)) return JNI_FALSE;
    std::lock_guard<std::mutex> lock(g_mutex);
    mk::UserWords* holder = findWords(words);
    if (holder == nullptr) return JNI_FALSE;
    const bool changed = holder->learn(key, static_cast<std::uint64_t>(nowMs));
    return changed ? JNI_TRUE : JNI_FALSE;
  } catch (...) {
    return JNI_FALSE;
  }
}

extern "C" JNIEXPORT jboolean JNICALL Java_io_github_ccjake_morekeyboard_NativeWords_remove(
    JNIEnv* env, jclass, jlong words, jint lang, jbyteArray code, jbyteArray text, jlong nowMs) {
  try {
    mk::WordKey key;
    if (!readKey(env, lang, code, text, key)) return JNI_FALSE;
    std::lock_guard<std::mutex> lock(g_mutex);
    mk::UserWords* holder = findWords(words);
    if (holder == nullptr) return JNI_FALSE;
    const bool changed = holder->remove(key, static_cast<std::uint64_t>(nowMs));
    return changed ? JNI_TRUE : JNI_FALSE;
  } catch (...) {
    return JNI_FALSE;
  }
}

extern "C" JNIEXPORT jboolean JNICALL Java_io_github_ccjake_morekeyboard_NativeWords_forgetLearned(JNIEnv*, jclass,
                                                                                         jlong words, jlong nowMs) {
  try {
    std::lock_guard<std::mutex> lock(g_mutex);
    mk::UserWords* holder = findWords(words);
    if (holder == nullptr) return JNI_FALSE;
    return holder->forgetLearned(static_cast<std::uint64_t>(nowMs)) ? JNI_TRUE : JNI_FALSE;
  } catch (...) {
    return JNI_FALSE;
  }
}

extern "C" JNIEXPORT jboolean JNICALL Java_io_github_ccjake_morekeyboard_NativeWords_removeAllPhrases(JNIEnv*, jclass,
                                                                                         jlong words, jlong nowMs) {
  try {
    std::lock_guard<std::mutex> lock(g_mutex);
    mk::UserWords* holder = findWords(words);
    if (holder == nullptr) return JNI_FALSE;
    return holder->removeAllPhrases(static_cast<std::uint64_t>(nowMs)) ? JNI_TRUE : JNI_FALSE;
  } catch (...) {
    return JNI_FALSE;
  }
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_io_github_ccjake_morekeyboard_NativeWords_phraseCode(JNIEnv* env,
                                                                                               jclass,
                                                                                               jbyteArray typed) {
  try {
    std::string text;
    if (!fromJavaBytes(env, typed, text)) return nullptr;
    const std::string code = mk::UserWords::phraseCode(text);
    return toJavaBytes(env, mk::UserWords::Bytes(code.begin(), code.end()));
  } catch (...) {
    return nullptr;
  }
}

extern "C" JNIEXPORT jboolean JNICALL Java_io_github_ccjake_morekeyboard_NativeWords_validPhraseText(JNIEnv* env,
                                                                                                   jclass,
                                                                                                   jbyteArray text) {
  try {
    std::string value;
    return fromJavaBytes(env, text, value) && mk::UserWords::validPhraseText(value) ? JNI_TRUE : JNI_FALSE;
  } catch (...) {
    return JNI_FALSE;
  }
}

extern "C" JNIEXPORT jboolean JNICALL Java_io_github_ccjake_morekeyboard_NativeWords_addPhrase(
    JNIEnv* env, jclass, jlong words, jbyteArray code, jbyteArray text, jlong nowMs) {
  try {
    mk::WordKey key;
    if (!readKey(env, static_cast<jint>(mk::Lang::German), code, text, key)) return JNI_FALSE;
    std::lock_guard<std::mutex> lock(g_mutex);
    mk::UserWords* holder = findWords(words);
    if (holder == nullptr) return JNI_FALSE;
    return holder->addPhrase(key, static_cast<std::uint64_t>(nowMs)) ? JNI_TRUE : JNI_FALSE;
  } catch (...) {
    return JNI_FALSE;
  }
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_io_github_ccjake_morekeyboard_NativeWords_phrases(JNIEnv* env, jclass,
                                                                                            jlong words) {
  try {
    std::lock_guard<std::mutex> lock(g_mutex);
    mk::UserWords* holder = findWords(words);
    if (holder == nullptr) return nullptr;
    const std::vector<mk::UserWords::Phrase> phrases = holder->phrases();
    mk::UserWords::Bytes encoded;
    appendU32(encoded, static_cast<std::uint32_t>(2 * phrases.size()));
    for (const mk::UserWords::Phrase& phrase : phrases) {
      appendBlob(encoded, phrase.code);
      appendBlob(encoded, phrase.text);
    }
    return toJavaBytes(env, encoded);
  } catch (...) {
    return nullptr;
  }
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_io_github_ccjake_morekeyboard_NativeWords_liveTexts(JNIEnv* env,
                                                                                               jclass,
                                                                                               jlong words) {
  try {
    std::lock_guard<std::mutex> lock(g_mutex);
    mk::UserWords* holder = findWords(words);
    if (holder == nullptr) return nullptr;
    return textsBytes(env, *holder);
  } catch (...) {
    return nullptr;
  }
}

extern "C" JNIEXPORT jboolean JNICALL Java_io_github_ccjake_morekeyboard_NativeWords_removed(
    JNIEnv* env, jclass, jlong words, jint lang, jbyteArray code, jbyteArray text) {
  try {
    mk::WordKey key;
    if (!readKey(env, lang, code, text, key)) return JNI_FALSE;
    std::lock_guard<std::mutex> lock(g_mutex);
    mk::UserWords* holder = findWords(words);
    if (holder == nullptr) return JNI_FALSE;
    return holder->removed(key) ? JNI_TRUE : JNI_FALSE;
  } catch (...) {
    return JNI_FALSE;
  }
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_io_github_ccjake_morekeyboard_NativeWords_pending(
    JNIEnv* env, jclass, jlong words, jbyteArray peer) {
  try {
    std::string id;
    if (!fromJavaBytes(env, peer, id)) return nullptr;
    std::lock_guard<std::mutex> lock(g_mutex);
    mk::UserWords* holder = findWords(words);
    if (holder == nullptr) return nullptr;
    mk::UserWords::Bytes message = holder->pending(id);
    if (message.empty()) return nullptr;
    jbyteArray array = toJavaBytes(env, message);
    wipeBytes(message);
    return array;
  } catch (...) {
    return nullptr;
  }
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_io_github_ccjake_morekeyboard_NativeWords_receive(
    JNIEnv* env, jclass, jlong words, jbyteArray peer, jbyteArray message) {
  try {
    std::string id;
    mk::UserWords::Bytes bytes;
    if (!fromJavaBytes(env, peer, id) || !fromJavaBytes(env, message, bytes)) {
      wipeBytes(bytes);
      return nullptr;
    }
    mk::UserWords::Receive received;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      mk::UserWords* holder = findWords(words);
      if (holder == nullptr) {
        wipeBytes(bytes);
        return nullptr;
      }
      received = holder->receive(id, bytes);
    }
    wipeBytes(bytes);
    mk::UserWords::Bytes encoded;
    encoded.push_back(received.valid ? 1 : 0);
    encoded.push_back(received.changed ? 1 : 0);
    appendU32(encoded, static_cast<std::uint32_t>(received.reply.size()));
    encoded.insert(encoded.end(), received.reply.begin(), received.reply.end());
    wipeBytes(received.reply);
    jbyteArray array = toJavaBytes(env, encoded);
    wipeBytes(encoded);
    return array;
  } catch (...) {
    return nullptr;
  }
}

extern "C" JNIEXPORT jboolean JNICALL Java_io_github_ccjake_morekeyboard_NativeWords_forget(JNIEnv* env, jclass,
                                                                                          jlong words,
                                                                                          jbyteArray peer) {
  try {
    std::string id;
    if (!fromJavaBytes(env, peer, id)) return JNI_FALSE;
    std::lock_guard<std::mutex> lock(g_mutex);
    mk::UserWords* holder = findWords(words);
    if (holder == nullptr) return JNI_FALSE;
    return holder->forget(id) ? JNI_TRUE : JNI_FALSE;
  } catch (...) {
    return JNI_FALSE;
  }
}

extern "C" JNIEXPORT jboolean JNICALL Java_io_github_ccjake_morekeyboard_NativeWords_applyToEngine(
    JNIEnv*, jclass, jlong words, jlong engine) {
  try {
    std::lock_guard<std::mutex> lock(g_mutex);
    mk::UserWords* holder = findWords(words);
    if (holder == nullptr) return JNI_FALSE;
    return mkEngineSetUserWords(engine, *holder) ? JNI_TRUE : JNI_FALSE;
  } catch (...) {
    return JNI_FALSE;
  }
}

extern "C" JNIEXPORT jboolean JNICALL Java_io_github_ccjake_morekeyboard_NativeWords_clearEngine(JNIEnv*, jclass,
                                                                                               jlong engine) {
  try {
    return mkEngineClearUserWords(engine) ? JNI_TRUE : JNI_FALSE;
  } catch (...) {
    return JNI_FALSE;
  }
}

extern "C" JNIEXPORT void JNICALL Java_io_github_ccjake_morekeyboard_NativeWords_destroy(JNIEnv*, jclass,
                                                                                       jlong words) {
  try {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_words.erase(words);
  } catch (...) {
  }
}

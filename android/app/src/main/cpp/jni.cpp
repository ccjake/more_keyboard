#include "mk/engine.h"
#include "mk/session.h"
#include "mk/user_words.h"

#include <android/asset_manager.h>
#include <android/asset_manager_jni.h>
#include <jni.h>

#include <climits>
#include <cstdint>
#include <istream>
#include <memory>
#include <mutex>
#include <streambuf>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

struct EngineHolder {
  mk::Engine engine;
  std::mutex mutex;
};

struct EngineSource final : mk::CandidateSource {
  EngineHolder* engine = nullptr;

  std::vector<mk::Candidate> query(std::string_view input, std::size_t limit, mk::Lang last) override {
    return query(input, limit, mk::Context{last, std::string(), std::string()});
  }

  std::vector<mk::Candidate> query(std::string_view input, std::size_t limit, const mk::Context& context) override {
    if (engine == nullptr) return {};
    try {
      std::lock_guard<std::mutex> lock(engine->mutex);
      return engine->engine.query(input, limit, context);
    } catch (...) {
      return {};
    }
  }
};

struct SessionHolder {
  EngineSource source;
  mk::Session session;
  std::vector<mk::WordKey> lastLearned;
  std::string lastDeleteText;

  SessionHolder() : session(source) {}
};

std::mutex g_mutex;
// Held only while the engine map is read or written, never during a query.
std::mutex g_engines_mutex;
std::unordered_map<jlong, EngineHolder*> g_engines;
std::unordered_map<jlong, std::unique_ptr<SessionHolder>> g_sessions;
jlong g_next = 1;

jlong nextHandle() {
  const jlong handle = g_next;
  ++g_next;
  if (g_next <= 0) g_next = 1;
  return handle;
}

bool failed(JNIEnv* env) { return env->ExceptionCheck() == JNI_TRUE; }

bool copyBytes(JNIEnv* env, jbyteArray array, std::string* out) {
  if (array == nullptr || out == nullptr) return false;
  const jsize length = env->GetArrayLength(array);
  if (failed(env) || length < 0) return false;
  if (length == 0) {
    out->clear();
    return true;
  }
  jbyte* data = env->GetByteArrayElements(array, nullptr);
  if (data == nullptr || failed(env)) return false;
  try {
    out->assign(reinterpret_cast<const char*>(data), static_cast<std::size_t>(length));
  } catch (...) {
    env->ReleaseByteArrayElements(array, data, JNI_ABORT);
    return false;
  }
  env->ReleaseByteArrayElements(array, data, JNI_ABORT);
  return !failed(env);
}

jbyteArray toBytes(JNIEnv* env, const std::string& text) {
  if (text.size() > static_cast<std::size_t>(INT32_MAX)) return nullptr;
  const jsize length = static_cast<jsize>(text.size());
  jbyteArray array = env->NewByteArray(length);
  if (array == nullptr || failed(env)) return nullptr;
  if (length > 0) {
    env->SetByteArrayRegion(array, 0, length, reinterpret_cast<const jbyte*>(text.data()));
    if (failed(env)) return nullptr;
  }
  return array;
}

jbyteArray emptyBytes(JNIEnv* env) { return toBytes(env, std::string()); }

SessionHolder* findSession(jlong handle) {
  const auto it = g_sessions.find(handle);
  if (it == g_sessions.end()) return nullptr;
  return it->second.get();
}

EngineHolder* findEngine(jlong handle) {
  std::lock_guard<std::mutex> lock(g_engines_mutex);
  const auto it = g_engines.find(handle);
  if (it == g_engines.end()) return nullptr;
  return it->second;
}

bool validCodePoint(jint codePoint) {
  if (codePoint < 0 || codePoint > 0x10FFFF) return false;
  return codePoint < 0xD800 || codePoint > 0xDFFF;
}

bool validKey(jint key) { return key >= 0 && key <= static_cast<jint>(mk::Key::Tab); }

jbyteArray commitOrNull(JNIEnv* env, const mk::KeyResult& result) {
  if (!result.handled) return nullptr;
  std::string packed;
  const std::size_t deleted = result.deleteBefore > 255 ? 255 : result.deleteBefore;
  packed.push_back(static_cast<char>(deleted));
  packed += result.commit;
  return toBytes(env, packed);
}

void appendU32(std::string& out, std::uint32_t value) {
  out.push_back(static_cast<char>((value >> 24) & 0xFF));
  out.push_back(static_cast<char>((value >> 16) & 0xFF));
  out.push_back(static_cast<char>((value >> 8) & 0xFF));
  out.push_back(static_cast<char>(value & 0xFF));
}

void appendBlob(std::string& out, const std::string& text) {
  appendU32(out, static_cast<std::uint32_t>(text.size()));
  out += text;
}

jint langCode(mk::Lang lang) { return static_cast<jint>(lang); }

std::string encodeKeys(const std::vector<mk::WordKey>& keys) {
  std::string out;
  appendU32(out, static_cast<std::uint32_t>(keys.size()));
  for (const mk::WordKey& key : keys) {
    appendU32(out, static_cast<std::uint32_t>(langCode(key.lang)));
    appendBlob(out, key.code);
    appendBlob(out, key.text);
  }
  return out;
}

std::string encodeCandidates(const std::vector<mk::Candidate>& candidates) {
  std::string out;
  appendU32(out, static_cast<std::uint32_t>(candidates.size()));
  for (const mk::Candidate& cand : candidates) {
    const mk::WordKey key = cand.key();
    appendU32(out, static_cast<std::uint32_t>(langCode(cand.lang)));
    appendBlob(out, key.code);
    appendBlob(out, key.text);
  }
  return out;
}

void rememberLearned(SessionHolder* holder, const mk::KeyResult& result) {
  if (holder == nullptr) return;
  holder->lastLearned = result.learned;
  holder->lastDeleteText = result.deleteText;
}

// Reads a text in place; std::istringstream would copy it.
class TextStream : private std::streambuf, public std::istream {
 public:
  explicit TextStream(std::string& text) : std::istream(static_cast<std::streambuf*>(this)) {
    setg(text.data(), text.data(), text.data() + text.size());
  }
};

// Reads an asset piece by piece: the language model is too large for the Java heap.
class AssetStream : private std::streambuf, public std::istream {
 public:
  explicit AssetStream(AAsset* asset) : std::istream(static_cast<std::streambuf*>(this)), asset_(asset) {}

 protected:
  int_type underflow() override {
    const int n = AAsset_read(asset_, buffer_, sizeof buffer_);
    if (n <= 0) return traits_type::eof();
    setg(buffer_, buffer_, buffer_ + n);
    return traits_type::to_int_type(buffer_[0]);
  }

 private:
  AAsset* asset_;
  char buffer_[1 << 16];
};

}  // namespace

extern "C" JNIEXPORT jlong JNICALL Java_io_github_ccjake_morekeyboard_Native_createEngine(
    JNIEnv* env, jclass, jbyteArray pinyin, jbyteArray german, jbyteArray english) {
  try {
    auto holder = std::make_unique<EngineHolder>();
    std::string error;
    {
      std::string text;
      if (!copyBytes(env, pinyin, &text)) return 0;
      TextStream in(text);
      if (!holder->engine.loadPinyin(in, &error)) return 0;
    }
    {
      std::string text;
      if (!copyBytes(env, german, &text)) return 0;
      TextStream in(text);
      if (!holder->engine.loadGerman(in, &error)) return 0;
    }
    if (english != nullptr) {
      std::string text;
      if (!copyBytes(env, english, &text)) return 0;
      if (!text.empty()) {
        TextStream in(text);
        holder->engine.loadEnglish(in, &error);
      }
    }

    jlong handle = 0;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      handle = nextHandle();
    }
    {
      std::lock_guard<std::mutex> lock(g_engines_mutex);
      g_engines.emplace(handle, holder.release());
    }
    return handle;
  } catch (...) {
    return 0;
  }
}

extern "C" JNIEXPORT jboolean JNICALL Java_io_github_ccjake_morekeyboard_Native_loadLanguageModel(
    JNIEnv* env, jclass, jlong engine, jobject assets) {
  try {
    EngineHolder* holder = findEngine(engine);
    AAssetManager* manager = assets == nullptr ? nullptr : AAssetManager_fromJava(env, assets);
    if (holder == nullptr || manager == nullptr) return JNI_FALSE;
    const std::unique_ptr<AAsset, decltype(&AAsset_close)> asset(
        AAssetManager_open(manager, "chinese.lm", AASSET_MODE_STREAMING), &AAsset_close);
    if (asset == nullptr) return JNI_FALSE;
    const auto in = std::make_unique<AssetStream>(asset.get());
    std::lock_guard<std::mutex> lock(holder->mutex);
    return holder->engine.loadLanguageModel(*in) ? JNI_TRUE : JNI_FALSE;
  } catch (...) {
    return JNI_FALSE;
  }
}

extern "C" JNIEXPORT void JNICALL Java_io_github_ccjake_morekeyboard_Native_setLanguages(
    JNIEnv*, jclass, jlong engine, jboolean chinese, jboolean german, jboolean english) {
  try {
    EngineHolder* holder = findEngine(engine);
    if (holder == nullptr) return;
    mk::Languages languages;
    languages.chinese = chinese == JNI_TRUE;
    languages.german = german == JNI_TRUE;
    languages.english = english == JNI_TRUE;
    holder->engine.setLanguages(languages);
  } catch (...) {
  }
}

extern "C" JNIEXPORT void JNICALL Java_io_github_ccjake_morekeyboard_Native_setShuangpin(
    JNIEnv*, jclass, jlong engine, jboolean on) {
  try {
    EngineHolder* holder = findEngine(engine);
    if (holder == nullptr) return;
    holder->engine.setPinyinScheme(on == JNI_TRUE ? mk::PinyinScheme::Xiaohe : mk::PinyinScheme::Full);
  } catch (...) {
  }
}

extern "C" JNIEXPORT jlong JNICALL Java_io_github_ccjake_morekeyboard_Native_createSession(JNIEnv*,
                                                                                         jclass) {
  try {
    auto holder = std::make_unique<SessionHolder>();
    holder->session.setSmartSpace(true);
    std::lock_guard<std::mutex> lock(g_mutex);
    const jlong handle = nextHandle();
    g_sessions.emplace(handle, std::move(holder));
    return handle;
  } catch (...) {
    return 0;
  }
}

extern "C" JNIEXPORT void JNICALL Java_io_github_ccjake_morekeyboard_Native_destroySession(JNIEnv*,
                                                                                         jclass,
                                                                                         jlong session) {
  try {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_sessions.erase(session);
  } catch (...) {
  }
}

extern "C" JNIEXPORT void JNICALL Java_io_github_ccjake_morekeyboard_Native_setEngine(JNIEnv*, jclass,
                                                                                    jlong session,
                                                                                    jlong engine) {
  try {
    std::lock_guard<std::mutex> lock(g_mutex);
    SessionHolder* holder = findSession(session);
    if (holder == nullptr) return;
    if (engine == 0) {
      holder->source.engine = nullptr;
      return;
    }
    holder->source.engine = findEngine(engine);
  } catch (...) {
  }
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_io_github_ccjake_morekeyboard_Native_key(
    JNIEnv* env, jclass, jlong session, jint key, jint codePoint) {
  try {
    if (!validKey(key)) return nullptr;
    if (key == static_cast<jint>(mk::Key::Char) && !validCodePoint(codePoint)) return nullptr;
    std::lock_guard<std::mutex> lock(g_mutex);
    SessionHolder* holder = findSession(session);
    if (holder == nullptr) return nullptr;
    const mk::KeyResult result =
        holder->session.onKey(static_cast<mk::Key>(key), static_cast<char32_t>(codePoint));
    rememberLearned(holder, result);
    return commitOrNull(env, result);
  } catch (...) {
    return nullptr;
  }
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_io_github_ccjake_morekeyboard_Native_choose(
    JNIEnv* env, jclass, jlong session, jint index) {
  try {
    if (index < 0) return nullptr;
    std::lock_guard<std::mutex> lock(g_mutex);
    SessionHolder* holder = findSession(session);
    if (holder == nullptr) return nullptr;
    const mk::KeyResult result = holder->session.chooseAny(static_cast<std::size_t>(index));
    rememberLearned(holder, result);
    return commitOrNull(env, result);
  } catch (...) {
    return nullptr;
  }
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_io_github_ccjake_morekeyboard_Native_finish(JNIEnv* env,
                                                                                       jclass,
                                                                                       jlong session) {
  try {
    std::lock_guard<std::mutex> lock(g_mutex);
    SessionHolder* holder = findSession(session);
    if (holder == nullptr) return nullptr;
    const mk::KeyResult result = holder->session.finish();
    rememberLearned(holder, result);
    return commitOrNull(env, result);
  } catch (...) {
    return nullptr;
  }
}

extern "C" JNIEXPORT void JNICALL Java_io_github_ccjake_morekeyboard_Native_reset(JNIEnv*, jclass,
                                                                                jlong session) {
  try {
    std::lock_guard<std::mutex> lock(g_mutex);
    SessionHolder* holder = findSession(session);
    if (holder != nullptr) {
      holder->session.reset();
      holder->lastLearned.clear();
      holder->lastDeleteText.clear();
    }
  } catch (...) {
  }
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_io_github_ccjake_morekeyboard_Native_input(JNIEnv* env,
                                                                                      jclass,
                                                                                      jlong session) {
  try {
    std::lock_guard<std::mutex> lock(g_mutex);
    SessionHolder* holder = findSession(session);
    if (holder == nullptr) return emptyBytes(env);
    return toBytes(env, holder->session.input());
  } catch (...) {
    return emptyBytes(env);
  }
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_io_github_ccjake_morekeyboard_Native_candidates(
    JNIEnv* env, jclass, jlong session) {
  try {
    std::string joined;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      SessionHolder* holder = findSession(session);
      if (holder == nullptr) return emptyBytes(env);
      const std::vector<mk::Candidate>& candidates = holder->session.candidates();
      for (std::size_t i = 0; i < candidates.size(); ++i) {
        if (i != 0) joined.push_back('\n');
        joined += candidates[i].text;
      }
    }
    return toBytes(env, joined);
  } catch (...) {
    return emptyBytes(env);
  }
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_io_github_ccjake_morekeyboard_Native_candidateKeys(
    JNIEnv* env, jclass, jlong session) {
  try {
    std::string encoded;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      SessionHolder* holder = findSession(session);
      if (holder == nullptr) return emptyBytes(env);
      encoded = encodeCandidates(holder->session.candidates());
    }
    return toBytes(env, encoded);
  } catch (...) {
    return emptyBytes(env);
  }
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_io_github_ccjake_morekeyboard_Native_pinKey(JNIEnv* env, jclass,
                                                                                       jlong session, jint index) {
  try {
    std::string encoded;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      SessionHolder* holder = findSession(session);
      if (holder == nullptr || index < 0) return emptyBytes(env);
      const mk::WordKey key = holder->session.pinKey(static_cast<std::size_t>(index));
      if (key.lang == mk::Lang::None) return emptyBytes(env);
      encoded = encodeKeys({key});
    }
    return toBytes(env, encoded);
  } catch (...) {
    return emptyBytes(env);
  }
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_io_github_ccjake_morekeyboard_Native_learned(JNIEnv* env,
                                                                                        jclass,
                                                                                        jlong session) {
  try {
    std::string encoded;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      SessionHolder* holder = findSession(session);
      if (holder == nullptr) return emptyBytes(env);
      encoded = encodeKeys(holder->lastLearned);
    }
    return toBytes(env, encoded);
  } catch (...) {
    return emptyBytes(env);
  }
}

extern "C" JNIEXPORT jboolean JNICALL Java_io_github_ccjake_morekeyboard_Native_takesDigit(JNIEnv*, jclass,
                                                                                         jlong session, jint digit) {
  try {
    std::lock_guard<std::mutex> lock(g_mutex);
    SessionHolder* holder = findSession(session);
    return holder != nullptr && holder->session.takesDigit(static_cast<char32_t>(digit)) ? JNI_TRUE : JNI_FALSE;
  } catch (...) {
    return JNI_FALSE;
  }
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_io_github_ccjake_morekeyboard_Native_deleteText(JNIEnv* env, jclass,
                                                                                           jlong session) {
  try {
    std::lock_guard<std::mutex> lock(g_mutex);
    SessionHolder* holder = findSession(session);
    return holder == nullptr ? emptyBytes(env) : toBytes(env, holder->lastDeleteText);
  } catch (...) {
    return emptyBytes(env);
  }
}

// The suggestions, one on a line; empty if there are none.
extern "C" JNIEXPORT jbyteArray JNICALL Java_io_github_ccjake_morekeyboard_Native_suggest(JNIEnv* env, jclass,
                                                                                        jlong session,
                                                                                        jbyteArray before) {
  try {
    std::string text;
    if (!copyBytes(env, before, &text)) return emptyBytes(env);
    std::string joined;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      SessionHolder* holder = findSession(session);
      if (holder == nullptr || !holder->session.suggest(text)) return emptyBytes(env);
      for (const mk::Candidate& c : holder->session.suggestions()) {
        if (!joined.empty()) joined.push_back('\n');
        joined += c.text;
      }
    }
    return toBytes(env, joined);
  } catch (...) {
    return emptyBytes(env);
  }
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_io_github_ccjake_morekeyboard_Native_takeSuggestion(JNIEnv* env, jclass,
                                                                                               jlong session,
                                                                                               jint index) {
  try {
    if (index < 0) return nullptr;
    std::lock_guard<std::mutex> lock(g_mutex);
    SessionHolder* holder = findSession(session);
    if (holder == nullptr) return nullptr;
    const mk::KeyResult result = holder->session.takeSuggestion(static_cast<std::size_t>(index));
    rememberLearned(holder, result);
    return commitOrNull(env, result);
  } catch (...) {
    return nullptr;
  }
}

extern "C" JNIEXPORT void JNICALL Java_io_github_ccjake_morekeyboard_Native_requery(JNIEnv*, jclass,
                                                                                  jlong session) {
  try {
    std::lock_guard<std::mutex> lock(g_mutex);
    SessionHolder* holder = findSession(session);
    if (holder != nullptr) holder->session.requery();
  } catch (...) {
  }
}

extern "C" JNIEXPORT void JNICALL Java_io_github_ccjake_morekeyboard_Native_setBefore(
    JNIEnv* env, jclass, jlong session, jbyteArray text) {
  try {
    std::string before;
    if (!copyBytes(env, text, &before)) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    SessionHolder* holder = findSession(session);
    if (holder != nullptr) holder->session.setBefore(before);
  } catch (...) {
  }
}

extern "C" JNIEXPORT void JNICALL Java_io_github_ccjake_morekeyboard_Native_setSmartSpace(
    JNIEnv*, jclass, jlong session, jboolean on) {
  try {
    std::lock_guard<std::mutex> lock(g_mutex);
    SessionHolder* holder = findSession(session);
    if (holder != nullptr) holder->session.setSmartSpace(on == JNI_TRUE);
  } catch (...) {
  }
}

extern "C" JNIEXPORT void JNICALL Java_io_github_ccjake_morekeyboard_Native_setEnglishPunct(
    JNIEnv*, jclass, jlong session, jboolean on) {
  try {
    std::lock_guard<std::mutex> lock(g_mutex);
    SessionHolder* holder = findSession(session);
    if (holder != nullptr) holder->session.setEnglishPunct(on == JNI_TRUE);
  } catch (...) {
  }
}

bool mkEngineSetUserWords(jlong engine, const mk::UserWords& words) {
  try {
    std::lock_guard<std::mutex> lock(g_mutex);
    EngineHolder* holder = findEngine(engine);
    if (holder == nullptr) return false;
    std::lock_guard<std::mutex> engineLock(holder->mutex);
    holder->engine.setUserWords(words);
    return true;
  } catch (...) {
    return false;
  }
}

bool mkEngineClearUserWords(jlong engine) {
  try {
    mk::UserWords empty("00000000000000000000000000000000");
    return mkEngineSetUserWords(engine, empty);
  } catch (...) {
    return false;
  }
}

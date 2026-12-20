#include "mk/engine.h"
#include "mk/session.h"

#include <jni.h>

#include <climits>
#include <cstdint>
#include <memory>
#include <mutex>
#include <sstream>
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
    if (engine == nullptr) return {};
    try {
      std::lock_guard<std::mutex> lock(engine->mutex);
      engine->engine.setLastLang(last);
      return engine->engine.query(input, limit);
    } catch (...) {
      return {};
    }
  }
};

struct SessionHolder {
  EngineSource source;
  mk::Session session;

  SessionHolder() : session(source) {}
};

std::mutex g_mutex;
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
  return toBytes(env, result.commit);
}

}  // namespace

extern "C" JNIEXPORT jlong JNICALL Java_io_github_ccjake_morekeyboard_Native_createEngine(
    JNIEnv* env, jclass, jbyteArray pinyin, jbyteArray german) {
  try {
    std::string pinyinText;
    std::string germanText;
    if (!copyBytes(env, pinyin, &pinyinText) || !copyBytes(env, german, &germanText)) return 0;

    auto holder = std::make_unique<EngineHolder>();
    std::string error;
    {
      std::istringstream in(pinyinText);
      if (!holder->engine.loadPinyin(in, &error)) return 0;
    }
    {
      std::istringstream in(germanText);
      if (!holder->engine.loadGerman(in, &error)) return 0;
    }

    std::lock_guard<std::mutex> lock(g_mutex);
    const jlong handle = nextHandle();
    g_engines.emplace(handle, holder.release());
    return handle;
  } catch (...) {
    return 0;
  }
}

extern "C" JNIEXPORT jlong JNICALL Java_io_github_ccjake_morekeyboard_Native_createSession(JNIEnv*,
                                                                                         jclass) {
  try {
    auto holder = std::make_unique<SessionHolder>();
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
    return commitOrNull(env, holder->session.chooseAny(static_cast<std::size_t>(index)));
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
    return commitOrNull(env, holder->session.finish());
  } catch (...) {
    return nullptr;
  }
}

extern "C" JNIEXPORT void JNICALL Java_io_github_ccjake_morekeyboard_Native_reset(JNIEnv*, jclass,
                                                                                jlong session) {
  try {
    std::lock_guard<std::mutex> lock(g_mutex);
    SessionHolder* holder = findSession(session);
    if (holder != nullptr) holder->session.reset();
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

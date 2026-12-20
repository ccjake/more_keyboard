#include "jni_util.h"
#include "mk/group.h"

#include <jni.h>

#include <cstdint>
#include <optional>
#include <string>

namespace {

jbyteArray stateBytes(JNIEnv* env, mk::sync::Bytes& state) {
  jbyteArray array = toJavaBytes(env, state);
  wipeBytes(state);
  return array;
}

bool loadGroup(JNIEnv* env, jbyteArray stored, std::optional<mk::sync::Group>& group, mk::sync::Bytes& copy) {
  group.reset();
  if (!fromJavaBytes(env, stored, copy)) return false;
  group = mk::sync::Group::load(jniCrypto(), copy);
  wipeBytes(copy);
  return group.has_value();
}

jbyteArray changedState(JNIEnv* env, mk::sync::Group& group) {
  mk::sync::Bytes saved = group.save();
  return stateBytes(env, saved);
}

}  // namespace

extern "C" JNIEXPORT jbyteArray JNICALL Java_io_github_ccjake_morekeyboard_NativeGroup_create(
    JNIEnv* env, jclass, jbyteArray id, jbyteArray name) {
  try {
    mk::sync::Device self;
    if (!fromJavaBytes(env, id, self.id) || !fromJavaBytes(env, name, self.name)) return nullptr;
    std::optional<mk::sync::Group> group = mk::sync::Group::create(jniCrypto(), self);
    if (!group) return nullptr;
    return changedState(env, *group);
  } catch (...) {
    return nullptr;
  }
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_io_github_ccjake_morekeyboard_NativeGroup_load(JNIEnv* env, jclass,
                                                                                          jbyteArray stored) {
  try {
    std::optional<mk::sync::Group> group;
    mk::sync::Bytes copy;
    if (!loadGroup(env, stored, group, copy)) return nullptr;
    return changedState(env, *group);
  } catch (...) {
    return nullptr;
  }
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_io_github_ccjake_morekeyboard_NativeGroup_devices(JNIEnv* env, jclass,
                                                                                             jbyteArray state) {
  try {
    std::optional<mk::sync::Group> group;
    mk::sync::Bytes copy;
    if (!loadGroup(env, state, group, copy)) return nullptr;
    mk::sync::Self self = group->self();
    mk::sync::Bytes encoded;
    appendBlob(encoded, self.device.id);
    appendBlob(encoded, self.device.name);
    appendBlob(encoded, self.identity);
    for (const mk::sync::Device& member : group->members()) {
      appendBlob(encoded, member.id);
      appendBlob(encoded, member.name);
    }
    wipeBytes(self.identity);
    return stateBytes(env, encoded);
  } catch (...) {
    return nullptr;
  }
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_io_github_ccjake_morekeyboard_NativeGroup_key(
    JNIEnv* env, jclass, jbyteArray state, jbyteArray id, jint kind) {
  try {
    std::optional<mk::sync::Group> group;
    mk::sync::Bytes copy;
    if (!loadGroup(env, state, group, copy)) return nullptr;
    std::string deviceId;
    if (!fromJavaBytes(env, id, deviceId)) return nullptr;
    mk::sync::KeyKind keyKind = mk::sync::KeyKind::Old;
    if (kind == static_cast<jint>(mk::sync::KeyKind::Identity)) {
      keyKind = mk::sync::KeyKind::Identity;
    } else if (kind != static_cast<jint>(mk::sync::KeyKind::Old)) {
      return nullptr;
    }
    mk::sync::Bytes key = group->key(jniCrypto(), deviceId, keyKind);
    if (key.size() != 32) {
      wipeBytes(key);
      return nullptr;
    }
    return stateBytes(env, key);
  } catch (...) {
    return nullptr;
  }
}

extern "C" JNIEXPORT jint JNICALL Java_io_github_ccjake_morekeyboard_NativeGroup_keyKind(JNIEnv* env, jclass,
                                                                                       jbyteArray state,
                                                                                       jbyteArray id) {
  try {
    std::optional<mk::sync::Group> group;
    mk::sync::Bytes copy;
    if (!loadGroup(env, state, group, copy)) return 0;
    std::string deviceId;
    if (!fromJavaBytes(env, id, deviceId)) return 0;
    return static_cast<jint>(group->keyKind(deviceId));
  } catch (...) {
    return 0;
  }
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_io_github_ccjake_morekeyboard_NativeGroup_joined(
    JNIEnv* env, jclass, jbyteArray state, jbyteArray id, jbyteArray name, jbyteArray identity) {
  try {
    std::optional<mk::sync::Group> group;
    mk::sync::Bytes copy;
    if (!loadGroup(env, state, group, copy)) return nullptr;
    mk::sync::Device peer;
    mk::sync::Bytes peerIdentity;
    if (!fromJavaBytes(env, id, peer.id) || !fromJavaBytes(env, name, peer.name) ||
        !fromJavaBytes(env, identity, peerIdentity)) {
      wipeBytes(peerIdentity);
      return nullptr;
    }
    const bool changed = group->joined(peer, peerIdentity);
    wipeBytes(peerIdentity);
    if (!changed) return nullptr;
    return changedState(env, *group);
  } catch (...) {
    return nullptr;
  }
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_io_github_ccjake_morekeyboard_NativeGroup_seen(
    JNIEnv* env, jclass, jbyteArray state, jbyteArray id, jbyteArray name, jbyteArray identity) {
  try {
    std::optional<mk::sync::Group> group;
    mk::sync::Bytes copy;
    if (!loadGroup(env, state, group, copy)) return nullptr;
    mk::sync::Device peer;
    mk::sync::Bytes peerIdentity;
    if (!fromJavaBytes(env, id, peer.id) || !fromJavaBytes(env, name, peer.name) ||
        !fromJavaBytes(env, identity, peerIdentity)) {
      wipeBytes(peerIdentity);
      return nullptr;
    }
    const bool changed = group->seen(peer, peerIdentity);
    wipeBytes(peerIdentity);
    if (!changed) return nullptr;
    return changedState(env, *group);
  } catch (...) {
    return nullptr;
  }
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_io_github_ccjake_morekeyboard_NativeGroup_remove(JNIEnv* env, jclass,
                                                                                            jbyteArray state,
                                                                                            jbyteArray id) {
  try {
    std::optional<mk::sync::Group> group;
    mk::sync::Bytes copy;
    if (!loadGroup(env, state, group, copy)) return nullptr;
    std::string deviceId;
    if (!fromJavaBytes(env, id, deviceId)) return nullptr;
    if (!group->remove(deviceId)) return nullptr;
    return changedState(env, *group);
  } catch (...) {
    return nullptr;
  }
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_io_github_ccjake_morekeyboard_NativeGroup_leave(JNIEnv* env, jclass,
                                                                                           jbyteArray state) {
  try {
    std::optional<mk::sync::Group> group;
    mk::sync::Bytes copy;
    if (!loadGroup(env, state, group, copy)) return nullptr;
    mk::sync::Bytes list = group->leave();
    mk::sync::Bytes saved = group->save();
    mk::sync::Bytes encoded;
    appendBlob(encoded, list);
    encoded.insert(encoded.end(), saved.begin(), saved.end());
    wipeBytes(list);
    wipeBytes(saved);
    return stateBytes(env, encoded);
  } catch (...) {
    return nullptr;
  }
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_io_github_ccjake_morekeyboard_NativeGroup_list(JNIEnv* env, jclass,
                                                                                          jbyteArray state) {
  try {
    std::optional<mk::sync::Group> group;
    mk::sync::Bytes copy;
    if (!loadGroup(env, state, group, copy)) return nullptr;
    mk::sync::Bytes list = group->list();
    return stateBytes(env, list);
  } catch (...) {
    return nullptr;
  }
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_io_github_ccjake_morekeyboard_NativeGroup_merge(
    JNIEnv* env, jclass, jbyteArray state, jbyteArray from, jbyteArray list) {
  try {
    std::optional<mk::sync::Group> group;
    mk::sync::Bytes copy;
    if (!loadGroup(env, state, group, copy)) return nullptr;
    std::string sender;
    mk::sync::Bytes incoming;
    if (!fromJavaBytes(env, from, sender) || !fromJavaBytes(env, list, incoming)) {
      wipeBytes(incoming);
      return nullptr;
    }
    const mk::sync::Group::Merge merged = group->merge(sender, incoming);
    wipeBytes(incoming);
    if (!merged.valid) return nullptr;
    mk::sync::Bytes saved = group->save();
    mk::sync::Bytes encoded;
    std::uint8_t flags = 0;
    if (merged.changed) flags = static_cast<std::uint8_t>(flags | 1);
    if (merged.left) flags = static_cast<std::uint8_t>(flags | 2);
    encoded.push_back(flags);
    encoded.insert(encoded.end(), saved.begin(), saved.end());
    wipeBytes(saved);
    return stateBytes(env, encoded);
  } catch (...) {
    return nullptr;
  }
}

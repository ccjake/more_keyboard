// Shared JNI helpers for the sync and group bindings.
#pragma once

#include "mk/sync.h"

#include <jni.h>

#include <cstddef>
#include <cstdint>
#include <string>

void wipeBytes(mk::sync::Bytes& data);
void wipeRaw(void* data, std::size_t size);

bool failed(JNIEnv* env);
void clearFailed(JNIEnv* env);

JNIEnv* envNow(bool* attached);
void detachIf(bool attached);

jbyteArray toJavaBytes(JNIEnv* env, const std::uint8_t* data, std::size_t size);
jbyteArray toJavaBytes(JNIEnv* env, const mk::sync::Bytes& data);
jbyteArray toJavaBytes(JNIEnv* env, const std::string& text);

bool fromJavaBytes(JNIEnv* env, jbyteArray array, mk::sync::Bytes& out);
bool fromJavaBytes(JNIEnv* env, jbyteArray array, std::string& out);
bool copyJavaResult(JNIEnv* env, jobject result, mk::sync::Bytes& out);

void appendU32(mk::sync::Bytes& out, std::uint32_t value);
void appendBlob(mk::sync::Bytes& out, const std::uint8_t* data, std::size_t size);
void appendBlob(mk::sync::Bytes& out, const mk::sync::Bytes& data);
void appendBlob(mk::sync::Bytes& out, const std::string& text);

bool cacheClass(JNIEnv* env, const char* name, jclass& out);
bool cacheMethod(JNIEnv* env, jclass cls, const char* name, const char* sig, jmethodID& out, bool isStatic);

mk::sync::Crypto& jniCrypto();
bool jniInitCrypto(JNIEnv* env);
bool jniInitSync(JNIEnv* env);

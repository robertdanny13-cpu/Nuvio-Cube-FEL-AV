// notify.hpp: short on-screen status messages. The module (running inside Nuvio / Arc) sends an explicit
// broadcast to the companion settings app, which shows it as a toast and keeps the last few messages.
// Off with an empty disable_notify file in the module directory.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <android/log.h>
#include <jni.h>
#include <time.h>

#include <mutex>
#include <string>

namespace notify {

constexpr const char* kCompanionPackage = "nl.robertdanny.nuviocubeaudiofix";
constexpr const char* kAction = "nl.robertdanny.nuviocubeaudiofix.STATUS";
constexpr int kFlagIncludeStoppedPackages = 0x20;  // Intent.FLAG_INCLUDE_STOPPED_PACKAGES
constexpr long long kRepeatQuietMs = 8000;

inline bool g_enabled = true;
inline std::string g_process;  // package of the app this module runs in
inline std::mutex g_mutex;
inline std::string g_lastText;
inline long long g_lastMs = 0;

inline long long nowMs() {
  timespec ts{};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return static_cast<long long>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

inline bool clear(JNIEnv* env) {
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
    return true;
  }
  return false;
}

// Sends text to the companion app. Never throws into the caller; skipped while a Java exception is pending.
inline void send(JNIEnv* env, const std::string& text) {
  if (!g_enabled || !env || text.empty() || env->ExceptionCheck())
    return;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    long long now = nowMs();
    if (text == g_lastText && now - g_lastMs < kRepeatQuietMs)
      return;
    g_lastText = text;
    g_lastMs = now;
  }
  if (env->PushLocalFrame(16) != 0) {
    clear(env);
    return;
  }
  do {
    jclass at = env->FindClass("android/app/ActivityThread");
    if (clear(env) || !at) break;
    jmethodID current = env->GetStaticMethodID(at, "currentApplication", "()Landroid/app/Application;");
    if (clear(env) || !current) break;
    jobject app = env->CallStaticObjectMethod(at, current);
    if (clear(env) || !app) break;

    jclass intentCls = env->FindClass("android/content/Intent");
    if (clear(env) || !intentCls) break;
    jmethodID ctor = env->GetMethodID(intentCls, "<init>", "(Ljava/lang/String;)V");
    jmethodID setPackage = env->GetMethodID(intentCls, "setPackage", "(Ljava/lang/String;)Landroid/content/Intent;");
    jmethodID putExtra =
        env->GetMethodID(intentCls, "putExtra", "(Ljava/lang/String;Ljava/lang/String;)Landroid/content/Intent;");
    jmethodID addFlags = env->GetMethodID(intentCls, "addFlags", "(I)Landroid/content/Intent;");
    if (clear(env) || !ctor || !setPackage || !putExtra || !addFlags) break;

    jobject intent = env->NewObject(intentCls, ctor, env->NewStringUTF(kAction));
    if (clear(env) || !intent) break;
    env->CallObjectMethod(intent, setPackage, env->NewStringUTF(kCompanionPackage));
    env->CallObjectMethod(intent, addFlags, kFlagIncludeStoppedPackages);
    env->CallObjectMethod(intent, putExtra, env->NewStringUTF("text"), env->NewStringUTF(text.c_str()));
    env->CallObjectMethod(intent, putExtra, env->NewStringUTF("source"), env->NewStringUTF(g_process.c_str()));
    if (clear(env)) break;

    jclass ctxCls = env->FindClass("android/content/Context");
    if (clear(env) || !ctxCls) break;
    jmethodID sendBroadcast = env->GetMethodID(ctxCls, "sendBroadcast", "(Landroid/content/Intent;)V");
    if (clear(env) || !sendBroadcast) break;
    env->CallVoidMethod(app, sendBroadcast, intent);
    clear(env);
  } while (false);
  env->PopLocalFrame(nullptr);
}

}  // namespace notify

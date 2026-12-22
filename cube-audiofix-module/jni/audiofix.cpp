// Nuvio Cube audio fixes: a Zygisk module for the stock Nuvio / Nuvio Arc apps on the Fire TV Cube 3.
//
// It hooks a few JNI natives of android.media.AudioTrack inside those apps only and applies the audio
// fixes of the Nuvio Arc FEL build, without changing the app:
//
//   1. Larger stream buffers for raw TrueHD and DTS (Android packer). The apps size these tracks for a few
//      frames (about 40 ms for DTS-HD MA), which runs dry on the Cube while it also decodes Dolby Vision.
//   2. DTS lip sync: +130 ms on the reported play position for raw DTS (Android packer). The Cube's raw
//      route plays 130 ms late; the Fire TV AV module corrects TrueHD and DD/DD+ there, not DTS.
//   3. IEC lip sync: +130 ms for TrueHD (MAT) and DTS bursts that the app packs itself (IEC 61937).
//      The Fire TV AV module leaves app-packed TrueHD and DTS alone (it does correct app-packed DD/DD+,
//      so those are left alone here).
//
// Raw TrueHD positions are NOT shifted: the Fire TV AV module already adds 130 ms to them.
// Each fix is on by default; an empty file in the module directory turns one off (read at app start):
//   disable_buffers, disable_dts_sync, disable_iec_sync
//
// AudioTrack natives as declared in Android 9 (Fire OS 7) android.media.AudioTrack.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include <android/log.h>
#include <fcntl.h>
#include <jni.h>
#include <unistd.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>

#include "zygisk.hpp"

#define TAG "NuvioAudioFix"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, TAG, __VA_ARGS__)

namespace {

constexpr const char* kTargetPackages[] = {"com.nuvio.tv.test", "com.nuvio.tv", "com.nuvio.app"};

// android.media.AudioFormat / AudioTrack constants.
constexpr jint kEncodingDts = 7;
constexpr jint kEncodingDtsHd = 8;
constexpr jint kEncodingIec61937 = 13;
constexpr jint kEncodingTrueHd = 14;
constexpr jint kModeStream = 1;

constexpr jint kLipSyncMs = 130;
// Same sizes as the Nuvio Arc FEL build: about one second of the highest bit rate of each format.
constexpr jint kTrueHdBufferBytes = 2'250'000;
constexpr jint kDtsHdBufferBytes = 3'100'000;
constexpr jint kDtsBufferBytes = 256 * 1024;
// How much IEC data to look through for the first payload burst before giving up on a track.
constexpr int kIecSniffLimitBytes = 2 * 1024 * 1024;

struct Flags {
  bool buffers = true;
  bool dtsSync = true;
  bool iecSync = true;
};
Flags g_flags;

enum class Kind : uint8_t {
  RawDts,      // shift (DTS lip sync)
  IecPending,  // IEC 61937, payload type not seen yet
  IecShift,    // IEC TrueHD/MAT or DTS: shift
  IecOther,    // IEC DD/DD+ or unknown: leave alone
};

struct Track {
  Kind kind;
  jint offsetFrames;
  int sniffed;
};

std::mutex g_mutex;
std::unordered_map<jlong, Track> g_tracks;
std::atomic<int> g_pendingIec{0};
std::atomic<int> g_shifting{0};
jfieldID g_nativeField = nullptr;

using SetupFn = jint (*)(JNIEnv*, jobject, jobject, jobject, jintArray, jint, jint, jint, jint, jint,
                         jintArray, jlong, jboolean);
using VoidFn = void (*)(JNIEnv*, jobject);
using WriteByteFn = jint (*)(JNIEnv*, jobject, jbyteArray, jint, jint, jint, jboolean);
using WriteShortFn = jint (*)(JNIEnv*, jobject, jshortArray, jint, jint, jint, jboolean);
using WriteNativeFn = jint (*)(JNIEnv*, jobject, jobject, jint, jint, jint, jboolean);
using GetPositionFn = jint (*)(JNIEnv*, jobject);
using GetTimestampFn = jint (*)(JNIEnv*, jobject, jlongArray);

SetupFn o_setup = nullptr;
VoidFn o_release = nullptr;
VoidFn o_finalize = nullptr;
WriteByteFn o_writeByte = nullptr;
WriteShortFn o_writeShort = nullptr;
WriteNativeFn o_writeNative = nullptr;
GetPositionFn o_getPosition = nullptr;
GetTimestampFn o_getTimestamp = nullptr;

jlong nativeOf(JNIEnv* env, jobject thiz) {
  if (!g_nativeField || !thiz)
    return 0;
  jlong value = env->GetLongField(thiz, g_nativeField);
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
    return 0;
  }
  return value;
}

jint offsetFor(JNIEnv* env, jobject thiz) {
  if (g_shifting.load(std::memory_order_relaxed) == 0)
    return 0;
  jlong key = nativeOf(env, thiz);
  if (!key)
    return 0;
  std::lock_guard<std::mutex> lock(g_mutex);
  auto it = g_tracks.find(key);
  if (it == g_tracks.end())
    return 0;
  const Track& t = it->second;
  return (t.kind == Kind::RawDts || t.kind == Kind::IecShift) ? t.offsetFrames : 0;
}

void forget(JNIEnv* env, jobject thiz) {
  jlong key = nativeOf(env, thiz);
  if (!key)
    return;
  std::lock_guard<std::mutex> lock(g_mutex);
  auto it = g_tracks.find(key);
  if (it == g_tracks.end())
    return;
  if (it->second.kind == Kind::IecPending)
    g_pendingIec.fetch_sub(1, std::memory_order_relaxed);
  if (it->second.kind == Kind::RawDts || it->second.kind == Kind::IecShift)
    g_shifting.fetch_sub(1, std::memory_order_relaxed);
  g_tracks.erase(it);
}

// IEC 61937 data type (Pc bits 0..6) of the first payload burst in [data, data+size), or -1.
// Bursts are 16-bit little-endian words: Pa=0xF872 Pb=0x4E1F Pc Pd.
int firstBurstType(const uint8_t* data, size_t size) {
  for (size_t i = 0; i + 6 <= size; i += 2) {
    if (data[i] == 0x72 && data[i + 1] == 0xF8 && data[i + 2] == 0x1F && data[i + 3] == 0x4E) {
      int type = data[i + 4] & 0x7F;
      if (type == 0x00 || type == 0x03)  // null / pause bursts carry no payload
        continue;
      return type;
    }
  }
  return -1;
}

bool shiftsIecType(int type) {
  switch (type) {
    case 0x16:  // MAT (TrueHD)
      return g_flags.iecSync;
    case 0x0B:  // DTS type I
    case 0x0C:  // DTS type II
    case 0x0D:  // DTS type III
    case 0x11:  // DTS type IV (DTS-HD)
      return g_flags.dtsSync;
    default:  // AC-3, E-AC-3 (corrected by the Fire TV AV module) and anything else
      return false;
  }
}

void sniff(JNIEnv* env, jobject thiz, const uint8_t* data, size_t size) {
  if (!data || size < 6)
    return;
  jlong key = nativeOf(env, thiz);
  if (!key)
    return;
  int type = firstBurstType(data, size);
  std::lock_guard<std::mutex> lock(g_mutex);
  auto it = g_tracks.find(key);
  if (it == g_tracks.end() || it->second.kind != Kind::IecPending)
    return;
  Track& t = it->second;
  t.sniffed += static_cast<int>(size);
  if (type < 0 && t.sniffed < kIecSniffLimitBytes)
    return;
  g_pendingIec.fetch_sub(1, std::memory_order_relaxed);
  if (type >= 0 && shiftsIecType(type)) {
    t.kind = Kind::IecShift;
    g_shifting.fetch_add(1, std::memory_order_relaxed);
    LOGI("IEC track: burst type 0x%02x, play position +%d ms (%d frames)", type, kLipSyncMs,
         t.offsetFrames);
  } else {
    t.kind = Kind::IecOther;
    LOGI("IEC track: burst type 0x%02x, unchanged", type);
  }
}

// ---- hooks ----

jint h_setup(JNIEnv* env, jobject thiz, jobject weakThis, jobject attributes, jintArray sampleRate,
             jint channelMask, jint channelIndexMask, jint audioFormat, jint bufferSize, jint mode,
             jintArray sessionId, jlong nativeAudioTrack, jboolean offload) {
  jint wanted = bufferSize;
  if (g_flags.buffers && mode == kModeStream && nativeAudioTrack == 0) {
    jint target = audioFormat == kEncodingTrueHd  ? kTrueHdBufferBytes
                  : audioFormat == kEncodingDtsHd ? kDtsHdBufferBytes
                  : audioFormat == kEncodingDts   ? kDtsBufferBytes
                                                  : 0;
    if (target > bufferSize)
      wanted = target;
  }
  jint result = o_setup(env, thiz, weakThis, attributes, sampleRate, channelMask, channelIndexMask,
                        audioFormat, wanted, mode, sessionId, nativeAudioTrack, offload);
  if (result != 0 && wanted != bufferSize) {
    LOGW("encoding %d: %d-byte buffer refused (%d), keeping %d bytes", audioFormat, wanted, result,
         bufferSize);
    wanted = bufferSize;
    result = o_setup(env, thiz, weakThis, attributes, sampleRate, channelMask, channelIndexMask,
                     audioFormat, wanted, mode, sessionId, nativeAudioTrack, offload);
  }
  if (result != 0)
    return result;

  bool rawDts = audioFormat == kEncodingDts || audioFormat == kEncodingDtsHd;
  bool iec = audioFormat == kEncodingIec61937;
  if (wanted != bufferSize)
    LOGI("encoding %d: stream buffer %d -> %d bytes", audioFormat, bufferSize, wanted);
  if (!(rawDts && g_flags.dtsSync) && !(iec && (g_flags.dtsSync || g_flags.iecSync)))
    return result;

  jint rate = 0;
  if (sampleRate && env->GetArrayLength(sampleRate) > 0)
    env->GetIntArrayRegion(sampleRate, 0, 1, &rate);
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
    return result;
  }
  jlong key = nativeOf(env, thiz);
  if (!key || rate <= 0)
    return result;

  Track t{rawDts ? Kind::RawDts : Kind::IecPending, static_cast<jint>(rate * kLipSyncMs / 1000), 0};
  std::lock_guard<std::mutex> lock(g_mutex);
  auto old = g_tracks.find(key);
  if (old != g_tracks.end()) {
    if (old->second.kind == Kind::IecPending)
      g_pendingIec.fetch_sub(1, std::memory_order_relaxed);
    if (old->second.kind == Kind::RawDts || old->second.kind == Kind::IecShift)
      g_shifting.fetch_sub(1, std::memory_order_relaxed);
  }
  g_tracks[key] = t;
  if (rawDts) {
    g_shifting.fetch_add(1, std::memory_order_relaxed);
    LOGI("raw DTS track (encoding %d, %d Hz): play position +%d ms (%d frames)", audioFormat, rate,
         kLipSyncMs, t.offsetFrames);
  } else {
    g_pendingIec.fetch_add(1, std::memory_order_relaxed);
  }
  return result;
}

void h_release(JNIEnv* env, jobject thiz) {
  forget(env, thiz);
  o_release(env, thiz);
}

void h_finalize(JNIEnv* env, jobject thiz) {
  forget(env, thiz);
  o_finalize(env, thiz);
}

jint h_writeByte(JNIEnv* env, jobject thiz, jbyteArray data, jint offset, jint size, jint format,
                 jboolean blocking) {
  if (g_pendingIec.load(std::memory_order_relaxed) > 0 && data && size > 0 && offset >= 0) {
    uint8_t head[8192];
    jint n = size < static_cast<jint>(sizeof(head)) ? size : static_cast<jint>(sizeof(head));
    env->GetByteArrayRegion(data, offset, n, reinterpret_cast<jbyte*>(head));
    if (env->ExceptionCheck())
      env->ExceptionClear();
    else
      sniff(env, thiz, head, static_cast<size_t>(n));
  }
  return o_writeByte(env, thiz, data, offset, size, format, blocking);
}

jint h_writeShort(JNIEnv* env, jobject thiz, jshortArray data, jint offset, jint size, jint format,
                  jboolean blocking) {
  if (g_pendingIec.load(std::memory_order_relaxed) > 0 && data && size > 0 && offset >= 0) {
    jshort head[4096];
    jint n = size < 4096 ? size : 4096;
    env->GetShortArrayRegion(data, offset, n, head);
    if (env->ExceptionCheck())
      env->ExceptionClear();
    else
      sniff(env, thiz, reinterpret_cast<const uint8_t*>(head), static_cast<size_t>(n) * 2);
  }
  return o_writeShort(env, thiz, data, offset, size, format, blocking);
}

jint h_writeNative(JNIEnv* env, jobject thiz, jobject buffer, jint position, jint size, jint format,
                   jboolean blocking) {
  if (g_pendingIec.load(std::memory_order_relaxed) > 0 && buffer && size > 0 && position >= 0) {
    auto* base = static_cast<uint8_t*>(env->GetDirectBufferAddress(buffer));
    if (base) {
      jint n = size < 8192 ? size : 8192;
      sniff(env, thiz, base + position, static_cast<size_t>(n));
    }
  }
  return o_writeNative(env, thiz, buffer, position, size, format, blocking);
}

jint h_getPosition(JNIEnv* env, jobject thiz) {
  jint position = o_getPosition(env, thiz);
  if (position > 0) {
    jint offset = offsetFor(env, thiz);
    if (offset)
      position += offset;
  }
  return position;
}

jint h_getTimestamp(JNIEnv* env, jobject thiz, jlongArray values) {
  jint result = o_getTimestamp(env, thiz, values);
  if (result != 0 || !values)
    return result;
  jint offset = offsetFor(env, thiz);
  if (!offset)
    return result;
  jlong frames = 0;
  env->GetLongArrayRegion(values, 0, 1, &frames);
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
    return result;
  }
  if (frames > 0) {
    frames += offset;
    env->SetLongArrayRegion(values, 0, 1, &frames);
  }
  return result;
}

// ---- installation ----

bool hookOne(zygisk::Api* api, JNIEnv* env, const char* name, const char* signature, void* fn,
             void** original) {
  JNINativeMethod method{const_cast<char*>(name), const_cast<char*>(signature), fn};
  api->hookJniNativeMethods(env, "android/media/AudioTrack", &method, 1);
  if (!method.fnPtr) {
    LOGE("AudioTrack.%s%s not found: that fix stays off", name, signature);
    return false;
  }
  *original = method.fnPtr;
  return true;
}

void installHooks(zygisk::Api* api, JNIEnv* env) {
  jclass cls = env->FindClass("android/media/AudioTrack");
  if (!cls) {
    env->ExceptionClear();
    LOGE("android.media.AudioTrack not found");
    return;
  }
  g_nativeField = env->GetFieldID(cls, "mNativeTrackInJavaObj", "J");
  env->DeleteLocalRef(cls);
  if (!g_nativeField) {
    env->ExceptionClear();
    LOGE("AudioTrack.mNativeTrackInJavaObj not found: nothing hooked");
    return;
  }

  bool setup = hookOne(api, env, "native_setup",
                       "(Ljava/lang/Object;Ljava/lang/Object;[IIIIII[IJZ)I",
                       reinterpret_cast<void*>(h_setup), reinterpret_cast<void**>(&o_setup));
  if (!setup)
    return;  // buffers and track classification both need setup
  hookOne(api, env, "native_release", "()V", reinterpret_cast<void*>(h_release),
          reinterpret_cast<void**>(&o_release));
  hookOne(api, env, "native_finalize", "()V", reinterpret_cast<void*>(h_finalize),
          reinterpret_cast<void**>(&o_finalize));

  bool position = g_flags.dtsSync || g_flags.iecSync;
  if (position) {
    bool p = hookOne(api, env, "native_get_position", "()I", reinterpret_cast<void*>(h_getPosition),
                     reinterpret_cast<void**>(&o_getPosition));
    bool ts = hookOne(api, env, "native_get_timestamp", "([J)I",
                      reinterpret_cast<void*>(h_getTimestamp),
                      reinterpret_cast<void**>(&o_getTimestamp));
    if (!p || !ts) {
      // A shifted head position without a shifted timestamp (or the reverse) would make the clock jump:
      // turn the lip-sync fixes off. The hooks that did bind just pass through.
      g_flags.dtsSync = false;
      g_flags.iecSync = false;
      LOGE("position hooks incomplete: lip-sync fixes off");
    }
  }
  if (g_flags.iecSync || g_flags.dtsSync) {
    bool b = hookOne(api, env, "native_write_byte", "([BIIIZ)I", reinterpret_cast<void*>(h_writeByte),
                     reinterpret_cast<void**>(&o_writeByte));
    bool s = hookOne(api, env, "native_write_short", "([SIIIZ)I",
                     reinterpret_cast<void*>(h_writeShort), reinterpret_cast<void**>(&o_writeShort));
    bool n = hookOne(api, env, "native_write_native_bytes", "(Ljava/lang/Object;IIIZ)I",
                     reinterpret_cast<void*>(h_writeNative), reinterpret_cast<void**>(&o_writeNative));
    if (!b || !s || !n)
      LOGW("write hooks incomplete: some IEC tracks may stay unchanged");
  }
  LOGI("installed: buffers=%d dts_sync=%d iec_sync=%d", g_flags.buffers, g_flags.dtsSync,
       g_flags.iecSync);
}

std::string jstr(JNIEnv* env, jstring s) {
  if (!s)
    return {};
  const char* c = env->GetStringUTFChars(s, nullptr);
  std::string out = c ? c : "";
  if (c)
    env->ReleaseStringUTFChars(s, c);
  return out;
}

class AudioFix : public zygisk::ModuleBase {
public:
  void onLoad(zygisk::Api* api, JNIEnv* env) override {
    api_ = api;
    env_ = env;
  }

  void preAppSpecialize(zygisk::AppSpecializeArgs* args) override {
    std::string name = jstr(env_, args->nice_name);
    for (const char* pkg : kTargetPackages) {
      if (name == pkg)
        target_ = true;
    }
    if (!target_) {
      api_->setOption(zygisk::DLCLOSE_MODULE_LIBRARY);
      return;
    }
    // The module directory is only reachable before the app sandbox is applied.
    int dir = api_->getModuleDir();
    if (dir >= 0) {
      g_flags.buffers = faccessat(dir, "disable_buffers", F_OK, 0) != 0;
      g_flags.dtsSync = faccessat(dir, "disable_dts_sync", F_OK, 0) != 0;
      g_flags.iecSync = faccessat(dir, "disable_iec_sync", F_OK, 0) != 0;
      close(dir);
    }
  }

  void postAppSpecialize(const zygisk::AppSpecializeArgs*) override {
    if (target_)
      installHooks(api_, env_);
  }

private:
  zygisk::Api* api_ = nullptr;
  JNIEnv* env_ = nullptr;
  bool target_ = false;
};

}  // namespace

REGISTER_ZYGISK_MODULE(AudioFix)

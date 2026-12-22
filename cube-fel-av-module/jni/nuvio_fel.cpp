// nuvio_cube_fel_av: Dolby Vision profile 7 FEL for Nuvio's built-in ExoPlayer on Fire TV Cube 3rd Gen
// (gazelle, OMX.amlogic.*), plus the seamless-branching (EOS) filter and the audio fixes of Nuvio Arc FEL.
//
// FEL part: daivietpda's cube3_nuvio_fel, derived from kushmint's onn_nuvio_fel / onn_syncler_fel
// (GPL-2.0-or-later). EOS filter and audio fixes: robertdanny13-cpu (see eos_filter.hpp, audio_fix.hpp).
// The combined module is GPL-3.0-or-later.

#include <jni.h>
#include <string.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#define TAG "NuvioFEL"

#include "codec_policy.hpp"
#include "fel_engine.hpp"
#include "zygisk.hpp"
#include "eos_filter.hpp"
#include "notify.hpp"
#include "audio_fix.hpp"

namespace {

using namespace nuvio_fel;

constexpr const char* kTargetPackages[] = {
    "com.nuvio.app",      "com.nuvio.tv",       "com.nuvio.tv.test",
    "com.nuvio.appdebug", "com.nuviodebug.com", "com.nuvio.tv.debug",
};
constexpr int kBufferFlagCodecConfig = 2;

// Read from the module directory at app start (empty disable_* files turn a part off).
bool g_felEnabled = true;
bool g_eosFilter = true;

enum class SetupArity {
  Unknown,
  Legacy3,
  Api31Plus5,
};

struct StateInactive {};

struct StateProbingP7 {
  int width = 0;
  int height = 0;
  int probes = 0;
};

struct StateActiveFel {
  FelHandle handle;
};

struct StatePassthrough {};

using StreamState = std::variant<StateInactive, StateProbingP7, StateActiveFel, StatePassthrough>;

struct CodecSlot {
  jweak ref = nullptr;
  std::mutex lock;
  CodecIdentity identity{};
  jint pid = -1;
  jint uid = -1;
  jobject callback = nullptr; // global ref; destroyed via CodecRegistry / h_setCallback with valid JNIEnv*
  bool released = false;
  StreamState stream = StateInactive{};
};

FelLibrary g_felLib;
bool g_felReady = false;
SetupArity g_setupArity = SetupArity::Unknown;

void (*o_setup3)(JNIEnv*, jobject, jstring, jboolean, jboolean) = nullptr;
void (*o_setup5)(JNIEnv*, jobject, jstring, jboolean, jboolean, jint, jint) = nullptr;
void (*o_setCallback)(JNIEnv*, jobject, jobject) = nullptr;
void (*o_configure)(JNIEnv*, jobject, jobjectArray, jobjectArray, jobject, jobject, jobject, jint) = nullptr;
void (*o_queueInputBuffer)(JNIEnv*, jobject, jint, jint, jint, jlong, jint) = nullptr;
jobject (*o_getBuffer)(JNIEnv*, jobject, jboolean, jint) = nullptr;
void (*o_flush)(JNIEnv*, jobject) = nullptr;
void (*o_stop)(JNIEnv*, jobject) = nullptr;
void (*o_reset)(JNIEnv*, jobject) = nullptr;
void (*o_release)(JNIEnv*, jobject) = nullptr;

class CodecRegistry {
public:
  std::shared_ptr<CodecSlot> find(JNIEnv* env, jobject thiz, bool create) {
    std::shared_ptr<CodecSlot> result;
    std::vector<std::shared_ptr<CodecSlot>> dead;
    {
      std::lock_guard<std::mutex> g(mutex_);
      pruneLocked(env, dead);
      for (const auto& s : slots_) {
        if (env->IsSameObject(s->ref, thiz)) {
          result = s;
          break;
        }
      }
      if (!result && create) {
        result = std::make_shared<CodecSlot>();
        result->ref = env->NewWeakGlobalRef(thiz);
        slots_.push_back(result);
      }
    }
    cleanupRemoved(env, dead, "gc");
    return result;
  }

  void drop(JNIEnv* env, jobject thiz) {
    std::vector<std::shared_ptr<CodecSlot>> removed;
    {
      std::lock_guard<std::mutex> g(mutex_);
      for (size_t i = 0; i < slots_.size();) {
        auto& s = slots_[i];
        if (env->IsSameObject(s->ref, nullptr) || env->IsSameObject(s->ref, thiz)) {
          env->DeleteWeakGlobalRef(s->ref);
          s->ref = nullptr;
          removed.push_back(std::move(s));
          slots_.erase(slots_.begin() + static_cast<ptrdiff_t>(i));
        } else {
          ++i;
        }
      }
    }
    cleanupRemoved(env, removed, "release");
  }

private:
  void pruneLocked(JNIEnv* env, std::vector<std::shared_ptr<CodecSlot>>& dead) {
    for (size_t i = 0; i < slots_.size();) {
      auto& s = slots_[i];
      if (env->IsSameObject(s->ref, nullptr)) {
        env->DeleteWeakGlobalRef(s->ref);
        s->ref = nullptr;
        dead.push_back(std::move(s));
        slots_.erase(slots_.begin() + static_cast<ptrdiff_t>(i));
      } else {
        ++i;
      }
    }
  }

  static void cleanupRemoved(JNIEnv* env, std::vector<std::shared_ptr<CodecSlot>>& removed,
                             const char* why) {
    for (auto& s : removed) {
      std::lock_guard<std::mutex> g(s->lock);
      s->released = true;
      if (s->callback) {
        env->DeleteGlobalRef(s->callback);
        s->callback = nullptr;
      }
      if (auto* active = std::get_if<StateActiveFel>(&s->stream))
        active->handle.reset(why);
      s->stream = StateInactive{};
    }
  }

  std::mutex mutex_;
  std::vector<std::shared_ptr<CodecSlot>> slots_;
};

CodecRegistry g_registry;

std::string jstr(JNIEnv* env, jstring s) {
  if (!s)
    return {};
  const char* c = env->GetStringUTFChars(s, nullptr);
  std::string r = c ? c : "";
  if (c)
    env->ReleaseStringUTFChars(s, c);
  return r;
}

bool intValue(JNIEnv* env, jobject o, int* out) {
  if (!o)
    return false;
  jclass ic = env->FindClass("java/lang/Integer");
  if (!ic) {
    if (env->ExceptionCheck())
      env->ExceptionClear();
    return false;
  }
  bool ok = env->IsInstanceOf(o, ic) != JNI_FALSE;
  if (ok) {
    jmethodID iv = env->GetMethodID(ic, "intValue", "()I");
    if (iv)
      *out = env->CallIntMethod(o, iv);
    else
      ok = false;
    if (env->ExceptionCheck()) {
      env->ExceptionClear();
      ok = false;
    }
  }
  env->DeleteLocalRef(ic);
  return ok;
}

jobject newInteger(JNIEnv* env, int v) {
  jclass ic = env->FindClass("java/lang/Integer");
  if (!ic) {
    if (env->ExceptionCheck())
      env->ExceptionClear();
    return nullptr;
  }
  jmethodID vo = env->GetStaticMethodID(ic, "valueOf", "(I)Ljava/lang/Integer;");
  jobject r = vo ? env->CallStaticObjectMethod(ic, vo, v) : nullptr;
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
    r = nullptr;
  }
  env->DeleteLocalRef(ic);
  return r;
}

void callOriginalSetup(JNIEnv* env, jobject thiz, jstring name, jboolean nameIsType,
                       jboolean encoder, jint pid, jint uid) {
  if (g_setupArity == SetupArity::Legacy3)
    o_setup3(env, thiz, name, nameIsType, encoder);
  else if (g_setupArity == SetupArity::Api31Plus5)
    o_setup5(env, thiz, name, nameIsType, encoder, pid, uid);
}

void handleSetupResult(JNIEnv* env, jobject thiz, jstring name, jboolean nameIsType,
                       jboolean encoder, jint pid, jint uid) {
  if (env->ExceptionCheck() || encoder)
    return;
  std::string n = jstr(env, name);
  if (n.rfind("video/", 0) != 0 && n.find("amlogic") == std::string::npos)
    return;
  std::shared_ptr<CodecSlot> slot = g_registry.find(env, thiz, true);
  if (!slot)
    return;
  std::lock_guard<std::mutex> g(slot->lock);
  slot->identity.name = std::move(n);
  slot->identity.nameIsType = (nameIsType != JNI_FALSE);
  slot->identity.known = true;
  slot->pid = pid;
  slot->uid = uid;
}

void h_setup3(JNIEnv* env, jobject thiz, jstring name, jboolean nameIsType, jboolean encoder) {
  o_setup3(env, thiz, name, nameIsType, encoder);
  handleSetupResult(env, thiz, name, nameIsType, encoder, -1, -1);
}

void h_setup5(JNIEnv* env, jobject thiz, jstring name, jboolean nameIsType, jboolean encoder,
              jint pid, jint uid) {
  o_setup5(env, thiz, name, nameIsType, encoder, pid, uid);
  handleSetupResult(env, thiz, name, nameIsType, encoder, pid, uid);
}

void h_setCallback(JNIEnv* env, jobject thiz, jobject cb) {
  o_setCallback(env, thiz, cb);
  if (env->ExceptionCheck())
    return;
  std::shared_ptr<CodecSlot> slot = g_registry.find(env, thiz, false);
  if (!slot)
    return;
  std::lock_guard<std::mutex> g(slot->lock);
  if (slot->released)
    return;
  if (slot->callback) {
    env->DeleteGlobalRef(slot->callback);
    slot->callback = nullptr;
  }
  slot->callback = cb ? env->NewGlobalRef(cb) : nullptr;
}

// Cube 3's OMX.amlogic.dolby-vision.dvhe.decoder enforces max-concurrent-instances=1, so the
// previous codec instance must be released before setting up the replacement dvhe instance.
bool swapCodecTo(JNIEnv* env, jobject thiz, CodecSlot& slot, std::string_view targetName) {
  std::string target(targetName);
  o_release(env, thiz);
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
    LOGE("swap to %s: release failed", target.c_str());
    return false;
  }

  jstring dv = env->NewStringUTF(target.c_str());
  callOriginalSetup(env, thiz, dv, JNI_FALSE, JNI_FALSE, slot.pid, slot.uid);
  env->DeleteLocalRef(dv);

  if (env->ExceptionCheck()) {
    env->ExceptionClear();
    LOGE("swap to %s failed, rolling back to %s", target.c_str(), slot.identity.name.c_str());
    jstring orig = env->NewStringUTF(slot.identity.name.c_str());
    callOriginalSetup(env, thiz, orig, slot.identity.nameIsType ? JNI_TRUE : JNI_FALSE, JNI_FALSE,
                      slot.pid, slot.uid);
    env->DeleteLocalRef(orig);
    if (env->ExceptionCheck()) {
      env->ExceptionClear();
      LOGE("swap rollback to %s failed", slot.identity.name.c_str());
      slot.identity = {};
      return false;
    }
    if (slot.callback) {
      o_setCallback(env, thiz, slot.callback);
      if (env->ExceptionCheck()) {
        env->ExceptionClear();
        LOGE("swap rollback setCallback failed");
      }
    }
    return false;
  }

  if (slot.callback) {
    o_setCallback(env, thiz, slot.callback);
    if (env->ExceptionCheck()) {
      env->ExceptionClear();
      LOGE("swap to %s: setCallback failed", target.c_str());
    }
  }

  slot.identity.name = std::move(target);
  slot.identity.nameIsType = false;
  slot.identity.known = true;
  return true;
}

void closeStreamLocked(CodecSlot& slot, const char* why) {
  if (auto* active = std::get_if<StateActiveFel>(&slot.stream))
    active->handle.reset(why);
  slot.stream = StateInactive{};
}

void h_configure(JNIEnv* env, jobject thiz, jobjectArray keys, jobjectArray values, jobject surface,
                 jobject crypto, jobject descrambler, jint flags) {
  std::string mime;
  int profile = -1, width = 0, height = 0, profileIdx = -1, mimeIdx = -1;
  jsize n = keys ? env->GetArrayLength(keys) : 0;
  for (jsize i = 0; i < n; i++) {
    jstring k = static_cast<jstring>(env->GetObjectArrayElement(keys, i));
    std::string key = jstr(env, k);
    env->DeleteLocalRef(k);
    jobject v = env->GetObjectArrayElement(values, i);
    if (key == "mime" && v) {
      mime = jstr(env, static_cast<jstring>(v));
      mimeIdx = i;
    } else if (key == "profile") {
      intValue(env, v, &profile);
      profileIdx = i;
    } else if (key == "width") {
      intValue(env, v, &width);
    } else if (key == "height") {
      intValue(env, v, &height);
    }
    if (v)
      env->DeleteLocalRef(v);
  }

  bool encoder = (flags & 1) != 0; // CONFIGURE_FLAG_ENCODE
  bool wantSlot = !encoder && (mime == kMimeDolbyVision || mime == kMimeHevc);
  std::shared_ptr<CodecSlot> slot = g_registry.find(env, thiz, wantSlot);

  ConfigurePlan plan{};
  if (slot) {
    bool released = false;
    {
      std::lock_guard<std::mutex> g(slot->lock);
      if (slot->released) {
        released = true;
      } else {
        closeStreamLocked(*slot, "reconfigure");

        ConfigureRequest req{};
        req.mime = mime;
        req.profile = profile;
        req.width = width;
        req.height = height;
        req.hasSurface = (surface != nullptr);
        req.hasCrypto = (crypto != nullptr);
        req.encoder = encoder;
        req.felReady = g_felReady;

        plan = planConfigure(slot->identity, req);
        if (plan.swapCodec) {
          std::string was = slot->identity.name;
          bool swapped = swapCodecTo(env, thiz, *slot, plan.swapTarget);
          plan = finalizeSwapResult(plan, swapped);
          LOGI("configure %s profile 0x%x (%dx%d) on %s: %s", mime.c_str(), profile, width, height,
               was.c_str(), swapped ? "swapped to dvhe decoder" : "swap failed, left as is");
        }
      }
    }
    if (released)
      slot.reset();
  }

  if (plan.rewriteMime && mimeIdx >= 0) {
    std::string targetMime(plan.targetMime);
    if (jstring dvMime = env->NewStringUTF(targetMime.c_str())) {
      env->SetObjectArrayElement(values, mimeIdx, dvMime);
      env->DeleteLocalRef(dvMime);
    } else if (env->ExceptionCheck()) {
      env->ExceptionClear();
    }
  }
  if (plan.rewriteProfile && profileIdx >= 0) {
    if (jobject p = newInteger(env, plan.targetProfile)) {
      env->SetObjectArrayElement(values, profileIdx, p);
      env->DeleteLocalRef(p);
    }
  }

  if (mime == kMimeDolbyVision || plan.rewriteMime) {
    const char* action =
        plan.activateP7Fel ? "P7: FEL/convert path, profile -> DvheSt"
                           : ((plan.swapCodec || plan.rewriteMime) ? "swapped to dvhe" : "untouched");
    LOGI("configure %s profile 0x%x %dx%d surface %d crypto %d -> %s",
         plan.rewriteMime ? "video/dolby-vision" : mime.c_str(), profile, width, height,
         surface != nullptr, crypto != nullptr, action);
  } else if (!mime.empty() && startsWith(mime, "video/")) {
    LOGI("configure %s profile 0x%x %dx%d: not DV, untouched", mime.c_str(), profile, width,
         height);
  }

  o_configure(env, thiz, keys, values, surface, crypto, descrambler, flags);

  if (slot && plan.activateP7Fel && !env->ExceptionCheck()) {
    std::lock_guard<std::mutex> g(slot->lock);
    if (!slot->released)
      slot->stream = StateProbingP7{width, height, 0};
  }
}

void h_queueInputBuffer(JNIEnv* env, jobject thiz, jint index, jint offset, jint size, jlong ptsUs,
                        jint flags) {
  std::shared_ptr<CodecSlot> slot = g_registry.find(env, thiz, false);
  if (!slot || size <= 0 || (flags & kBufferFlagCodecConfig)) {
    o_queueInputBuffer(env, thiz, index, offset, size, ptsUs, flags);
    return;
  }

  std::unique_lock<std::mutex> lk(slot->lock);
  if (std::holds_alternative<StateInactive>(slot->stream) ||
      std::holds_alternative<StatePassthrough>(slot->stream)) {
    lk.unlock();
    o_queueInputBuffer(env, thiz, index, offset, size, ptsUs, flags);
    return;
  }

  jobject bb = o_getBuffer(env, thiz, JNI_TRUE, index);
  if (env->ExceptionCheck() || !bb) {
    env->ExceptionClear();
    LOGW("getBuffer(%d) failed", index);
    lk.unlock();
    o_queueInputBuffer(env, thiz, index, offset, size, ptsUs, flags);
    return;
  }
  uint8_t* base = static_cast<uint8_t*>(env->GetDirectBufferAddress(bb));
  jlong cap = env->GetDirectBufferCapacity(bb);
  env->DeleteLocalRef(bb);
  if (!base || offset < 0 || static_cast<jlong>(offset) + size > cap) {
    LOGW("bad buffer %p cap %lld off %d size %d", base, (long long)cap, offset, size);
    lk.unlock();
    o_queueInputBuffer(env, thiz, index, offset, size, ptsUs, flags);
    return;
  }
  uint8_t* data = base + offset;

  // Seamless-branching joins: drop end-of-sequence / end-of-bitstream NALs (base layer and EL) before the FEL
  // engine and the decoder see them, so neither flushes in the middle of the film.
  if (g_eosFilter) {
    size_t kept = eos_filter::strip(data, static_cast<size_t>(size));
    if (kept != static_cast<size_t>(size)) {
      static std::atomic<unsigned> logged{0};
      if (logged.fetch_add(1) < 8)
        LOGI("EOS filter: removed %d B of end-of-sequence NALs at pts %lld", size - static_cast<jint>(kept),
             (long long)ptsUs);
      size = static_cast<jint>(kept);
      notify::send(env, "Seamless-naad: EOS gefilterd, geen zwart beeld");
    }
  }

  if (auto* probing = std::get_if<StateProbingP7>(&slot->stream)) {
    FelHandle opened;
    std::string note;
    ProbeStepResult res = probeAndOpenFel(g_felLib.api(), probing->width, probing->height,
                                          probing->probes, data, static_cast<size_t>(size), opened, &note);
    if (!note.empty())
      notify::send(env, note);
    if (res == ProbeStepResult::NeedMoreAUs) {
      lk.unlock();
      o_queueInputBuffer(env, thiz, index, offset, size, ptsUs, flags);
      return;
    }
    if (res == ProbeStepResult::Passthrough) {
      slot->stream = StatePassthrough{};
      lk.unlock();
      o_queueInputBuffer(env, thiz, index, offset, size, ptsUs, flags);
      return;
    }
    slot->stream = StateActiveFel{std::move(opened)};
  }

  auto* active = std::get_if<StateActiveFel>(&slot->stream);
  if (!active || !active->handle) {
    lk.unlock();
    o_queueInputBuffer(env, thiz, index, offset, size, ptsUs, flags);
    return;
  }

  const DvfpApi& api = g_felLib.api();
  const uint8_t* out = nullptr;
  size_t outSize = 0;
  if (api.filter(active->handle.raw(), data, static_cast<size_t>(size), &out, &outSize) != 0 ||
      !out || !outSize) {
    api.drop(active->handle.raw());
    active->handle.counters().drops++;
    lk.unlock();
    o_queueInputBuffer(env, thiz, index, offset, size, ptsUs, flags);
    return;
  }
  if (static_cast<jlong>(offset) + static_cast<jlong>(outSize) > cap) {
    active->handle.counters().tooBig++;
    api.drop(active->handle.raw());
    LOGW("filtered AU %zu B > capacity %lld: queued unfiltered", outSize, (long long)cap - offset);
    lk.unlock();
    o_queueInputBuffer(env, thiz, index, offset, size, ptsUs, flags);
    return;
  }
  if (out != data)
    memmove(data, out, outSize);

  o_queueInputBuffer(env, thiz, index, offset, static_cast<jint>(outSize), ptsUs, flags);
  if (env->ExceptionCheck()) {
    api.drop(active->handle.raw());
    active->handle.counters().drops++;
    return;
  }

  api.commit(active->handle.raw(), ptsUs);
  FelCounters& c = active->handle.counters();
  c.queued++;
  c.filtered++;
  if (static_cast<size_t>(size) > outSize)
    c.shrunkBytes += static_cast<size_t>(size) - outSize;
  if (c.queued == 1 || c.queued % 2400 == 0)
    LOGI("queued %llu (AU %d -> %zu B, pts %lld)", (unsigned long long)c.queued, size, outSize,
         (long long)ptsUs);
}

void h_flush(JNIEnv* env, jobject thiz) {
  if (std::shared_ptr<CodecSlot> slot = g_registry.find(env, thiz, false)) {
    std::lock_guard<std::mutex> g(slot->lock);
    if (auto* active = std::get_if<StateActiveFel>(&slot->stream))
      active->handle.flush();
  }
  o_flush(env, thiz);
}

void closeFor(JNIEnv* env, jobject thiz, const char* why) {
  jthrowable pending = env->ExceptionCheck() ? env->ExceptionOccurred() : nullptr;
  if (pending)
    env->ExceptionClear();
  if (std::shared_ptr<CodecSlot> slot = g_registry.find(env, thiz, false)) {
    std::lock_guard<std::mutex> g(slot->lock);
    closeStreamLocked(*slot, why);
  }
  if (pending) {
    env->Throw(pending);
    env->DeleteLocalRef(pending);
  }
}

void h_stop(JNIEnv* env, jobject thiz) {
  o_stop(env, thiz);
  closeFor(env, thiz, "stop");
}

void h_reset(JNIEnv* env, jobject thiz) {
  o_reset(env, thiz);
  closeFor(env, thiz, "reset");
}

void h_release(JNIEnv* env, jobject thiz) {
  o_release(env, thiz);
  jthrowable pending = env->ExceptionCheck() ? env->ExceptionOccurred() : nullptr;
  if (pending)
    env->ExceptionClear();
  g_registry.drop(env, thiz);
  if (pending) {
    env->Throw(pending);
    env->DeleteLocalRef(pending);
  }
}

jobject h_getBufferProbe(JNIEnv* env, jobject thiz, jboolean input, jint index) {
  return o_getBuffer(env, thiz, input, index);
}

SetupArity probeSetupArity(JNIEnv* env, jclass mc) {
  if (env->GetMethodID(mc, "native_setup", "(Ljava/lang/String;ZZ)V") != nullptr)
    return SetupArity::Legacy3;
  if (env->ExceptionCheck())
    env->ExceptionClear();

  if (env->GetMethodID(mc, "native_setup", "(Ljava/lang/String;ZZII)V") != nullptr)
    return SetupArity::Api31Plus5;
  if (env->ExceptionCheck())
    env->ExceptionClear();

  return SetupArity::Unknown;
}

bool installMediaCodecHooks(zygisk::Api* api, JNIEnv* env) {
  jclass mc = env->FindClass("android/media/MediaCodec");
  if (!mc) {
    if (env->ExceptionCheck())
      env->ExceptionClear();
    LOGE("MediaCodec class not found: not hooking");
    return false;
  }

  g_setupArity = probeSetupArity(env, mc);
  if (g_setupArity == SetupArity::Unknown) {
    env->DeleteLocalRef(mc);
    LOGE("MediaCodec.native_setup signature not recognized: not hooking");
    return false;
  }

  const char* setupSig =
      (g_setupArity == SetupArity::Legacy3) ? "(Ljava/lang/String;ZZ)V" : "(Ljava/lang/String;ZZII)V";
  void* setupHook = (g_setupArity == SetupArity::Legacy3) ? reinterpret_cast<void*>(h_setup3)
                                                          : reinterpret_cast<void*>(h_setup5);

  JNINativeMethod hooks[9] = {
      {"getBuffer", "(ZI)Ljava/nio/ByteBuffer;", reinterpret_cast<void*>(h_getBufferProbe)},
      {"native_setup", setupSig, setupHook},
      {"native_setCallback", "(Landroid/media/MediaCodec$Callback;)V",
       reinterpret_cast<void*>(h_setCallback)},
      {"native_configure",
       "([Ljava/lang/String;[Ljava/lang/Object;Landroid/view/Surface;Landroid/media/MediaCrypto;"
       "Landroid/os/IHwBinder;I)V",
       reinterpret_cast<void*>(h_configure)},
      {"native_queueInputBuffer", "(IIIJI)V", reinterpret_cast<void*>(h_queueInputBuffer)},
      {"native_flush", "()V", reinterpret_cast<void*>(h_flush)},
      {"native_stop", "()V", reinterpret_cast<void*>(h_stop)},
      {"native_reset", "()V", reinterpret_cast<void*>(h_reset)},
      {"native_release", "()V", reinterpret_cast<void*>(h_release)},
  };

  for (const auto& entry : hooks) {
    if (env->GetMethodID(mc, entry.name, entry.signature) == nullptr) {
      if (env->ExceptionCheck())
        env->ExceptionClear();
      LOGE("MediaCodec.%s%s not found: not hooking", entry.name, entry.signature);
      env->DeleteLocalRef(mc);
      return false;
    }
  }
  env->DeleteLocalRef(mc);

  api->hookJniNativeMethods(env, "android/media/MediaCodec", hooks, 9);

  bool allBound = true;
  for (const auto& entry : hooks) {
    if (!entry.fnPtr) {
      allBound = false;
      LOGE("hook bind failed for %s%s", entry.name, entry.signature);
    }
  }

  if (!allBound) {
    std::vector<JNINativeMethod> rollback;
    for (const auto& entry : hooks) {
      if (entry.fnPtr)
        rollback.push_back(entry);
    }
    if (!rollback.empty())
      api->hookJniNativeMethods(env, "android/media/MediaCodec", rollback.data(),
                                static_cast<int>(rollback.size()));
    LOGE("MediaCodec hooks incomplete: rolled back %zu partial hooks", rollback.size());
    return false;
  }

  o_getBuffer = reinterpret_cast<decltype(o_getBuffer)>(hooks[0].fnPtr);
  if (g_setupArity == SetupArity::Legacy3)
    o_setup3 = reinterpret_cast<decltype(o_setup3)>(hooks[1].fnPtr);
  else
    o_setup5 = reinterpret_cast<decltype(o_setup5)>(hooks[1].fnPtr);
  o_setCallback = reinterpret_cast<decltype(o_setCallback)>(hooks[2].fnPtr);
  o_configure = reinterpret_cast<decltype(o_configure)>(hooks[3].fnPtr);
  o_queueInputBuffer = reinterpret_cast<decltype(o_queueInputBuffer)>(hooks[4].fnPtr);
  o_flush = reinterpret_cast<decltype(o_flush)>(hooks[5].fnPtr);
  o_stop = reinterpret_cast<decltype(o_stop)>(hooks[6].fnPtr);
  o_reset = reinterpret_cast<decltype(o_reset)>(hooks[7].fnPtr);
  o_release = reinterpret_cast<decltype(o_release)>(hooks[8].fnPtr);

  LOGI("MediaCodec hooks installed (setup=%s, configure %p queue %p flush %p stop %p reset %p "
       "release %p)",
       g_setupArity == SetupArity::Legacy3 ? "3-arg" : "5-arg", hooks[3].fnPtr, hooks[4].fnPtr,
       hooks[5].fnPtr, hooks[6].fnPtr, hooks[7].fnPtr, hooks[8].fnPtr);
  return true;
}

class NuvioFel : public zygisk::ModuleBase {
public:
  void onLoad(zygisk::Api* api, JNIEnv* env) override {
    api_ = api;
    env_ = env;
  }

  void preAppSpecialize(zygisk::AppSpecializeArgs* args) override {
    std::string name = jstr(env_, args->nice_name);
    notify::g_process = name;
    target_ = false;
    for (const char* pkg : kTargetPackages) {
      if (name == pkg)
        target_ = true;
    }
    if (!target_) {
      api_->setOption(zygisk::DLCLOSE_MODULE_LIBRARY);
      return;
    }
    appDataDir_ = jstr(env_, args->app_data_dir);
    int dirfd = api_->getModuleDir();
    if (dirfd >= 0) {
      auto off = [dirfd](const char* file) { return faccessat(dirfd, file, F_OK, 0) == 0; };
      g_felEnabled = !off("disable_fel");
      audiofix::g_felWanted = g_felEnabled;
      g_eosFilter = !off("disable_eos");
      audiofix::g_flags.buffers = !off("disable_buffers");
      audiofix::g_flags.dtsSync = !off("disable_dts_sync");
      audiofix::g_flags.iecSync = !off("disable_iec_sync");
      notify::g_enabled = !off("disable_notify");
    }
    if (g_felEnabled && (dirfd < 0 || !g_felLib.stageFromModuleDir(dirfd)))
      LOGE("cannot read %s from the module dir", kLibName);
    if (dirfd >= 0)
      close(dirfd);
    LOGI("settings: fel=%d eos_filter=%d buffers=%d dts_sync=%d iec_sync=%d", g_felEnabled, g_eosFilter,
         audiofix::g_flags.buffers, audiofix::g_flags.dtsSync, audiofix::g_flags.iecSync);
  }

  void postAppSpecialize(const zygisk::AppSpecializeArgs*) override {
    if (!target_)
      return;
    audiofix::installHooks(api_, env_);
    if (!g_felEnabled) {
      g_felReady = false;
      LOGI("FEL off (disable_fel): MediaCodec untouched");
      return;
    }
    if (!g_felLib.load(appDataDir_)) {
      g_felReady = false;
      return;
    }
    g_felReady = installMediaCodecHooks(api_, env_);
  }

private:
  zygisk::Api* api_ = nullptr;
  JNIEnv* env_ = nullptr;
  bool target_ = false;
  std::string appDataDir_;
};

} // namespace

REGISTER_ZYGISK_MODULE(NuvioFel)

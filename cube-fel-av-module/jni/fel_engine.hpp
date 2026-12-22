#pragma once

#include <android/dlext.h>
#include <android/log.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <atomic>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#ifndef TAG
#define TAG "NuvioFEL"
#endif

#ifndef LOGI
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, TAG, __VA_ARGS__)
#endif

namespace nuvio_fel {

inline constexpr const char* kLibName = "libdvfelplay.so";
// Name the library is loaded under. Deliberately without "dvfelplay": Nuvio Arc's stats panel looks for that
// name in /proc/self/maps to say "FEL via system module". The module adds a marker with that name only once
// FEL really starts (markFelActive), so the panel confirms real FEL instead of "library loaded".
inline constexpr const char* kLoadName = "libnvfp.so";

struct dvfp;

struct dvfp_rpu_info {
  int has_rpu;
  int profile;
  int el_type;
  int has_el;
};

enum {
  DVFP_EL_NONE = 0,
  DVFP_EL_MEL = 1,
  DVFP_EL_FEL = 2,
};

enum {
  DVFP_MODE_CONVERT = 0,
  DVFP_MODE_FEL = 1,
};

struct dvfp_stats {
  uint64_t composed, mapped_only, passthrough, no_el_skipped, el_decoded, el_inputs, el_outputs,
      el_overflow, no_crc_match, stale;
  double gpu_ms_avg, gpu_ms_max;
};

struct DvfpApi {
  int (*api_version)(void) = nullptr;
  const char* (*version)(void) = nullptr;
  int (*available)(void) = nullptr;
  const char* (*module_version)(char*, size_t) = nullptr;
  int (*probe)(const uint8_t*, size_t, dvfp_rpu_info*) = nullptr;
  dvfp* (*open)(int, int, int) = nullptr;
  void (*close)(dvfp*) = nullptr;
  int (*filter)(dvfp*, const uint8_t*, size_t, const uint8_t**, size_t*) = nullptr;
  void (*commit)(dvfp*, int64_t) = nullptr;
  void (*drop)(dvfp*) = nullptr;
  void (*flush)(dvfp*) = nullptr;
  void (*get_stats)(const dvfp*, dvfp_stats*) = nullptr;
};

struct FelCounters {
  uint64_t queued = 0;
  uint64_t filtered = 0;
  uint64_t shrunkBytes = 0;
  uint64_t tooBig = 0;
  uint64_t drops = 0;
};

class FelHandle {
public:
  FelHandle() = default;
  FelHandle(const DvfpApi* api, dvfp* handle) : api_(api), handle_(handle) {}

  FelHandle(const FelHandle&) = delete;
  FelHandle& operator=(const FelHandle&) = delete;

  FelHandle(FelHandle&& other) noexcept
      : api_(other.api_), handle_(other.handle_), counters_(other.counters_) {
    other.api_ = nullptr;
    other.handle_ = nullptr;
    other.counters_ = {};
  }

  FelHandle& operator=(FelHandle&& other) noexcept {
    if (this != &other) {
      reset("move");
      api_ = other.api_;
      handle_ = other.handle_;
      counters_ = other.counters_;
      other.api_ = nullptr;
      other.handle_ = nullptr;
      other.counters_ = {};
    }
    return *this;
  }

  ~FelHandle() { reset("destroy"); }

  explicit operator bool() const { return api_ != nullptr && handle_ != nullptr; }
  dvfp* raw() const { return handle_; }
  const DvfpApi* api() const { return api_; }
  FelCounters& counters() { return counters_; }
  const FelCounters& counters() const { return counters_; }

  void flush() const {
    if (api_ && handle_) {
      LOGI("flush (queued %llu)", (unsigned long long)counters_.queued);
      api_->flush(handle_);
    }
  }

  void reset(const char* why = "close") {
    if (api_ && handle_) {
      dvfp_stats st{};
      api_->get_stats(handle_, &st);
      LOGI("close (%s): queued %llu filtered %llu shrunk %llu B too_big %llu drops %llu | "
           "composed %llu mapped_only %llu passthrough %llu el_in %llu el_out %llu el_decoded "
           "%llu overflow %llu no_crc %llu stale %llu",
           why ? why : "close", (unsigned long long)counters_.queued,
           (unsigned long long)counters_.filtered, (unsigned long long)counters_.shrunkBytes,
           (unsigned long long)counters_.tooBig, (unsigned long long)counters_.drops,
           (unsigned long long)st.composed, (unsigned long long)st.mapped_only,
           (unsigned long long)st.passthrough, (unsigned long long)st.el_inputs,
           (unsigned long long)st.el_outputs, (unsigned long long)st.el_decoded,
           (unsigned long long)st.el_overflow, (unsigned long long)st.no_crc_match,
           (unsigned long long)st.stale);
      api_->close(handle_);
    }
    api_ = nullptr;
    handle_ = nullptr;
    counters_ = {};
  }

private:
  const DvfpApi* api_ = nullptr;
  dvfp* handle_ = nullptr;
  FelCounters counters_{};
};

class FelLibrary {
public:
  bool stageFromModuleDir(int dirfd) {
    stagedBytes_.clear();
    if (dirfd < 0)
      return false;
    int fd = openat(dirfd, kLibName, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
      return false;
    struct stat st{};
    bool ok = fstat(fd, &st) == 0 && st.st_size > 0;
    if (ok) {
      stagedBytes_.resize(static_cast<size_t>(st.st_size));
      size_t got = 0;
      while (got < stagedBytes_.size()) {
        ssize_t r = read(fd, stagedBytes_.data() + got, stagedBytes_.size() - got);
        if (r < 0) {
          if (errno == EINTR)
            continue;
          break;
        }
        if (r == 0)
          break;
        got += static_cast<size_t>(r);
      }
      ok = (got == stagedBytes_.size());
    }
    close(fd);
    if (!ok)
      std::vector<uint8_t>().swap(stagedBytes_);
    return ok;
  }

  bool load(const std::string& appDataDir) {
    loaded_ = false;
#if !defined(__arm__)
    (void)appDataDir;
    LOGW("64-bit process: libdvfelplay is 32-bit only, FEL off");
    std::vector<uint8_t>().swap(stagedBytes_);
    return false;
#else
    if (stagedBytes_.empty()) {
      LOGE("%s not read from the module dir", kLibName);
      return false;
    }

    void* handle = loadViaMemfd();
    if (!handle && !appDataDir.empty())
      handle = loadViaCodeCache(appDataDir);

    std::vector<uint8_t>().swap(stagedBytes_);
    if (!handle)
      return false;

    DvfpApi bound{};
    bool ok = sym(handle, "dvfp_api_version", &bound.api_version) &&
              sym(handle, "dvfp_version", &bound.version) &&
              sym(handle, "dvfp_available", &bound.available) &&
              sym(handle, "dvfp_module_version", &bound.module_version) &&
              sym(handle, "dvfp_probe", &bound.probe) &&
              sym(handle, "dvfp_open", &bound.open) &&
              sym(handle, "dvfp_close", &bound.close) &&
              sym(handle, "dvfp_filter", &bound.filter) &&
              sym(handle, "dvfp_commit", &bound.commit) &&
              sym(handle, "dvfp_drop", &bound.drop) &&
              sym(handle, "dvfp_flush", &bound.flush) &&
              sym(handle, "dvfp_get_stats", &bound.get_stats);

    if (ok && bound.api_version() != 1) {
      LOGE("libdvfelplay API %d, need 1", bound.api_version());
      ok = false;
    }
    if (!ok) {
      dlclose(handle);
      return false;
    }

    api_ = bound;
    loaded_ = true;
    char mv[64]{};
    LOGI("libdvfelplay %s loaded, dvfel module '%s', available %d", api_.version(),
         api_.module_version(mv, sizeof mv), api_.available());
    return true;
#endif
  }

  bool isLoaded() const { return loaded_; }
  const DvfpApi& api() const { return api_; }

private:
  static bool writeAll(int fd, const uint8_t* data, size_t size) {
    size_t done = 0;
    while (done < size) {
      ssize_t w = write(fd, data + done, size - done);
      if (w < 0) {
        if (errno == EINTR)
          continue;
        return false;
      }
      if (w == 0)
        return false;
      done += static_cast<size_t>(w);
    }
    return true;
  }

  template <typename T>
  static bool sym(void* h, const char* name, T* out) {
    *out = reinterpret_cast<T>(dlsym(h, name));
    if (!*out)
      LOGE("missing %s", name);
    return *out != nullptr;
  }

  void* loadViaMemfd() const {
    int mfd = static_cast<int>(syscall(__NR_memfd_create, kLoadName, 1U /* MFD_CLOEXEC */));
    if (mfd < 0) {
      LOGW("memfd_create failed (%d): trying code_cache fallback", errno);
      return nullptr;
    }
    bool ok = writeAll(mfd, stagedBytes_.data(), stagedBytes_.size()) && lseek(mfd, 0, SEEK_SET) == 0;
    if (!ok) {
      LOGW("memfd write/seek failed (%d): trying code_cache fallback", errno);
      close(mfd);
      return nullptr;
    }
    android_dlextinfo ext{};
    ext.flags = ANDROID_DLEXT_USE_LIBRARY_FD;
    ext.library_fd = mfd;
    void* h = android_dlopen_ext(kLoadName, RTLD_NOW, &ext);
    close(mfd);
    if (!h)
      LOGW("android_dlopen_ext %s failed (%s): trying code_cache fallback", kLibName, dlerror());
    return h;
  }

  void* loadViaCodeCache(const std::string& appDataDir) const {
    std::string dir = appDataDir + "/code_cache";
    mkdir(dir.c_str(), 0700);
    std::string path = dir + "/.nvfp.so";
    int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0700);
    if (fd < 0) {
      LOGE("code_cache open %s failed (%d)", path.c_str(), errno);
      return nullptr;
    }
    bool wrote = writeAll(fd, stagedBytes_.data(), stagedBytes_.size());
    close(fd);
    if (!wrote) {
      LOGE("code_cache write %s failed (%d)", path.c_str(), errno);
      unlink(path.c_str());
      return nullptr;
    }
    void* h = dlopen(path.c_str(), RTLD_NOW);
    unlink(path.c_str());
    if (!h)
      LOGE("dlopen %s: %s", path.c_str(), dlerror());
    return h;
  }

  std::vector<uint8_t> stagedBytes_;
  DvfpApi api_{};
  bool loaded_ = false;
};

enum class ProbeStepResult {
  NeedMoreAUs,
  Opened,
  Passthrough,
};

// Maps a small memfd named "dvfelplay-fel-active" into this process once FEL composition has started, so Nuvio
// Arc's stats panel (which reads /proc/self/maps for "dvfelplay") shows "FEL via system module" only for real FEL.
inline void markFelActive() {
  static std::atomic<bool> done{false};
  if (done.exchange(true))
    return;
  int fd = static_cast<int>(syscall(__NR_memfd_create, "dvfelplay-fel-active", 1U /* MFD_CLOEXEC */));
  if (fd < 0) {
    LOGW("FEL marker: memfd_create failed (%d)", errno);
    return;
  }
  void* p = MAP_FAILED;
  if (ftruncate(fd, 4096) == 0)
    p = mmap(nullptr, 4096, PROT_READ, MAP_SHARED, fd, 0);
  close(fd);
  if (p == MAP_FAILED)
    LOGW("FEL marker: mmap failed (%d)", errno);
  else
    LOGI("FEL marker mapped for the Arc stats panel");
}

inline ProbeStepResult probeAndOpenFel(const DvfpApi& api, int width, int height, int& probes,
                                       const uint8_t* data, size_t size, FelHandle& outHandle,
                                       std::string* note = nullptr) {
  dvfp_rpu_info info{};
  if (api.probe(data, size, &info) != 0 || !info.has_rpu) {
    if (++probes >= 30) {
      LOGW("no RPU in the first %d access units: passthrough", probes);
      return ProbeStepResult::Passthrough;
    }
    return ProbeStepResult::NeedMoreAUs;
  }

  LOGI("probe: profile %d el_type %d has_el %d (after %d tries)", info.profile, info.el_type,
       info.has_el, probes + 1);
  if (info.profile != 7) {
    LOGI("not profile 7: passthrough");
    return ProbeStepResult::Passthrough;
  }

  if (info.el_type == DVFP_EL_FEL && api.available() == 1) {
    dvfp* h = api.open(width, height, DVFP_MODE_FEL);
    if (h) {
      char mv[64]{};
      LOGI("FEL on: %dx%d, libdvfelplay %s, dvfel %s", width, height, api.version(),
           api.module_version(mv, sizeof mv));
      outHandle = FelHandle(&api, h);
      markFelActive();
      if (note)
        *note = "Dolby Vision FEL";
      return ProbeStepResult::Opened;
    }
    LOGW("dvfp_open FEL failed, converting to 8.1 instead");
  } else {
    LOGI("%s: converting to 8.1", info.el_type == DVFP_EL_FEL ? "FEL but dvfel unavailable" : "MEL");
  }

  dvfp* h = api.open(width, height, DVFP_MODE_CONVERT);
  if (!h) {
    LOGE("dvfp_open CONVERT failed: passthrough (raw P7 RPU)");
    return ProbeStepResult::Passthrough;
  }
  outHandle = FelHandle(&api, h);
  return ProbeStepResult::Opened;
}

} // namespace nuvio_fel

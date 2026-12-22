#pragma once

#include <array>
#include <string>
#include <string_view>

namespace nuvio_fel {

inline constexpr int kDvheDtb = 0x80; // Dolby Vision Profile 7
inline constexpr int kDvheSt = 0x100; // Dolby Vision Profile 8.1

inline constexpr std::string_view kMimeDolbyVision = "video/dolby-vision";
inline constexpr std::string_view kMimeHevc = "video/hevc";

struct DecoderFamily {
  std::string_view prefix;
  std::string_view dvPrefix;
  std::string_view dvheDecoder;
  std::array<std::string_view, 2> hevcDecoders;
};

inline constexpr std::array<DecoderFamily, 2> kDecoderFamilies{{
    {
        "OMX.amlogic.",
        "OMX.amlogic.dolby-vision.",
        "OMX.amlogic.dolby-vision.dvhe.decoder",
        {"OMX.amlogic.hevc.decoder.awesome", "OMX.amlogic.hevc.decoder.awesome2"},
    },
    {
        "c2.amlogic.",
        "c2.amlogic.dolby-vision.",
        "c2.amlogic.dolby-vision.dvhe.decoder",
        {"c2.amlogic.hevc.decoder", ""},
    },
}};

inline bool startsWith(std::string_view s, std::string_view prefix) {
  return s.size() >= prefix.size() && s.substr(0, prefix.size()) == prefix;
}

inline const DecoderFamily* findDecoderFamily(std::string_view codecName) {
  for (const auto& fam : kDecoderFamilies) {
    if (startsWith(codecName, fam.prefix))
      return &fam;
  }
  return nullptr;
}

inline bool isHevcDecoder(const DecoderFamily& fam, std::string_view codecName) {
  for (std::string_view hevc : fam.hevcDecoders) {
    if (!hevc.empty() && codecName == hevc)
      return true;
  }
  return false;
}

inline bool isSecureCodec(std::string_view codecName) {
  return codecName.find(".secure") != std::string_view::npos;
}

// MediaCodecInfo.CodecProfileLevel Dolby Vision profiles carried in HEVC (dvhe/dvh1):
// DvheDer 0x4, DvheDen 0x8, DvheDtr 0x10, DvheStn 0x20 (P5), DvheDth 0x40, DvheDtb 0x80 (P7),
// DvheSt 0x100 (P8)
inline bool isHevcDvProfile(int profile) {
  return profile == 0x4 || profile == 0x8 || profile == 0x10 || profile == 0x20 ||
         profile == 0x40 || profile == 0x80 || profile == 0x100;
}

// Only P7/P8 profiles are safe to upgrade from "video/hevc" because 0x04 collides with
// MediaCodecInfo.CodecProfileLevel.HEVCProfileMainStill.
inline bool isHevcFallbackDvProfile(int profile) {
  return profile == kDvheDtb || profile == kDvheSt;
}

struct CodecIdentity {
  bool known = false;
  std::string name;
  bool nameIsType = false;
};

struct ConfigureRequest {
  std::string_view mime;
  int profile = -1;
  int width = 0;
  int height = 0;
  bool hasSurface = false;
  bool hasCrypto = false;
  bool encoder = false;
  bool felReady = false;
};

struct ConfigurePlan {
  bool swapCodec = false;
  std::string_view swapTarget;
  bool rewriteMime = false;
  std::string_view targetMime;
  bool rewriteProfile = false;
  int targetProfile = -1;
  bool activateP7Fel = false;
};

inline ConfigurePlan planConfigure(const CodecIdentity& id, const ConfigureRequest& req) {
  ConfigurePlan plan{};
  if (!req.felReady || req.encoder || !req.hasSurface || req.hasCrypto)
    return plan;

  const DecoderFamily* fam =
      (id.known && !id.nameIsType && !isSecureCodec(id.name)) ? findDecoderFamily(id.name) : nullptr;

  if (req.mime == kMimeHevc) {
    if (!fam || !isHevcDecoder(*fam, id.name) || !isHevcFallbackDvProfile(req.profile))
      return plan;

    plan.swapCodec = true;
    plan.swapTarget = fam->dvheDecoder;
    plan.rewriteMime = true;
    plan.targetMime = kMimeDolbyVision;
    if (req.profile == kDvheDtb) {
      plan.rewriteProfile = true;
      plan.targetProfile = kDvheSt;
      plan.activateP7Fel = true;
    }
    return plan;
  }

  if (req.mime == kMimeDolbyVision) {
    if (!fam || !startsWith(id.name, fam->dvPrefix))
      return plan;
    if (id.name != fam->dvheDecoder) {
      if (!isHevcDvProfile(req.profile))
        return plan;
      plan.swapCodec = true;
      plan.swapTarget = fam->dvheDecoder;
    }
    if (req.profile == kDvheDtb) {
      plan.rewriteProfile = true;
      plan.targetProfile = kDvheSt;
      plan.activateP7Fel = true;
    }
    return plan;
  }

  return plan;
}

inline ConfigurePlan finalizeSwapResult(ConfigurePlan plan, bool swapSucceeded) {
  if (!plan.swapCodec || swapSucceeded)
    return plan;

  plan.swapCodec = false;
  plan.swapTarget = {};
  plan.rewriteMime = false;
  plan.targetMime = {};
  plan.rewriteProfile = false;
  plan.targetProfile = -1;
  plan.activateP7Fel = false;
  return plan;
}

} // namespace nuvio_fel

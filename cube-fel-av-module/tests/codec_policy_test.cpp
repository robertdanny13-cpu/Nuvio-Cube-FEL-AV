#include "../jni/codec_policy.hpp"

#include <cstdio>
#include <cstdlib>

#define CHECK(cond)                                                                                \
  do {                                                                                             \
    if (!(cond)) {                                                                                 \
      std::fprintf(stderr, "CHECK failed at %s:%d: %s\n", __FILE__, __LINE__, #cond);              \
      std::abort();                                                                                \
    }                                                                                              \
  } while (0)

using namespace nuvio_fel;

static ConfigureRequest makeReq(std::string_view mime, int profile) {
  ConfigureRequest req{};
  req.mime = mime;
  req.profile = profile;
  req.width = 3840;
  req.height = 2160;
  req.hasSurface = true;
  req.hasCrypto = false;
  req.encoder = false;
  req.felReady = true;
  return req;
}

static void testFamilyClassification() {
  const DecoderFamily* omx = findDecoderFamily("OMX.amlogic.dolby-vision.dvhe.decoder");
  CHECK(omx != nullptr);
  CHECK(omx->dvheDecoder == "OMX.amlogic.dolby-vision.dvhe.decoder");
  CHECK(isHevcDecoder(*omx, "OMX.amlogic.hevc.decoder.awesome"));
  CHECK(isHevcDecoder(*omx, "OMX.amlogic.hevc.decoder.awesome2"));
  CHECK(!isHevcDecoder(*omx, "OMX.amlogic.hevc.decoder.awesome.secure"));

  const DecoderFamily* c2 = findDecoderFamily("c2.amlogic.dolby-vision.dav1.decoder");
  CHECK(c2 != nullptr);
  CHECK(c2->dvheDecoder == "c2.amlogic.dolby-vision.dvhe.decoder");
  CHECK(isHevcDecoder(*c2, "c2.amlogic.hevc.decoder"));
  CHECK(!isHevcDecoder(*c2, "OMX.amlogic.hevc.decoder.awesome"));

  CHECK(findDecoderFamily("OMX.google.hevc.decoder") == nullptr);
  CHECK(isSecureCodec("OMX.amlogic.dolby-vision.dav1.decoder.secure"));
  CHECK(!isSecureCodec("OMX.amlogic.dolby-vision.dav1.decoder"));
}

static void testDirectDvheP7() {
  CodecIdentity omxDvhe{true, "OMX.amlogic.dolby-vision.dvhe.decoder", false};
  ConfigurePlan p = planConfigure(omxDvhe, makeReq(kMimeDolbyVision, kDvheDtb));
  CHECK(!p.swapCodec);
  CHECK(p.swapTarget.empty());
  CHECK(!p.rewriteMime);
  CHECK(p.rewriteProfile);
  CHECK(p.targetProfile == kDvheSt);
  CHECK(p.activateP7Fel);

  CodecIdentity c2Dvhe{true, "c2.amlogic.dolby-vision.dvhe.decoder", false};
  ConfigurePlan p2 = planConfigure(c2Dvhe, makeReq(kMimeDolbyVision, kDvheDtb));
  CHECK(!p2.swapCodec);
  CHECK(p2.rewriteProfile && p2.targetProfile == kDvheSt);
  CHECK(p2.activateP7Fel);
}

static void testNonDvheAmlogicDvSwaps() {
  const char* nonDvhe[] = {
      "OMX.amlogic.dolby-vision.dav1.decoder",
      "OMX.amlogic.dolby-vision.dvav.decoder",
      "c2.amlogic.dolby-vision.dav1.decoder",
      "c2.amlogic.dolby-vision.dvav.decoder",
  };
  for (const char* name : nonDvhe) {
    CodecIdentity id{true, name, false};
    const DecoderFamily* fam = findDecoderFamily(name);
    CHECK(fam != nullptr);

    ConfigurePlan p7 = planConfigure(id, makeReq(kMimeDolbyVision, kDvheDtb));
    CHECK(p7.swapCodec);
    CHECK(p7.swapTarget == fam->dvheDecoder);
    CHECK(!p7.rewriteMime);
    CHECK(p7.rewriteProfile);
    CHECK(p7.targetProfile == kDvheSt);
    CHECK(p7.activateP7Fel);

    ConfigurePlan p8 = planConfigure(id, makeReq(kMimeDolbyVision, kDvheSt));
    CHECK(p8.swapCodec);
    CHECK(p8.swapTarget == fam->dvheDecoder);
    CHECK(!p8.rewriteMime);
    CHECK(!p8.rewriteProfile);
    CHECK(!p8.activateP7Fel);
  }
}

static void testHevcFallbackSwaps() {
  const char* hevcs[] = {
      "OMX.amlogic.hevc.decoder.awesome",
      "OMX.amlogic.hevc.decoder.awesome2",
      "c2.amlogic.hevc.decoder",
  };
  for (const char* name : hevcs) {
    CodecIdentity id{true, name, false};
    const DecoderFamily* fam = findDecoderFamily(name);
    CHECK(fam != nullptr);

    ConfigurePlan p8 = planConfigure(id, makeReq(kMimeHevc, kDvheSt));
    CHECK(p8.swapCodec);
    CHECK(p8.swapTarget == fam->dvheDecoder);
    CHECK(p8.rewriteMime);
    CHECK(p8.targetMime == kMimeDolbyVision);
    CHECK(!p8.rewriteProfile);
    CHECK(!p8.activateP7Fel);

    ConfigurePlan p7 = planConfigure(id, makeReq(kMimeHevc, kDvheDtb));
    CHECK(p7.swapCodec);
    CHECK(p7.swapTarget == fam->dvheDecoder);
    CHECK(p7.rewriteMime);
    CHECK(p7.targetMime == kMimeDolbyVision);
    CHECK(p7.rewriteProfile);
    CHECK(p7.targetProfile == kDvheSt);
    CHECK(p7.activateP7Fel);
  }
}

static void testMainStillNonCollision() {
  CodecIdentity omxHevc{true, "OMX.amlogic.hevc.decoder.awesome", false};
  ConfigurePlan p = planConfigure(omxHevc, makeReq(kMimeHevc, 0x04));
  CHECK(!p.swapCodec);
  CHECK(!p.rewriteMime);
  CHECK(!p.rewriteProfile);
  CHECK(!p.activateP7Fel);

  CodecIdentity c2Hevc{true, "c2.amlogic.hevc.decoder", false};
  ConfigurePlan p2 = planConfigure(c2Hevc, makeReq(kMimeHevc, 0x04));
  CHECK(!p2.swapCodec);
  CHECK(!p2.rewriteMime);
  CHECK(!p2.activateP7Fel);
}

static void testSecureExclusion() {
  const char* secureDv[] = {
      "OMX.amlogic.dolby-vision.dvhe.decoder.secure",
      "OMX.amlogic.dolby-vision.dav1.decoder.secure",
      "c2.amlogic.dolby-vision.dvhe.decoder.secure",
      "c2.amlogic.dolby-vision.dav1.decoder.secure",
  };
  for (const char* name : secureDv) {
    CodecIdentity secDv{true, name, false};
    for (int prof : {kDvheDtb, kDvheSt}) {
      ConfigurePlan p = planConfigure(secDv, makeReq(kMimeDolbyVision, prof));
      CHECK(!p.swapCodec && !p.rewriteProfile && !p.activateP7Fel);
    }
  }

  CodecIdentity secHevc{true, "OMX.amlogic.hevc.decoder.awesome.secure", false};
  ConfigurePlan p2 = planConfigure(secHevc, makeReq(kMimeHevc, kDvheSt));
  CHECK(!p2.swapCodec && !p2.rewriteMime && !p2.rewriteProfile && !p2.activateP7Fel);
}

static void testNameIsTypeExclusion() {
  const char* byTypeDvNames[] = {
      "video/dolby-vision",
      "OMX.amlogic.dolby-vision.dav1.decoder",
      "OMX.amlogic.dolby-vision.dvhe.decoder",
  };
  for (const char* name : byTypeDvNames) {
    CodecIdentity byTypeDv{true, name, true};
    for (int prof : {kDvheDtb, kDvheSt}) {
      ConfigurePlan p = planConfigure(byTypeDv, makeReq(kMimeDolbyVision, prof));
      CHECK(!p.swapCodec && !p.rewriteProfile && !p.activateP7Fel);
    }
  }

  CodecIdentity byTypeHevc{true, "OMX.amlogic.hevc.decoder.awesome", true};
  ConfigurePlan p2 = planConfigure(byTypeHevc, makeReq(kMimeHevc, kDvheDtb));
  CHECK(!p2.swapCodec && !p2.rewriteMime && !p2.rewriteProfile && !p2.activateP7Fel);
}

static void testUnknownAndNonAmlogicExclusion() {
  const CodecIdentity nonAmlogic[] = {
      {false, "", false},
      {false, "OMX.amlogic.dolby-vision.dvhe.decoder", false},
      {true, "OMX.google.hevc.decoder", false},
      {true, "OMX.dolby.dv", false},
  };
  for (const auto& id : nonAmlogic) {
    ConfigurePlan pDv = planConfigure(id, makeReq(kMimeDolbyVision, kDvheDtb));
    CHECK(!pDv.swapCodec && !pDv.rewriteMime && !pDv.rewriteProfile && !pDv.activateP7Fel);

    ConfigurePlan pHevc = planConfigure(id, makeReq(kMimeHevc, kDvheDtb));
    CHECK(!pHevc.swapCodec && !pHevc.rewriteMime && !pHevc.rewriteProfile && !pHevc.activateP7Fel);
  }
}

static void testFinalizeSwapResultRollback() {
  CodecIdentity omxHevc{true, "OMX.amlogic.hevc.decoder.awesome", false};
  ConfigurePlan p7Hevc = planConfigure(omxHevc, makeReq(kMimeHevc, kDvheDtb));
  CHECK(p7Hevc.swapCodec && p7Hevc.rewriteMime && p7Hevc.rewriteProfile && p7Hevc.activateP7Fel);

  ConfigurePlan ok = finalizeSwapResult(p7Hevc, true);
  CHECK(ok.swapCodec);
  CHECK(ok.rewriteMime && ok.targetMime == kMimeDolbyVision);
  CHECK(ok.rewriteProfile && ok.targetProfile == kDvheSt);
  CHECK(ok.activateP7Fel);

  ConfigurePlan failed = finalizeSwapResult(p7Hevc, false);
  CHECK(!failed.swapCodec);
  CHECK(failed.swapTarget.empty());
  CHECK(!failed.rewriteMime);
  CHECK(failed.targetMime.empty());
  CHECK(!failed.rewriteProfile);
  CHECK(failed.targetProfile == -1);
  CHECK(!failed.activateP7Fel);

  CodecIdentity dav1{true, "OMX.amlogic.dolby-vision.dav1.decoder", false};
  ConfigurePlan p7Dav1 = planConfigure(dav1, makeReq(kMimeDolbyVision, kDvheDtb));
  ConfigurePlan failedDav1 = finalizeSwapResult(p7Dav1, false);
  CHECK(!failedDav1.swapCodec);
  CHECK(!failedDav1.rewriteProfile);
  CHECK(!failedDav1.activateP7Fel);
}

static void testPreconditionGuards() {
  const struct {
    CodecIdentity id;
    std::string_view mime;
  } cases[] = {
      {{true, "OMX.amlogic.hevc.decoder.awesome", false}, kMimeHevc},
      {{true, "OMX.amlogic.dolby-vision.dav1.decoder", false}, kMimeDolbyVision},
      {{true, "OMX.amlogic.dolby-vision.dvhe.decoder", false}, kMimeDolbyVision},
  };

  for (const auto& c : cases) {
    ConfigureRequest req = makeReq(c.mime, kDvheDtb);

    auto noSurface = req;
    noSurface.hasSurface = false;
    ConfigurePlan p1 = planConfigure(c.id, noSurface);
    CHECK(!p1.swapCodec && !p1.rewriteProfile && !p1.activateP7Fel);

    auto hasCrypto = req;
    hasCrypto.hasCrypto = true;
    ConfigurePlan p2 = planConfigure(c.id, hasCrypto);
    CHECK(!p2.swapCodec && !p2.rewriteProfile && !p2.activateP7Fel);

    auto isEncoder = req;
    isEncoder.encoder = true;
    ConfigurePlan p3 = planConfigure(c.id, isEncoder);
    CHECK(!p3.swapCodec && !p3.rewriteProfile && !p3.activateP7Fel);

    auto notReady = req;
    notReady.felReady = false;
    ConfigurePlan p4 = planConfigure(c.id, notReady);
    CHECK(!p4.swapCodec && !p4.rewriteProfile && !p4.activateP7Fel);
  }
}

int main() {
  testFamilyClassification();
  testDirectDvheP7();
  testNonDvheAmlogicDvSwaps();
  testHevcFallbackSwaps();
  testMainStillNonCollision();
  testSecureExclusion();
  testNameIsTypeExclusion();
  testUnknownAndNonAmlogicExclusion();
  testFinalizeSwapResultRollback();
  testPreconditionGuards();
  std::printf("codec_policy_test: all assertions passed\n");
  return 0;
}

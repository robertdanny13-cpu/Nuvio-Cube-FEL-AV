// Host test for eos_filter::strip.
#include "../jni/eos_filter.hpp"
#include <cstdio>
#include <vector>

static int fails = 0;
static void check(const char* name, std::vector<uint8_t> in, const std::vector<uint8_t>& want) {
  size_t n = eos_filter::strip(in.data(), in.size());
  in.resize(n);
  if (in != want) {
    fails++;
    std::printf("FAIL %s: got", name);
    for (uint8_t b : in) std::printf(" %02x", b);
    std::printf("\n");
  } else {
    std::printf("ok   %s\n", name);
  }
}

int main() {
  // NAL header byte: type << 1. VPS=32 (0x40), slice=1 (0x02), EOS=36 (0x48), EOB=37 (0x4a), UNSPEC63 (0x7e).
  std::vector<uint8_t> slice = {0, 0, 0, 1, 0x02, 0x01, 0xAA, 0xBB};
  std::vector<uint8_t> eos = {0, 0, 0, 1, 0x48, 0x01};
  std::vector<uint8_t> eob = {0, 0, 1, 0x4a, 0x01};
  std::vector<uint8_t> elSlice = {0, 0, 0, 1, 0x7e, 0x01, 0x02, 0x01, 0xCC};
  std::vector<uint8_t> elEos = {0, 0, 0, 1, 0x7e, 0x01, 0x48, 0x01};
  auto cat = [](std::initializer_list<std::vector<uint8_t>> parts) {
    std::vector<uint8_t> v;
    for (auto& p : parts) v.insert(v.end(), p.begin(), p.end());
    return v;
  };
  check("no eos unchanged", cat({slice, elSlice}), cat({slice, elSlice}));
  check("trailing eos removed", cat({slice, elSlice, eos}), cat({slice, elSlice}));
  check("eos in middle", cat({slice, eos, elSlice}), cat({slice, elSlice}));
  check("eob 3-byte start", cat({slice, eob}), slice);
  check("el eos removed", cat({slice, elSlice, elEos}), cat({slice, elSlice}));
  check("only eos kept", eos, eos);
  check("not annex-b", {1, 2, 3, 4}, {1, 2, 3, 4});
  std::vector<uint8_t> zeroTail = {0, 0, 0, 1, 0x02, 0x01, 0x00};  // payload ending in 00 (cabac_zero_word)
  check("payload trailing zero kept at end", cat({zeroTail}), zeroTail);
  check("eos then slice with leading zero", cat({eos, slice}), slice);
  return fails ? 1 : 0;
}

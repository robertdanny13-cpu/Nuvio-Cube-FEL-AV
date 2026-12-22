// eos_filter.hpp: removes HEVC end-of-sequence / end-of-bitstream NAL units from an Annex-B access unit.
//
// Seamless-branching Blu-ray remuxes (for example Avatar 2009, Profile 7 FEL) carry an end-of-sequence NAL
// (type 36) at each clip join. The Amlogic HEVC decoder flushes its output there ("get NAL_UNIT_EOS, flush
// output"), the Dolby Vision metadata pairing loses step ("dvfel: unpaired metadata") and the TV drops out of
// Dolby Vision for about two seconds. Kodi/CoreELEC never feed these joins as a stream end either.
//
// Removed: NAL types 36 (EOS) and 37 (EOB) in the base layer, and Dolby Vision enhancement-layer NALs
// (type 63, the EL NAL is wrapped as its payload) whose wrapped NAL is type 36 or 37.
// Same rule as the Nuvio Arc FEL build (dvfelplay Filter + stripEl with drop-EOS).
//
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace eos_filter {

// Position of the next 3-byte start code 00 00 01 at or after from, or size.
inline size_t nextStartCode(const uint8_t* d, size_t size, size_t from) {
  for (size_t i = from; i + 3 <= size; i++) {
    if (d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 1)
      return i;
  }
  return size;
}

inline bool isEndNal(const uint8_t* nal, size_t len) {
  if (len < 2)
    return false;
  int type = (nal[0] >> 1) & 0x3F;
  if (type == 36 || type == 37)
    return true;
  if (type == 63 && len >= 4) {
    int inner = (nal[2] >> 1) & 0x3F;
    return inner == 36 || inner == 37;
  }
  return false;
}

// Compacts the access unit in place and returns its new size. A unit runs from the end of the previous NAL
// (so the extra zero of a 4-byte start code goes with the NAL after it) to the end of its own NAL, trailing
// zero bytes before the next start code excluded. Returns size unchanged when nothing was removed, when the
// data has no start code, or when removing would leave nothing.
inline size_t strip(uint8_t* d, size_t size) {
  size_t sc = nextStartCode(d, size, 0);
  if (sc == size)
    return size;
  size_t unitStart = 0;
  size_t out = 0;
  bool removed = false;
  while (sc < size) {
    size_t payload = sc + 3;
    size_t next = nextStartCode(d, size, payload);
    size_t end = next;
    if (next < size) {
      while (end > payload && d[end - 1] == 0)
        end--;
    }
    if (isEndNal(d + payload, end - payload)) {
      removed = true;
    } else {
      size_t len = end - unitStart;
      if (out != unitStart)
        memmove(d + out, d + unitStart, len);
      out += len;
    }
    unitStart = end;
    sc = next;
  }
  if (!removed || out == 0)
    return size;
  return out;
}

}  // namespace eos_filter

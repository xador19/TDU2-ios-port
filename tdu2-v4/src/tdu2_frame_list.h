// tdu2 - native renderer v2: frame lists (docs/NATIVE_RENDERER_V2.md, phase 1). The format and the
// hand-off to the GPU plugin live in ShiftGlue (rex/system/native_frames.h); this is the
// recorder's builder.
#pragma once

#include <cstdint>
#include <initializer_list>
#include <vector>

#include <rex/system/native_frames.h>

namespace tdu2::frame_list {

using namespace rex::system::native_frames;

struct FrameList {
  uint64_t frame = 0;
  std::vector<uint32_t> words;
  void Clear(uint64_t new_frame) {
    frame = new_frame;
    words.clear();
  }
  void Put(Command command, std::initializer_list<uint32_t> payload) {
    words.push_back(Header(command, uint32_t(payload.size())));
    words.insert(words.end(), payload.begin(), payload.end());
  }
};

}  // namespace tdu2::frame_list

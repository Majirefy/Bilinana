#pragma once
#include <cstdint>
#include <string>
#include <vector>
struct SDL_Rect;
struct SDL_Texture;
namespace fq { class Canvas; }

namespace duo {

// Raw RGBA8 layer used by the experimental GLES compositor. Phase 1 only
// captures these from the existing software caches; Phase 2 uploads them.
struct GlesLayer {
  int w = 0;
  int h = 0;
  std::vector<uint8_t> rgba;
  std::string name;
  uint64_t version = 0;
  bool valid() const { return w > 0 && h > 0 && rgba.size() == static_cast<size_t>(w) * h * 4; }
};

bool readTextureLayer(fq::Canvas& c, SDL_Texture* tex, int w, int h, GlesLayer& out);
bool readCanvasLayer(fq::Canvas& c, const SDL_Rect& r, GlesLayer& out);
bool writeLayerPPM(const GlesLayer& layer, const std::string& path);

}  // namespace duo

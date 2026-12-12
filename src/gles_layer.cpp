#include "gles_layer.h"

#include <SDL.h>
#include <cstdio>
#include <cstring>

#include "ui.h"

namespace duo {

bool readTextureLayer(fq::Canvas& c, SDL_Texture* tex, int w, int h, GlesLayer& out) {
  if (!tex || w <= 0 || h <= 0) return false;
  // 护栏：GL_MAX_TEXTURE_SIZE 在 Mali-G52 上是 4096，一张超限的层既传不上 GL
  // 又要在 RAM 里放两份（rgba + tmp），旧版整列列表就是在这里把内存撑爆的。
  // 超限就退回软件路径，比 OOM 闪退好。
  constexpr int kMaxSide = 4096;
  constexpr size_t kMaxBytes = size_t(24) << 20;
  if (w > kMaxSide || h > kMaxSide || static_cast<size_t>(w) * static_cast<size_t>(h) * 4 > kMaxBytes) {
    out.w = 0;
    out.h = 0;
    out.rgba.clear();
    return false;
  }
  out.w = w;
  out.h = h;
  out.rgba.assign(static_cast<size_t>(w) * h * 4, 0);
  std::vector<uint8_t> tmp(static_cast<size_t>(w) * h * 4, 0);
  SDL_Texture* prev = SDL_GetRenderTarget(c.renderer());
  bool ok = SDL_SetRenderTarget(c.renderer(), tex) == 0;
  if (ok) {
    ok = SDL_RenderReadPixels(c.renderer(), nullptr, SDL_PIXELFORMAT_RGBA8888,
                              tmp.data(), w * 4) == 0;
  }
  SDL_SetRenderTarget(c.renderer(), prev);
  if (!ok) { out.rgba.clear(); return false; }
  ++out.version;
  // SDL's packed RGBA8888 is 0xRRGGBBAA; on little-endian the bytes come back
  // as A,B,G,R. Normalize to byte-order RGBA for GL upload.
  for (size_t i = 0; i < tmp.size(); i += 4) {
    out.rgba[i + 0] = tmp[i + 3];
    out.rgba[i + 1] = tmp[i + 2];
    out.rgba[i + 2] = tmp[i + 1];
    out.rgba[i + 3] = tmp[i + 0];
  }
  return true;
}

bool readCanvasLayer(fq::Canvas& c, const SDL_Rect& r, GlesLayer& out) {
  if (r.w <= 0 || r.h <= 0) return false;
  out.w = r.w;
  out.h = r.h;
  out.rgba.assign(static_cast<size_t>(r.w) * r.h * 4, 0);
  std::vector<uint8_t> tmp(static_cast<size_t>(r.w) * r.h * 4, 0);
  bool ok = SDL_RenderReadPixels(c.renderer(), &r, SDL_PIXELFORMAT_RGBA8888,
                                 tmp.data(), r.w * 4) == 0;
  if (!ok) { out.rgba.clear(); return false; }
  ++out.version;
  for (size_t i = 0; i < tmp.size(); i += 4) {
    out.rgba[i + 0] = tmp[i + 3];
    out.rgba[i + 1] = tmp[i + 2];
    out.rgba[i + 2] = tmp[i + 1];
    out.rgba[i + 3] = tmp[i + 0];
  }
  return true;
}

bool writeLayerPPM(const GlesLayer& layer, const std::string& path) {
  if (!layer.valid()) return false;
  FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) return false;
  std::fprintf(f, "P6\n%d %d\n255\n", layer.w, layer.h);
  for (size_t i = 0; i < layer.rgba.size(); i += 4) {
    unsigned char rgb[3] = {layer.rgba[i], layer.rgba[i + 1], layer.rgba[i + 2]};
    std::fwrite(rgb, 1, 3, f);
  }
  std::fclose(f);
  return true;
}

}  // namespace duo

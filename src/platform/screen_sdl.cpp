#include "platform/screen_sdl.h"

#include <algorithm>

namespace sarac {

SdlScreen::SdlScreen(SDL_Renderer* ren, SDL_Window* win, screen::Size size, bool blur)
    : ren_(ren), win_(win), size_(size), blur_(blur), argb_(size_t(640) * 480),
      small_(size_t(screen::kBlurW) * screen::kBlurH) {
  uiTex_ = SDL_CreateTexture(ren_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, 640, 480);
  fbTex_ = SDL_CreateTexture(ren_, SDL_PIXELFORMAT_RGB565, SDL_TEXTUREACCESS_STREAMING, 640, 480);
  if (uiTex_) SDL_SetTextureBlendMode(uiTex_, SDL_BLENDMODE_BLEND);
  for (SDL_Texture* t : {uiTex_, fbTex_})  // the 640x480 picture sharp, as without other sizes
    if (t) SDL_SetTextureScaleMode(t, SDL_SCALEMODE_NEAREST);
  if (blur_) {
    blurTex_ = SDL_CreateTexture(ren_, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, screen::kBlurW, screen::kBlurH);
    if (blurTex_) SDL_SetTextureScaleMode(blurTex_, SDL_SCALEMODE_LINEAR);
  }
}

SdlScreen::~SdlScreen() {
  for (SDL_Texture* t : {sceneTex_, uiTex_, fbTex_, blurTex_})
    if (t) SDL_DestroyTexture(t);
}

void SdlScreen::sceneSize(int& W, int& H) const {
  W = size_.w;
  H = size_.h;
  if (size_.window && win_) {
    SDL_GetWindowSize(win_, &W, &H);
    W = std::max(320, W);
    H = std::max(240, H);
  }
}

void SdlScreen::rects(screen::Rect& scene, screen::Rect& ui) const {
  int ow = 0, oh = 0;
  SDL_GetCurrentRenderOutputSize(ren_, &ow, &oh);
  int W = 0, H = 0;
  sceneSize(W, H);
  scene = screen::fit(ow, oh, W, H);
  ui = screen::uiRect(scene);
}

void SdlScreen::present(const std::vector<uint16_t>& fb, const uint16_t* scene, int W, int H,
                        const std::vector<uint16_t>& base) {
  screen::Rect sr, ur;
  rects(sr, ur);
  const SDL_FRect sf{float(sr.x), float(sr.y), float(sr.w), float(sr.h)}, uf{float(ur.x), float(ur.y), float(ur.w), float(ur.h)};
  SDL_SetRenderDrawColor(ren_, 0, 0, 0, 255);
  SDL_RenderClear(ren_);
  int ow = 0, oh = 0;
  SDL_GetCurrentRenderOutputSize(ren_, &ow, &oh);
  const screen::Rect& covers = scene ? sr : ur;
  if (blurTex_ && (covers.w < ow || covers.h < oh)) {  // A317: sides to fill
    screen::blurred(fb.data(), small_.data());
    SDL_UpdateTexture(blurTex_, nullptr, small_.data(), screen::kBlurW * 4);
    const screen::FRect b = screen::blurSource({0, 0, ow, oh});
    const SDL_FRect src{b.x, b.y, b.w, b.h};
    SDL_RenderTexture(ren_, blurTex_, &src, nullptr);
  }
  if (scene) {
    if (!sceneTex_ || texW_ != W || texH_ != H) {
      if (sceneTex_) SDL_DestroyTexture(sceneTex_);
      sceneTex_ = SDL_CreateTexture(ren_, SDL_PIXELFORMAT_RGB565, SDL_TEXTUREACCESS_STREAMING, W, H);
      texW_ = W;
      texH_ = H;
    }
    if (sceneTex_) {
      SDL_UpdateTexture(sceneTex_, nullptr, scene, W * 2);
      SDL_RenderTexture(ren_, sceneTex_, nullptr, &sf);
    }
    screen::overlay(fb.data(), base.data(), argb_.data());
    if (uiTex_) {
      SDL_UpdateTexture(uiTex_, nullptr, argb_.data(), 640 * 4);
      SDL_RenderTexture(ren_, uiTex_, nullptr, &uf);
    }
  } else if (fbTex_) {
    SDL_UpdateTexture(fbTex_, nullptr, fb.data(), 640 * 2);
    SDL_RenderTexture(ren_, fbTex_, nullptr, &uf);
  }
  SDL_RenderPresent(ren_);
}

bool SdlScreen::toUi(float wx, float wy, int& lx, int& ly) const {
  float x = 0, y = 0;
  if (!SDL_RenderCoordinatesFromWindow(ren_, wx, wy, &x, &y)) return false;
  screen::Rect sr, ur;
  rects(sr, ur);
  return screen::toUi(ur, x, y, lx, ly);
}

bool SdlScreen::toWindow(int lx, int ly, float& wx, float& wy) const {
  screen::Rect sr, ur;
  rects(sr, ur);
  float x = 0, y = 0;
  screen::fromUi(ur, lx, ly, x, y);
  return SDL_RenderCoordinatesToWindow(ren_, x, y, &wx, &wy);
}

}  // namespace sarac

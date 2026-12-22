// The screen in other sizes than 640x480 (I9, A314; render/compose.h): the scene's texture, the 640x480 picture on
// top in the 4:3 middle, the mouse in 640x480
#pragma once

#include <SDL3/SDL.h>

#include <cstdint>
#include <vector>

#include "render/compose.h"

namespace sarac {

class SdlScreen {
 public:
  // blur: the sides beside the 4:3 picture blurred (A317), else black
  SdlScreen(SDL_Renderer* ren, SDL_Window* win, screen::Size size, bool blur);
  ~SdlScreen();
  SdlScreen(const SdlScreen&) = delete;
  SdlScreen& operator=(const SdlScreen&) = delete;

  // the scene's size for this frame (the window's in points with Resolution = window)
  void sceneSize(int& W, int& H) const;
  // the frame: the scene W x H (null: none this frame) with the changed pixels of fb (against base) on top; without a
  // scene fb alone in the 4:3 middle
  void present(const std::vector<uint16_t>& fb, const uint16_t* scene, int W, int H, const std::vector<uint16_t>& base);
  // window coordinates -> 640x480; false outside the picture
  bool toUi(float wx, float wy, int& lx, int& ly) const;
  // 640x480 -> window coordinates (mouse warp)
  bool toWindow(int lx, int ly, float& wx, float& wy) const;

 private:
  void rects(screen::Rect& scene, screen::Rect& ui) const;
  SDL_Renderer* ren_;
  SDL_Window* win_;
  screen::Size size_;
  bool blur_;
  std::vector<uint32_t> argb_;
  std::vector<uint32_t> small_;
  SDL_Texture* sceneTex_ = nullptr;
  SDL_Texture* uiTex_ = nullptr;   // ARGB8888 with alpha
  SDL_Texture* fbTex_ = nullptr;   // RGB565, frames without scene
  SDL_Texture* blurTex_ = nullptr; // XRGB8888 kBlurW x kBlurH, scaled smoothly (A317)
  int texW_ = 0, texH_ = 0;
};

}  // namespace sarac

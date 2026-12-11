#pragma once
#include <SDL3/SDL_video.h>

#include "gpu.h"

namespace stars::renderer {
// Claims an existing SDL window. The platform owns window/device lifetimes;
// destroy this object before either. All methods run on the SDL video thread.
class Window {
 public:
  Window(SDL_GPUDevice* device, SDL_Window* window);
  ~Window();
  Window(const Window&) = delete;
  Window& operator=(const Window&) = delete;
  Gpu& gpu() { return gpu_; }
  // When an external timer paces drawing, prefer mailbox/immediate over a
  // second VSync wait in the native drawable acquisition path.
  void useTimerPacing();
  // false means the window is minimized/not drawable. Commands use physical
  // framebuffer pixels; caller rebuilds projection/layout after a resize.
  bool draw(const CmdBuffer& buffer);
  bool draw(const ZCmdBuffer& buffer);
  // Skip a frame when SDL reports too many frames in flight.
  // No pending command buffer or geometry is retained on a skipped frame.
  bool tryDraw(const CmdBuffer& buffer);
  bool tryDraw(const CmdBuffer& radar, const CmdBuffer& chrome);
  void setColorLut(const ColorLut& lut) {
    gpu_.setColorLut(lut, SDL_GetGPUSwapchainTextureFormat(device_, window_));
  }
  PointVertex pixels() const;
  PointVertex pixelScale(int width, int height) const;
  const Stats& stats() const { return stats_; }

 private:
  template <class Buffer>
  bool present(const Buffer& buffer, bool wait,
               const CmdBuffer* chrome = nullptr);
  SDL_GPUDevice* device_;
  SDL_Window* window_;
  Gpu gpu_;
  Stats stats_;
};
}  // namespace stars::renderer

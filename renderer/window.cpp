#include "window.h"

#include <SDL3/SDL_error.h>

#include <stdexcept>
#include <string>

namespace stars::renderer {
namespace {
void check(bool success, const char* action) {
  if (!success)
    throw std::runtime_error(std::string(action) + ": " + SDL_GetError());
}
}  // namespace
Window::Window(SDL_GPUDevice* device, SDL_Window* window)
    : device_(device), window_(window), gpu_(device) {
  if (!window_) throw std::invalid_argument("null SDL window");
  check(SDL_ClaimWindowForGPUDevice(device_, window_), "claim SDL window");
}
Window::~Window() { SDL_ReleaseWindowFromGPUDevice(device_, window_); }
void Window::useTimerPacing() {
  for (const auto mode :
       {SDL_GPU_PRESENTMODE_MAILBOX, SDL_GPU_PRESENTMODE_IMMEDIATE}) {
    if (SDL_WindowSupportsGPUPresentMode(device_, window_, mode)) {
      check(SDL_SetGPUSwapchainParameters(
                device_, window_, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, mode),
            "set timer-paced presentation");
      return;
    }
  }
}
PointVertex Window::pixels() const {
  int w{}, h{};
  check(SDL_GetWindowSizeInPixels(window_, &w, &h), "query framebuffer size");
  return {float(w), float(h)};
}
PointVertex Window::pixelScale(int width, int height) const {
  int w, h;
  check(SDL_GetWindowSize(window_, &w, &h) && w > 0 && h > 0,
        "query logical window dimensions");
  return {float(width) / w, float(height) / h};
}
template <class Buffer>
bool Window::present(const Buffer& buffer, bool wait, const CmdBuffer* chrome) {
  stats_ = {};
  auto* commands = SDL_AcquireGPUCommandBuffer(device_);
  check(commands, "acquire presentation commands");
  SDL_GPUTexture* swapchain = nullptr;
  Uint32 width{}, height{};
  const bool acquired =
      wait ? SDL_WaitAndAcquireGPUSwapchainTexture(commands, window_,
                                                   &swapchain, &width, &height)
           : SDL_AcquireGPUSwapchainTexture(commands, window_, &swapchain,
                                            &width, &height);
  if (!acquired) {
    SDL_CancelGPUCommandBuffer(commands);
    check(false, "acquire swapchain");
  }
  if (!swapchain) {
    SDL_CancelGPUCommandBuffer(commands);
    return false;
  }
  // SDL disallows cancelling a command buffer after acquiring a swapchain
  // image. Submit on error as well so that image is released for presentation.
  try {
    auto frame = gpu_.prepare(buffer, int(width), int(height));
    auto format = SDL_GetGPUSwapchainTextureFormat(device_, window_);
    if (chrome && gpu_.colorManaged())
      gpu_.encodeColor(commands, swapchain, width, height, frame,
                       pixelScale(width, height));
    else
      gpu_.encode(commands, swapchain, format, width, height, frame);
    stats_ = frame.stats;
    if (chrome) {
      auto overlay = gpu_.prepare(*chrome, width, height);
      gpu_.encode(commands, swapchain, format, width, height, overlay);
      stats_ += overlay.stats;
      if (gpu_.colorManaged()) ++stats_.gpuDrawCalls;
    }
  } catch (...) {
    SDL_SubmitGPUCommandBuffer(commands);
    throw;
  }
  check(SDL_SubmitGPUCommandBuffer(commands), "submit presentation");
  return true;
}
bool Window::draw(const CmdBuffer& buffer) { return present(buffer, true); }
bool Window::draw(const ZCmdBuffer& buffer) { return present(buffer, true); }
bool Window::tryDraw(const CmdBuffer& buffer) { return present(buffer, false); }
bool Window::tryDraw(const CmdBuffer& radar, const CmdBuffer& chrome) {
  return present(radar, false, &chrome);
}
}  // namespace stars::renderer

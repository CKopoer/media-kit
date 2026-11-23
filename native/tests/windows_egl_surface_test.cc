// Copyright (c) 2026 BiliSail contributors. MIT license; see LICENSE.
// Fake EGL follows eglBindTexImage's write prohibition. Compile the actual
// production methods, including the first decoded-size resize after mpv init.
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <utility>
#include <iostream>
#include <stdexcept>
#include <unordered_map>

namespace {
void Require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}
using EGLint = int;
using EGLDisplay = int;
using EGLSurface = int;
using EGLContext = int;
using EGLConfig = int;
using GLuint = unsigned;
constexpr int EGL_NO_DISPLAY = 0, EGL_NO_SURFACE = 0, EGL_NO_CONTEXT = 0;
constexpr int EGL_FALSE = 0, EGL_TRUE = 1, EGL_NONE = 2;
constexpr int EGL_WIDTH = 3, EGL_HEIGHT = 4, EGL_TEXTURE_TARGET = 5;
constexpr int EGL_TEXTURE_2D = 6, EGL_TEXTURE_FORMAT = 7, EGL_TEXTURE_RGBA = 8;
constexpr int EGL_D3D_TEXTURE_2D_SHARE_HANDLE_ANGLE = 9;
// Retain the old sampling API for compiling pre-fix production methods too.
[[maybe_unused]] constexpr int EGL_BACK_BUFFER = 10;
[[maybe_unused]] constexpr int GL_TEXTURE_2D = 11, GL_TEXTURE_MIN_FILTER = 12;
[[maybe_unused]] constexpr int GL_TEXTURE_MAG_FILTER = 13, GL_NEAREST = 14;

struct Image {
  bool sampled = false;
  int width = 0, height = 0;
};
enum class Failure { none, texture, resource, handle, pbuffer, bind };
struct State {
  Failure failure = Failure::none;
  int textures = 0, resources = 0;
  std::unordered_map<int, Image> surfaces;
  int next_surface = 1, current_context = 0, current_surface = 0;
  int contexts = 0, gl_calls = 0, invalid_calls = 0, surfaceless_calls = 0;
} state;

int eglMakeCurrent(EGLDisplay display, EGLSurface draw, EGLSurface read,
                   EGLContext context) {
  if (context && state.failure == Failure::bind) return EGL_FALSE;
  if (!display || (context && !draw)) {
    if (!display) ++state.invalid_calls;
    if (context && !draw) ++state.surfaceless_calls;
  }
  Require(draw == read, "different read/draw surfaces");
  state.current_context = context;
  state.current_surface = draw;
  return EGL_TRUE;
}
constexpr EGLint EGL_DRAW = 15, EGL_READ = 16;
int eglGetCurrentContext() { return state.current_context; }
int eglGetCurrentDisplay() { return state.current_context ? 1 : 0; }
int eglGetCurrentSurface(EGLint) { return state.current_surface; }
int eglGetError() { return 0; }

int eglChooseConfig(EGLDisplay, const EGLint*, EGLConfig* config, int, int* count) {
  *config = 1;
  *count = 1;
  return EGL_TRUE;
}
int eglCreateContext(EGLDisplay, EGLConfig, EGLContext, const EGLint*) {
  return ++state.contexts;
}
int eglCreatePbufferFromClientBuffer(EGLDisplay, int, void* handle, EGLConfig,
                                     const EGLint* attributes) {
  if (state.failure == Failure::pbuffer) return EGL_NO_SURFACE;
  Require(handle != nullptr, "missing shared handle");
  Image image;
  for (auto* item = attributes; *item != EGL_NONE; item += 2) {
    if (item[0] == EGL_WIDTH) image.width = item[1];
    if (item[0] == EGL_HEIGHT) image.height = item[1];
  }
  const auto id = state.next_surface++;
  state.surfaces.emplace(id, image);
  return id;
}
void glGenTextures(int, GLuint* texture) {
  ++state.gl_calls;
  *texture = 1;
}
void glBindTexture(int, GLuint) { ++state.gl_calls; }
void glTexParameteri(int, int, int) { ++state.gl_calls; }
int eglBindTexImage(EGLDisplay, EGLSurface surface, int) {
  // EGL ignores this operation without a current context. The old resize
  // path makes the context current, so it silently binds the new draw target.
  if (state.current_context) state.surfaces.at(surface).sampled = true;
  return EGL_TRUE;
}
int eglReleaseTexImage(EGLDisplay, EGLSurface surface, int) {
  state.surfaces.at(surface).sampled = false;
  return EGL_TRUE;
}
int eglDestroySurface(EGLDisplay, EGLSurface surface) {
  Require(state.current_surface != surface, "destroyed a current draw surface");
  state.surfaces.erase(surface);
  return EGL_TRUE;
}
int eglDestroyContext(EGLDisplay, EGLContext context) {
  Require(state.current_context != context, "destroyed a current context");
  --state.contexts;
  return EGL_TRUE;
}
using HANDLE = void*;
constexpr int DXGI_FORMAT_B8G8R8A8_UNORM = 1, D3D11_USAGE_DEFAULT = 0;
constexpr int D3D11_BIND_RENDER_TARGET = 1, D3D11_BIND_SHADER_RESOURCE = 2;
constexpr int D3D11_RESOURCE_MISC_SHARED = 1;
struct D3D11_TEXTURE2D_DESC {
  int Width, Height, Format, MipLevels, ArraySize;
  struct { int Count, Quality; } SampleDesc;
  int Usage, BindFlags, CPUAccessFlags, MiscFlags;
};
struct FakeTexture {
  FakeTexture() { ++state.textures; }
  ~FakeTexture() { --state.textures; }
};
struct IDXGIResource {
  explicit IDXGIResource(FakeTexture* owner) : texture(owner) { ++state.resources; }
  FakeTexture* texture;
  ~IDXGIResource() { --state.resources; }
  int GetSharedHandle(HANDLE* handle) {
    if (state.failure == Failure::handle) return -1;
    *handle = texture;
    return 0;
  }
};
namespace Microsoft::WRL {
template <typename T>
class ComPtr {
 public:
  ComPtr() = default;
  ComPtr(const ComPtr&) = delete;
  ComPtr& operator=(ComPtr&& other) noexcept {
    delete data_;
    data_ = std::exchange(other.data_, nullptr);
    return *this;
  }
  ~ComPtr() { delete data_; }
  T** GetAddressOf() { return &data_; }
  T* operator->() const { return data_; }
  int As(ComPtr<IDXGIResource>* resource) {
    if (state.failure == Failure::resource) return -1;
    *resource->GetAddressOf() = new IDXGIResource(data_);
    return 0;
  }
 private:
  T* data_ = nullptr;
};
}
struct Device {
  int CreateTexture2D(D3D11_TEXTURE2D_DESC*, void*, FakeTexture** output) {
    if (state.failure == Failure::texture) return -1;
    *output = new FakeTexture;
    return 0;
  }
};

class ANGLESurfaceManager {
 public:
  using Texture = Microsoft::WRL::ComPtr<FakeTexture>;
  bool MakeCurrent(bool value);
  bool Draw(std::function<void()> callback);
  void SwapBuffers() {}
  uint64_t draw_revision_ = 0;
  void CleanUp();
  bool SetSize(int32_t width, int32_t height);
  bool CreateEGLContext();
  EGLSurface CreateEGLSurface(int32_t width, int32_t height, HANDLE handle);
  bool CreateD3DTexture(int32_t width, int32_t height, Texture& texture,
                        HANDLE& handle);
  void CheckDraw() {
    Require(MakeCurrent(true), "unable to draw");
    const auto& image = state.surfaces.at(state.current_surface);
    Require(!image.sampled, "draw surface is bound for sampling: video writes are undefined");
    Require(image.width == width_ && image.height == height_, "wrong draw dimensions");
  }
  int32_t width_ = 0, height_ = 0;
  std::mutex mutex_;
  bool has_frame_ = false;
  EGLDisplay display_ = 1;
  EGLSurface surface_ = EGL_NO_SURFACE;
  EGLContext context_ = EGL_NO_CONTEXT;
  EGLConfig config_ = 0;
  Device device_;
  Device* d3d_11_device_ = &device_;
  Texture render_texture_;
  static constexpr int kEGLConfigurationAttributes[] = {EGL_NONE};
  static constexpr int kEGLContextAttributes[] = {EGL_NONE};
};
#define FAIL(message) do { std::cerr << message << std::endl; return false; } while (false)
#define CHECK_HRESULT(message) if (hr < 0) { FAIL(message); }
#include "egl_surface_methods.inc"

void ResizeWithCurrentContext() {
  state = {};
  ANGLESurfaceManager surface;
  Require(surface.CreateEGLContext() && surface.SetSize(1, 1), "initial creation failed");
  // VideoOutput::Initialize leaves this context current after mpv setup.
  surface.CheckDraw();
  for (const auto width : {640, 1280, 320, 1920}) {
    const int previous_width = surface.width_;
    const auto previous_surface = surface.surface_;
    Require(surface.Draw([] {}), "draw before resize failed");
    const auto revision = surface.draw_revision_;
    state.failure = Failure::bind;
    Require(!surface.Draw([] { throw std::runtime_error("drew without a context"); }),
            "draw accepted a failed bind");
    Require(surface.draw_revision_ == revision && surface.has_frame_,
            "failed draw published a frame");
    state.failure = Failure::none;
    surface.CheckDraw();
    for (auto failure : {Failure::texture, Failure::resource, Failure::handle,
                         Failure::pbuffer, Failure::bind}) {
      state.failure = failure;
      Require(!surface.SetSize(width, width * 9 / 16), "unexpected resize success");
      Require(surface.width_ == previous_width && surface.surface_ == previous_surface &&
              surface.has_frame_, "resize failure discarded previous frame or size");
      Require(state.current_surface == previous_surface, "lost current draw target");
      Require(state.textures == 1 && state.resources == 0 && state.surfaces.size() == 1,
              "intermediate allocation leaked");
      state.failure = Failure::none;
      surface.CheckDraw();
    }
    Require(surface.SetSize(width, width * 9 / 16), "same-size retry failed");
    Require(!surface.has_frame_, "new target advertised an undrawn frame");
    surface.CheckDraw();
    Require(state.contexts == 1, "resize replaced the mpv GL context");
    Require(state.surfaces.size() == 1, "resize leaked a surface");
  }
  surface.CleanUp();
  Require(state.contexts == 0 && state.surfaces.empty(), "cleanup leaked EGL resources");
  Require(state.gl_calls == 0, "producer creation modified GL texture state");
  Require(state.surfaceless_calls == 0, "resize requires a surfaceless context");
}

void CreateWhileAnotherContextIsCurrent() {
  state = {};
  state.current_context = 99;
  ANGLESurfaceManager surface;
  state.current_surface = 98;
  Require(surface.CreateEGLContext() && surface.SetSize(1, 1), "surface creation failed");
  Require(state.current_context == 99 && state.current_surface == 98,
          "creation replaced a different current context");
  Require(state.gl_calls == 0, "surface creation changed another player's texture state");
  surface.CheckDraw();
  surface.CleanUp();
}

void EmptyCleanup() {
  state = {};
  ANGLESurfaceManager surface;
  surface.display_ = EGL_NO_DISPLAY;
  surface.CleanUp();
  Require(state.invalid_calls == 0, "cleanup called EGL with no display");
}
}  // namespace

int main() {
  try {
    ResizeWithCurrentContext();
    Require(state.textures == 0, "final render texture leaked");
    CreateWhileAnotherContextIsCurrent();
    EmptyCleanup();
    std::cout << "PASS: writable producer surface, repeated resize, context isolation, cleanup\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}

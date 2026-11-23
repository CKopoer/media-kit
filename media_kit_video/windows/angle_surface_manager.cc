// This file is a part of media_kit
// (https://github.com/media-kit/media-kit).
//
// Copyright © 2021 & onwards, Hitesh Kumar Saini <saini123hitesh@gmail.com>.
// All rights reserved.
// Use of this source code is governed by MIT license that can be found in the
// LICENSE file.
#include "angle_surface_manager.h"

#include <iostream>

#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3d11.lib")

#define FAIL(message)                                                 \
  std::cout << "media_kit: ANGLESurfaceManager: Failure: " << message \
            << std::endl;                                             \
  return false

#define CHECK_HRESULT(message)            \
  if (FAILED(hr)) {                       \
    FAIL(message << " HRESULT=" << hr);   \
  }

ANGLESurfaceManager::ANGLESurfaceManager(int32_t width, int32_t height) {
  if (!CreateEGLDisplay() || !UseAngleDevice() || !CreateEGLContext() ||
      !SetSize(width, height)) {
    CleanUp();
    throw std::runtime_error("Unable to initialize the ANGLE render target.");
  }
}

ANGLESurfaceManager::~ANGLESurfaceManager() {
  CleanUp();
}

bool ANGLESurfaceManager::SetSize(int32_t width, int32_t height) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (width <= 0 || height <= 0) return false;
  if (width == width_ && height == height_) return true;

  Texture texture;
  HANDLE handle = nullptr;
  if (!CreateD3DTexture(width, height, texture, handle)) return false;
  const auto candidate = CreateEGLSurface(width, height, handle);
  if (candidate == EGL_NO_SURFACE) {
    FAIL("eglCreatePbufferFromClientBuffer: " << eglGetError());
  }

  // Test the replacement while the previous target and its COM owner are live.
  // Another player's context can be current on this shared render thread.
  const auto previous_context = eglGetCurrentContext();
  const auto previous_display = eglGetCurrentDisplay();
  const auto previous_draw = eglGetCurrentSurface(EGL_DRAW);
  const auto previous_read = eglGetCurrentSurface(EGL_READ);
  if (!eglMakeCurrent(display_, candidate, candidate, context_)) {
    const auto error = eglGetError();
    eglDestroySurface(display_, candidate);
    FAIL("eglMakeCurrent (resize): " << error);
  }
  if (previous_context != context_ &&
      !eglMakeCurrent(previous_context ? previous_display : display_,
                      previous_draw, previous_read, previous_context)) {
    const auto error = eglGetError();
    MakeCurrent(false);
    eglDestroySurface(display_, candidate);
    FAIL("eglMakeCurrent (restore): " << error);
  }
  if (surface_ != EGL_NO_SURFACE) eglDestroySurface(display_, surface_);
  surface_ = candidate;
  render_texture_ = std::move(texture);
  width_ = width;
  height_ = height;
  has_frame_ = false;
  return true;
}

#include "angle_gpu_queue.inc"

bool ANGLESurfaceManager::MakeCurrent(bool value) {
  if (!value && eglGetCurrentContext() != context_) return true;
  const auto surface = value ? surface_ : EGL_NO_SURFACE;
  if (!eglMakeCurrent(display_, surface, surface,
                      value ? context_ : EGL_NO_CONTEXT)) {
    FAIL("eglMakeCurrent: " << eglGetError());
  }
  return true;
}

void ANGLESurfaceManager::CleanUp() {
  if (context_ != EGL_NO_CONTEXT) {
    MakeCurrent(false);
    if (surface_ != EGL_NO_SURFACE) eglDestroySurface(display_, surface_);
    eglDestroyContext(display_, context_);
  }
  // Flutter may share the EGL display. Release only our context and surface.
}

bool ANGLESurfaceManager::CreateD3DTexture(int32_t width, int32_t height,
                                           Texture& texture, HANDLE& handle) {
  auto d3d11_texture2D_desc = D3D11_TEXTURE2D_DESC{};
  d3d11_texture2D_desc.Width = width;
  d3d11_texture2D_desc.Height = height;
  d3d11_texture2D_desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
  d3d11_texture2D_desc.MipLevels = 1;
  d3d11_texture2D_desc.ArraySize = 1;
  d3d11_texture2D_desc.SampleDesc.Count = 1;
  d3d11_texture2D_desc.SampleDesc.Quality = 0;
  d3d11_texture2D_desc.Usage = D3D11_USAGE_DEFAULT;
  d3d11_texture2D_desc.BindFlags =
      D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
  d3d11_texture2D_desc.CPUAccessFlags = 0;
  d3d11_texture2D_desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED;

  // Only the private render target is writable. Read() publishes completed,
  // immutable snapshots for Flutter, whose GPU may still sample older frames.
  auto hr = d3d_11_device_->CreateTexture2D(&d3d11_texture2D_desc, nullptr,
                                            texture.GetAddressOf());
  CHECK_HRESULT("ID3D11Device::CreateTexture2D");
  auto resource = Microsoft::WRL::ComPtr<IDXGIResource>{};
  hr = texture.As(&resource);
  CHECK_HRESULT("ID3D11Texture2D::As");
  // Retrieve the shared |HANDLE| for interop.
  hr = resource->GetSharedHandle(&handle);
  CHECK_HRESULT("IDXGIResource::GetSharedHandle");
  return handle != nullptr;
}

bool ANGLESurfaceManager::CreateEGLDisplay() {
  if (display_ == EGL_NO_DISPLAY) {
    auto eglGetPlatformDisplayEXT =
        reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(
            eglGetProcAddress("eglGetPlatformDisplayEXT"));
    if (eglGetPlatformDisplayEXT) {
      display_ = eglGetPlatformDisplayEXT(EGL_PLATFORM_ANGLE_ANGLE,
                                          EGL_DEFAULT_DISPLAY,
                                          kD3D11DisplayAttributes);
      if (eglInitialize(display_, 0, 0) == EGL_FALSE) {
        display_ = eglGetPlatformDisplayEXT(EGL_PLATFORM_ANGLE_ANGLE,
                                            EGL_DEFAULT_DISPLAY,
                                            kD3D11_9_3DisplayAttributes);
        if (eglInitialize(display_, 0, 0) == EGL_FALSE) {
          display_ = eglGetPlatformDisplayEXT(EGL_PLATFORM_ANGLE_ANGLE,
                                              EGL_DEFAULT_DISPLAY,
                                              kD3D9DisplayAttributes);
          if (eglInitialize(display_, 0, 0) == EGL_FALSE) {
            display_ = eglGetPlatformDisplayEXT(EGL_PLATFORM_ANGLE_ANGLE,
                                                EGL_DEFAULT_DISPLAY,
                                                kWrapDisplayAttributes);
            if (eglInitialize(display_, 0, 0) == EGL_FALSE) {
              FAIL("eglGetPlatformDisplayEXT");
            }
          }
        }
      }
    } else {
      FAIL("eglGetProcAddress");
    }
  }
  return true;
}

bool ANGLESurfaceManager::CreateEGLContext() {
  EGLint count = 0;
  if (!eglChooseConfig(display_, kEGLConfigurationAttributes, &config_, 1,
                       &count) || count == 0) {
    FAIL("eglChooseConfig: " << eglGetError());
  }
  context_ = eglCreateContext(display_, config_, EGL_NO_CONTEXT,
                              kEGLContextAttributes);
  if (context_ == EGL_NO_CONTEXT) {
    FAIL("eglCreateContext: " << eglGetError());
  }
  return true;
}

EGLSurface ANGLESurfaceManager::CreateEGLSurface(int32_t width, int32_t height,
                                                HANDLE handle) {
  const EGLint attributes[] = {
      EGL_WIDTH,          width,          EGL_HEIGHT,         height,
      EGL_TEXTURE_TARGET, EGL_TEXTURE_2D, EGL_TEXTURE_FORMAT, EGL_TEXTURE_RGBA,
      EGL_NONE,
  };
  // The pbuffer is mpv's writable framebuffer. Flutter samples a snapshot.
  return eglCreatePbufferFromClientBuffer(
      display_, EGL_D3D_TEXTURE_2D_SHARE_HANDLE_ANGLE, handle, config_,
      attributes);
}

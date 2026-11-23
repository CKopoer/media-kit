// BiliSail GPU delivery for PiliPlus media_kit_video fd8421d. See LICENSE and README.md.
// Draw and copy share ANGLE's D3D11 immediate context whenever available.
namespace {
ID3D11Device *BiliSailAngleDevice(EGLDisplay display) {
  static const auto query_display =
      reinterpret_cast<PFNEGLQUERYDISPLAYATTRIBEXTPROC>(
          eglGetProcAddress("eglQueryDisplayAttribEXT"));
  static const auto query_device =
      reinterpret_cast<PFNEGLQUERYDEVICEATTRIBEXTPROC>(
          eglGetProcAddress("eglQueryDeviceAttribEXT"));
  EGLAttrib device = 0;
  EGLAttrib d3d_device = 0;
  if (display == EGL_NO_DISPLAY || query_display == nullptr ||
      query_device == nullptr ||
      query_display(display, EGL_DEVICE_EXT, &device) != EGL_TRUE ||
      query_device(reinterpret_cast<EGLDeviceEXT>(device),
                   EGL_D3D11_DEVICE_ANGLE, &d3d_device) != EGL_TRUE) {
    return nullptr;
  }
  return reinterpret_cast<ID3D11Device *>(d3d_device);
}

class BiliSailCurrentGlScope {
public:
  explicit BiliSailCurrentGlScope(ANGLESurfaceManager &surface)
      : surface_(surface) {}
  ~BiliSailCurrentGlScope() { surface_.MakeCurrent(false); }
  BiliSailCurrentGlScope(const BiliSailCurrentGlScope &) = delete;
  BiliSailCurrentGlScope &operator=(const BiliSailCurrentGlScope &) = delete;

private:
  ANGLESurfaceManager &surface_;
};
} // namespace

bool ANGLESurfaceManager::UseAngleDevice() {
  auto *device = BiliSailAngleDevice(display_);
  if (device == nullptr)
    return false;
  Microsoft::WRL::ComPtr<ID3D10Multithread> multithread;
  if (FAILED(device->QueryInterface(IID_PPV_ARGS(&multithread))))
    return false;
  multithread->SetMultithreadProtected(TRUE);
  d3d_11_device_ = device;
  Microsoft::WRL::ComPtr<IDXGIDevice> dxgi_device;
  if (SUCCEEDED(d3d_11_device_.As(&dxgi_device))) {
    dxgi_device->SetGPUThreadPriority(5);  // Must be in interval [-7, 7].
  }

  auto level = d3d_11_device_->GetFeatureLevel();
  std::cout << "media_kit: ANGLESurfaceManager: Direct3D Feature Level: "
            << (((unsigned)level) >> 12) << "_"
            << ((((unsigned)level) >> 8) & 0xf) << std::endl;
  return true;
}

bool ANGLESurfaceManager::Draw(std::function<void()> callback) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!MakeCurrent(true)) return false;
  const BiliSailCurrentGlScope current(*this);
  callback();
  SwapBuffers();
  ++draw_revision_;
  has_frame_ = true;
  return true;
}

HANDLE ANGLESurfaceManager::Read() {
  std::lock_guard<std::mutex> lock(mutex_);
  const auto frame = snapshot_.Capture(render_texture_.Get(), draw_revision_);
  return frame ? frame->handle : nullptr;
}

void ANGLESurfaceManager::SwapBuffers() {
  // Rendering and snapshot copies use the same protected D3D11 device queue.
  glFlush();
}

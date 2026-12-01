#include "sender.h"

#include <d3d11.h>
#include <d3d11_1.h>
#include <wrl/client.h>

#include <chrono>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>

#include "SpoutDX.h"

using Microsoft::WRL::ComPtr;

namespace nfb {

namespace {

DXGI_FORMAT toDxgiFormat(PixelFormat fmt) {
  return fmt == PixelFormat::RGBA ? DXGI_FORMAT_R8G8B8A8_UNORM : DXGI_FORMAT_B8G8R8A8_UNORM;
}

void createHeadlessD3D11Device(ComPtr<ID3D11Device>& device, ComPtr<ID3D11DeviceContext>& context) {
  UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
  D3D_FEATURE_LEVEL featureLevels[] = {
      D3D_FEATURE_LEVEL_11_1,
      D3D_FEATURE_LEVEL_11_0,
  };
  D3D_FEATURE_LEVEL achieved = D3D_FEATURE_LEVEL_11_0;

  HRESULT hr = D3D11CreateDevice(
      nullptr,
      D3D_DRIVER_TYPE_HARDWARE,
      nullptr,
      flags,
      featureLevels,
      ARRAYSIZE(featureLevels),
      D3D11_SDK_VERSION,
      &device,
      &achieved,
      &context);

  if (FAILED(hr)) {
    // Fallback to WARP software adapter (e.g. headless CI runners without a GPU)
    hr = D3D11CreateDevice(
        nullptr,
        D3D_DRIVER_TYPE_WARP,
        nullptr,
        flags,
        featureLevels,
        ARRAYSIZE(featureLevels),
        D3D11_SDK_VERSION,
        &device,
        &achieved,
        &context);
  }

  if (FAILED(hr) || !device || !context) {
    throw std::runtime_error("Failed to create DirectX 11 device for Spout");
  }
}

class SpoutVideoSender : public IVideoSender {
 public:
  explicit SpoutVideoSender(const std::string& name) : name_(name) {
    createHeadlessD3D11Device(device_, context_);
    if (!spout_.OpenDirectX11(device_.Get())) {
      throw std::runtime_error("Failed to initialize SpoutDX with DirectX 11 device");
    }
    spout_.SetSenderName(name_.c_str());
  }

  ~SpoutVideoSender() override { destroy(); }

  const char* protocol() const override { return "spout"; }

  void sendBuffer(const BufferFrame& frame) override {
    std::lock_guard<std::mutex> lock(mutex_);
    if (destroyed_) {
      throw std::runtime_error("SpoutVideoSender has been destroyed");
    }

    DXGI_FORMAT dxgiFmt = toDxgiFormat(frame.format);
    ensureUploadTexture(frame.width, frame.height, dxgiFmt);

    context_->UpdateSubresource(
        uploadTex_.Get(),
        0,
        nullptr,
        frame.data,
        frame.stride,
        0);

    if (!spout_.SendTexture(uploadTex_.Get())) {
      throw std::runtime_error("SpoutDX::SendTexture failed");
    }
  }

  void sendGpuHandle(const GpuHandleFrame& frame) override {
    std::lock_guard<std::mutex> lock(mutex_);
    if (destroyed_) {
      throw std::runtime_error("SpoutVideoSender has been destroyed");
    }

    HANDLE sharedHandle = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(frame.handle));
    if (!sharedHandle) {
      throw std::invalid_argument("Invalid null DX11 shared texture HANDLE");
    }

    ComPtr<ID3D11Texture2D> sharedTex;
    ComPtr<ID3D11Device1> device1;
    HRESULT hr = E_FAIL;

    if (SUCCEEDED(device_.As(&device1)) && device1) {
      hr = device1->OpenSharedResource1(sharedHandle, IID_PPV_ARGS(&sharedTex));
    }
    if (FAILED(hr)) {
      hr = device_->OpenSharedResource(sharedHandle, IID_PPV_ARGS(&sharedTex));
    }
    if (FAILED(hr) || !sharedTex) {
      throw std::runtime_error("Failed to open DX11 shared texture HANDLE");
    }

    DXGI_FORMAT dxgiFmt = toDxgiFormat(frame.format);
    if (dxgiFmt != currentFormat_) {
      spout_.SetSenderFormat(dxgiFmt);
      currentFormat_ = dxgiFmt;
    }

    if (!spout_.SendTexture(sharedTex.Get())) {
      throw std::runtime_error("SpoutDX::SendTexture failed for shared GPU handle");
    }
  }

  void destroy() override {
    std::lock_guard<std::mutex> lock(mutex_);
    if (destroyed_) return;
    destroyed_ = true;
    spout_.ReleaseSender();
    spout_.CloseDirectX11();
    uploadTex_.Reset();
    context_.Reset();
    device_.Reset();
  }

 private:
  void ensureUploadTexture(uint32_t width, uint32_t height, DXGI_FORMAT format) {
    if (uploadTex_ && width == width_ && height == height_ && format == currentFormat_) {
      return;
    }

    uploadTex_.Reset();
    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    HRESULT hr = device_->CreateTexture2D(&desc, nullptr, &uploadTex_);
    if (FAILED(hr) || !uploadTex_) {
      throw std::runtime_error("Failed to create D3D11 upload texture");
    }

    if (format != currentFormat_) {
      spout_.SetSenderFormat(format);
    }
    width_ = width;
    height_ = height;
    currentFormat_ = format;
  }

  std::string name_;
  std::mutex mutex_;
  bool destroyed_ = false;
  uint32_t receivedCount_ = 0;
  ComPtr<ID3D11Device> device_;
  ComPtr<ID3D11DeviceContext> context_;
  ComPtr<ID3D11Texture2D> uploadTex_;
  spoutDX spout_;
  uint32_t width_ = 0;
  uint32_t height_ = 0;
  DXGI_FORMAT currentFormat_ = DXGI_FORMAT_UNKNOWN;
};

class SpoutVideoReceiver : public IVideoReceiver {
 public:
  explicit SpoutVideoReceiver(const std::string& senderName) : senderName_(senderName) {
    createHeadlessD3D11Device(device_, context_);
    if (!receiver_.OpenDirectX11(device_.Get())) {
      throw std::runtime_error("Failed to initialize SpoutDX receiver");
    }
    receiver_.SetReceiverName(senderName_.c_str());
  }

  ~SpoutVideoReceiver() override { destroy(); }

  bool receiveFrame(ReceivedFrame& out, uint32_t timeoutMs) override {
    std::lock_guard<std::mutex> lock(mutex_);
    if (destroyed_) return false;

    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
      unsigned int width = receiver_.GetSenderWidth();
      unsigned int height = receiver_.GetSenderHeight();
      if (width == 0 || height == 0) {
        // Trigger SpoutDX ReceiveImage connection & staging texture creation
        receiver_.ReceiveImage(nullptr, 0, 0, false, false);
        receiver_.IsUpdated();
        width = receiver_.GetSenderWidth();
        height = receiver_.GetSenderHeight();
      }

      if (width > 0 && height > 0) {
        out.width = width;
        out.height = height;
        out.format = receiver_.GetSenderFormat() == DXGI_FORMAT_R8G8B8A8_UNORM
                         ? PixelFormat::RGBA
                         : PixelFormat::BGRA;
        out.data.resize(static_cast<size_t>(width) * height * 4);
        if (receiver_.ReceiveImage(out.data.data(), width, height, false, false)) {
          if (receiver_.IsUpdated()) {
            // Staging textures were just (re)created; wait for next frame
            continue;
          }
          if (receiver_.IsFrameNew()) {
            receivedCount_++;
            // SpoutDX double-buffers staging textures; the first frame primes staging[0]
            // while reading an empty staging[1], so wait for the second frame.
            if (receivedCount_ >= 2) {
              return true;
            }
          }
        }
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
  }

  void destroy() override {
    std::lock_guard<std::mutex> lock(mutex_);
    if (destroyed_) return;
    destroyed_ = true;
    receiver_.ReleaseReceiver();
    receiver_.CloseDirectX11();
    context_.Reset();
    device_.Reset();
  }

 private:
  std::string senderName_;
  std::mutex mutex_;
  bool destroyed_ = false;
  uint32_t receivedCount_ = 0;
  ComPtr<ID3D11Device> device_;
  ComPtr<ID3D11DeviceContext> context_;
  spoutDX receiver_;
};

}  // namespace

std::unique_ptr<IVideoSender> createPlatformSender(const std::string& name, uint32_t /*fps*/) {
  return std::make_unique<SpoutVideoSender>(name);
}

std::unique_ptr<IVideoReceiver> createPlatformReceiver(const std::string& senderName) {
  return std::make_unique<SpoutVideoReceiver>(senderName);
}

const char* getPlatformProtocol() { return "spout"; }

}  // namespace nfb

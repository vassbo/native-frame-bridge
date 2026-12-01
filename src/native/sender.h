#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace nfb {

enum class PixelFormat {
  BGRA,
  RGBA,
};

struct BufferFrame {
  const uint8_t* data = nullptr;
  size_t size = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  PixelFormat format = PixelFormat::BGRA;
  uint32_t stride = 0;
};

struct GpuHandleFrame {
  uint64_t handle = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  PixelFormat format = PixelFormat::BGRA;
  uint32_t stride = 0;
  uint64_t modifier = 0;
  bool hasModifier = false;
};

class IVideoSender {
 public:
  virtual ~IVideoSender() = default;
  virtual const char* protocol() const = 0;
  virtual void sendBuffer(const BufferFrame& frame) = 0;
  virtual void sendGpuHandle(const GpuHandleFrame& frame) = 0;
  virtual void destroy() = 0;
};

struct ReceivedFrame {
  std::vector<uint8_t> data;
  uint32_t width = 0;
  uint32_t height = 0;
  PixelFormat format = PixelFormat::BGRA;
};

class IVideoReceiver {
 public:
  virtual ~IVideoReceiver() = default;
  virtual bool receiveFrame(ReceivedFrame& out, uint32_t timeoutMs) = 0;
  virtual void destroy() = 0;
};

std::unique_ptr<IVideoSender> createPlatformSender(const std::string& name, uint32_t fps);
std::unique_ptr<IVideoReceiver> createPlatformReceiver(const std::string& senderName);
const char* getPlatformProtocol();

}  // namespace nfb

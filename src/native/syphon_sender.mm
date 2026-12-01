#include "sender.h"

#import <Foundation/Foundation.h>
#import <IOSurface/IOSurface.h>
#import <Metal/Metal.h>
#import <Syphon/Syphon.h>

#include <chrono>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>

namespace nfb {

namespace {

MTLPixelFormat toMetalFormat(PixelFormat fmt) {
  return fmt == PixelFormat::RGBA ? MTLPixelFormatRGBA8Unorm : MTLPixelFormatBGRA8Unorm;
}

class SyphonVideoSender : public IVideoSender {
 public:
  explicit SyphonVideoSender(const std::string& name) : name_(name) {
    @autoreleasepool {
      device_ = MTLCreateSystemDefaultDevice();
      if (!device_) {
        throw std::runtime_error("Failed to create Metal device for Syphon");
      }
      commandQueue_ = [device_ newCommandQueue];
      if (!commandQueue_) {
        throw std::runtime_error("Failed to create Metal command queue");
      }
      NSString* nsName = [NSString stringWithUTF8String:name_.c_str()];
      server_ = [[SyphonMetalServer alloc] initWithName:nsName device:device_ options:nil];
      if (!server_) {
        throw std::runtime_error("Failed to create SyphonMetalServer");
      }
    }
  }

  ~SyphonVideoSender() override { destroy(); }

  const char* protocol() const override { return "syphon"; }

  void sendBuffer(const BufferFrame& frame) override {
    std::lock_guard<std::mutex> lock(mutex_);
    if (destroyed_) {
      throw std::runtime_error("SyphonVideoSender has been destroyed");
    }

    @autoreleasepool {
      MTLPixelFormat mtlFmt = toMetalFormat(frame.format);
      ensureUploadTexture(frame.width, frame.height, mtlFmt);

      MTLRegion region = MTLRegionMake2D(0, 0, frame.width, frame.height);
      [uploadTex_ replaceRegion:region
                    mipmapLevel:0
                      withBytes:frame.data
                    bytesPerRow:frame.stride];

      id<MTLCommandBuffer> cmdBuf = [commandQueue_ commandBuffer];
      NSRect rect = NSMakeRect(0, 0, frame.width, frame.height);
      [server_ publishFrameTexture:uploadTex_
                   onCommandBuffer:cmdBuf
                       imageRegion:rect
                           flipped:NO];
      [cmdBuf commit];
      [cmdBuf waitUntilCompleted];
    }
  }

  void sendGpuHandle(const GpuHandleFrame& frame) override {
    std::lock_guard<std::mutex> lock(mutex_);
    if (destroyed_) {
      throw std::runtime_error("SyphonVideoSender has been destroyed");
    }

    @autoreleasepool {
      IOSurfaceRef surface = nullptr;
      bool ownsSurface = false;

      if (frame.handle <= 0xFFFFFFFFULL) {
        surface = IOSurfaceLookup(static_cast<IOSurfaceID>(frame.handle));
        ownsSurface = (surface != nullptr);
      } else {
        surface = reinterpret_cast<IOSurfaceRef>(static_cast<uintptr_t>(frame.handle));
      }

      if (!surface) {
        throw std::runtime_error("Failed to resolve IOSurface from handle");
      }

      MTLPixelFormat mtlFmt = toMetalFormat(frame.format);
      MTLTextureDescriptor* desc =
          [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:mtlFmt
                                                             width:frame.width
                                                            height:frame.height
                                                         mipmapped:NO];
      desc.usage = MTLTextureUsageShaderRead;
      id<MTLTexture> tex = [device_ newTextureWithDescriptor:desc iosurface:surface plane:0];
      if (ownsSurface) {
        CFRelease(surface);
      }

      if (!tex) {
        throw std::runtime_error("Failed to wrap IOSurface in MTLTexture");
      }

      id<MTLCommandBuffer> cmdBuf = [commandQueue_ commandBuffer];
      NSRect rect = NSMakeRect(0, 0, frame.width, frame.height);
      [server_ publishFrameTexture:tex onCommandBuffer:cmdBuf imageRegion:rect flipped:NO];
      [cmdBuf commit];
    }
  }

  void destroy() override {
    std::lock_guard<std::mutex> lock(mutex_);
    if (destroyed_) return;
    destroyed_ = true;
    @autoreleasepool {
      if (server_) {
        [server_ stop];
        server_ = nil;
      }
      uploadTex_ = nil;
      commandQueue_ = nil;
      device_ = nil;
    }
  }

 private:
  void ensureUploadTexture(uint32_t width, uint32_t height, MTLPixelFormat format) {
    if (uploadTex_ && width == width_ && height == height_ && format == currentFormat_) {
      return;
    }
    MTLTextureDescriptor* desc =
        [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format
                                                           width:width
                                                          height:height
                                                       mipmapped:NO];
    desc.usage = MTLTextureUsageShaderRead;
    desc.storageMode = MTLStorageModeManaged;
    uploadTex_ = [device_ newTextureWithDescriptor:desc];
    if (!uploadTex_) {
      throw std::runtime_error("Failed to create Metal upload texture");
    }
    width_ = width;
    height_ = height;
    currentFormat_ = format;
  }

  std::string name_;
  std::mutex mutex_;
  bool destroyed_ = false;
  id<MTLDevice> device_ = nil;
  id<MTLCommandQueue> commandQueue_ = nil;
  id<MTLTexture> uploadTex_ = nil;
  SyphonMetalServer* server_ = nil;
  uint32_t width_ = 0;
  uint32_t height_ = 0;
  MTLPixelFormat currentFormat_ = MTLPixelFormatInvalid;
};

class SyphonVideoReceiver : public IVideoReceiver {
 public:
  explicit SyphonVideoReceiver(const std::string& senderName) : senderName_(senderName) {
    @autoreleasepool {
      device_ = MTLCreateSystemDefaultDevice();
      if (!device_) {
        throw std::runtime_error("Failed to create Metal device for Syphon receiver");
      }
    }
  }

  ~SyphonVideoReceiver() override { destroy(); }

  bool receiveFrame(ReceivedFrame& out, uint32_t timeoutMs) override {
    std::lock_guard<std::mutex> lock(mutex_);
    if (destroyed_) return false;

    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
      @autoreleasepool {
        [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.01]];
        if (!client_) {
          NSArray<NSDictionary<NSString*, id>*>* servers =
              [[SyphonServerDirectory sharedDirectory] servers];
          NSString* target = [NSString stringWithUTF8String:senderName_.c_str()];
          for (NSDictionary<NSString*, id>* desc in servers) {
            NSString* name = desc[SyphonServerDescriptionNameKey];
            if ([name isEqualToString:target]) {
              client_ = [[SyphonMetalClient alloc] initWithServerDescription:desc
                                                                      device:device_
                                                                     options:nil
                                                             newFrameHandler:nil];
              break;
            }
          }
        }

        if (client_ && [client_ hasNewFrame]) {
          id<MTLTexture> tex = [client_ newFrameImage];
          if (tex) {
            uint32_t w = static_cast<uint32_t>(tex.width);
            uint32_t h = static_cast<uint32_t>(tex.height);
            out.width = w;
            out.height = h;
            out.format = (tex.pixelFormat == MTLPixelFormatRGBA8Unorm) ? PixelFormat::RGBA
                                                                       : PixelFormat::BGRA;
            out.data.resize(static_cast<size_t>(w) * h * 4);
            [tex getBytes:out.data.data()
              bytesPerRow:w * 4
               fromRegion:MTLRegionMake2D(0, 0, w, h)
              mipmapLevel:0];
            return true;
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
    @autoreleasepool {
      if (client_) {
        [client_ stop];
        client_ = nil;
      }
      device_ = nil;
    }
  }

 private:
  std::string senderName_;
  std::mutex mutex_;
  bool destroyed_ = false;
  id<MTLDevice> device_ = nil;
  SyphonMetalClient* client_ = nil;
};

}  // namespace

std::unique_ptr<IVideoSender> createPlatformSender(const std::string& name, uint32_t /*fps*/) {
  return std::make_unique<SyphonVideoSender>(name);
}

std::unique_ptr<IVideoReceiver> createPlatformReceiver(const std::string& senderName) {
  return std::make_unique<SyphonVideoReceiver>(senderName);
}

const char* getPlatformProtocol() { return "syphon"; }

}  // namespace nfb

#include "sender.h"

#include <dlfcn.h>
#include <pipewire/pipewire.h>
#include <spa/param/video/format-utils.h>
#include <spa/pod/builder.h>

#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

namespace nfb {

namespace {

struct PipeWireApi {
  void* handle = nullptr;
  void (*pw_init)(int*, char***) = nullptr;
  struct pw_thread_loop* (*pw_thread_loop_new)(const char*, const struct spa_dict*) = nullptr;
  int (*pw_thread_loop_start)(struct pw_thread_loop*) = nullptr;
  void (*pw_thread_loop_stop)(struct pw_thread_loop*) = nullptr;
  void (*pw_thread_loop_destroy)(struct pw_thread_loop*) = nullptr;
  void (*pw_thread_loop_lock)(struct pw_thread_loop*) = nullptr;
  void (*pw_thread_loop_unlock)(struct pw_thread_loop*) = nullptr;
  struct pw_loop* (*pw_thread_loop_get_loop)(struct pw_thread_loop*) = nullptr;
  struct pw_properties* (*pw_properties_new)(const char*, ...) = nullptr;
  struct pw_stream* (*pw_stream_new_simple)(
      struct pw_loop*,
      const char*,
      struct pw_properties*,
      const struct pw_stream_events*,
      void*) = nullptr;
  int (*pw_stream_connect)(
      struct pw_stream*,
      enum pw_direction,
      uint32_t,
      enum pw_stream_flags,
      const struct spa_pod**,
      uint32_t) = nullptr;
  int (*pw_stream_disconnect)(struct pw_stream*) = nullptr;
  void (*pw_stream_destroy)(struct pw_stream*) = nullptr;
  struct pw_buffer* (*pw_stream_dequeue_buffer)(struct pw_stream*) = nullptr;
  int (*pw_stream_queue_buffer)(struct pw_stream*, struct pw_buffer*) = nullptr;
  int (*pw_stream_update_params)(struct pw_stream*, const struct spa_pod**, uint32_t) = nullptr;

  static PipeWireApi& get() {
    static PipeWireApi api;
    static std::once_flag flag;
    std::call_once(flag, []() {
      api.handle = dlopen("libpipewire-0.3.so.0", RTLD_NOW | RTLD_LOCAL);
      if (!api.handle) {
        api.handle = dlopen("libpipewire-0.3.so", RTLD_NOW | RTLD_LOCAL);
      }
      if (!api.handle) {
        throw std::runtime_error(
            "PipeWire library (libpipewire-0.3.so) not found on this system. "
            "Install libpipewire-0.3 to use native-frame-bridge on Linux.");
      }

      auto load = [&](auto& fn, const char* sym) {
        fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(dlsym(api.handle, sym));
        if (!fn) {
          throw std::runtime_error(std::string("Missing PipeWire symbol: ") + sym);
        }
      };

      load(api.pw_init, "pw_init");
      load(api.pw_thread_loop_new, "pw_thread_loop_new");
      load(api.pw_thread_loop_start, "pw_thread_loop_start");
      load(api.pw_thread_loop_stop, "pw_thread_loop_stop");
      load(api.pw_thread_loop_destroy, "pw_thread_loop_destroy");
      load(api.pw_thread_loop_lock, "pw_thread_loop_lock");
      load(api.pw_thread_loop_unlock, "pw_thread_loop_unlock");
      load(api.pw_thread_loop_get_loop, "pw_thread_loop_get_loop");
      load(api.pw_properties_new, "pw_properties_new");
      load(api.pw_stream_new_simple, "pw_stream_new_simple");
      load(api.pw_stream_connect, "pw_stream_connect");
      load(api.pw_stream_disconnect, "pw_stream_disconnect");
      load(api.pw_stream_destroy, "pw_stream_destroy");
      load(api.pw_stream_dequeue_buffer, "pw_stream_dequeue_buffer");
      load(api.pw_stream_queue_buffer, "pw_stream_queue_buffer");
      load(api.pw_stream_update_params, "pw_stream_update_params");

      api.pw_init(nullptr, nullptr);
    });
    return api;
  }
};

uint32_t toSpaFormat(PixelFormat fmt) {
  return fmt == PixelFormat::RGBA ? SPA_VIDEO_FORMAT_RGBA : SPA_VIDEO_FORMAT_BGRA;
}

class PipeWireVideoSender : public IVideoSender {
 public:
  PipeWireVideoSender(const std::string& name, uint32_t fps)
      : api_(PipeWireApi::get()), name_(name), fps_(fps > 0 ? fps : 60) {
    loop_ = api_.pw_thread_loop_new("nfb-pw-sender", nullptr);
    if (!loop_) {
      throw std::runtime_error("Failed to create PipeWire thread loop");
    }

    events_.version = PW_VERSION_STREAM_EVENTS;
    events_.param_changed = &PipeWireVideoSender::onParamChanged;

    api_.pw_thread_loop_lock(loop_);
    auto* props = api_.pw_properties_new(
        PW_KEY_MEDIA_TYPE, "Video",
        PW_KEY_MEDIA_CATEGORY, "Source",
        PW_KEY_MEDIA_ROLE, "Screen",
        PW_KEY_NODE_NAME, name_.c_str(),
        nullptr);

    stream_ = api_.pw_stream_new_simple(
        api_.pw_thread_loop_get_loop(loop_),
        name_.c_str(),
        props,
        &events_,
        this);

    api_.pw_thread_loop_unlock(loop_);

    if (!stream_) {
      api_.pw_thread_loop_destroy(loop_);
      loop_ = nullptr;
      throw std::runtime_error("Failed to create PipeWire stream");
    }

    if (api_.pw_thread_loop_start(loop_) < 0) {
      api_.pw_stream_destroy(stream_);
      api_.pw_thread_loop_destroy(loop_);
      stream_ = nullptr;
      loop_ = nullptr;
      throw std::runtime_error("Failed to start PipeWire thread loop");
    }
  }

  ~PipeWireVideoSender() override { destroy(); }

  const char* protocol() const override { return "pipewire"; }

  void sendBuffer(const BufferFrame& frame) override {
    std::lock_guard<std::mutex> lock(mutex_);
    if (destroyed_) {
      throw std::runtime_error("PipeWireVideoSender has been destroyed");
    }

    ensureConnected(frame.width, frame.height, frame.format);

    api_.pw_thread_loop_lock(loop_);
    struct pw_buffer* b = api_.pw_stream_dequeue_buffer(stream_);
    if (!b) {
      api_.pw_thread_loop_unlock(loop_);
      return;
    }

    struct spa_buffer* buf = b->buffer;
    if (buf->n_datas > 0 && buf->datas[0].data != nullptr) {
      auto& d = buf->datas[0];
      uint32_t rowBytes = frame.width * 4;
      uint32_t maxBytes = d.maxsize;
      uint32_t dstStride = rowBytes;
      size_t totalBytes = static_cast<size_t>(dstStride) * frame.height;
      if (totalBytes <= maxBytes) {
        uint8_t* dst = static_cast<uint8_t*>(d.data);
        if (frame.stride == dstStride) {
          std::memcpy(dst, frame.data, totalBytes);
        } else {
          for (uint32_t y = 0; y < frame.height; ++y) {
            std::memcpy(dst + y * dstStride, frame.data + y * frame.stride, rowBytes);
          }
        }
        d.chunk->offset = 0;
        d.chunk->stride = static_cast<int32_t>(dstStride);
        d.chunk->size = static_cast<uint32_t>(totalBytes);
      }
    }

    api_.pw_stream_queue_buffer(stream_, b);
    api_.pw_thread_loop_unlock(loop_);
  }

  void sendGpuHandle(const GpuHandleFrame& frame) override {
    std::lock_guard<std::mutex> lock(mutex_);
    if (destroyed_) {
      throw std::runtime_error("PipeWireVideoSender has been destroyed");
    }

    ensureConnected(frame.width, frame.height, frame.format);

    api_.pw_thread_loop_lock(loop_);
    struct pw_buffer* b = api_.pw_stream_dequeue_buffer(stream_);
    if (!b) {
      api_.pw_thread_loop_unlock(loop_);
      return;
    }

    struct spa_buffer* buf = b->buffer;
    if (buf->n_datas > 0) {
      auto& d = buf->datas[0];
      d.type = SPA_DATA_DmaBuf;
      d.fd = static_cast<int64_t>(frame.handle);
      d.mapoffset = 0;
      d.maxsize = frame.stride * frame.height;
      d.chunk->offset = 0;
      d.chunk->stride = static_cast<int32_t>(frame.stride);
      d.chunk->size = frame.stride * frame.height;
    }

    api_.pw_stream_queue_buffer(stream_, b);
    api_.pw_thread_loop_unlock(loop_);
  }

  void destroy() override {
    std::lock_guard<std::mutex> lock(mutex_);
    if (destroyed_) return;
    destroyed_ = true;

    if (loop_) {
      api_.pw_thread_loop_stop(loop_);
    }
    if (stream_) {
      api_.pw_stream_destroy(stream_);
      stream_ = nullptr;
    }
    if (loop_) {
      api_.pw_thread_loop_destroy(loop_);
      loop_ = nullptr;
    }
  }

 private:
  static void onParamChanged(void* userdata, uint32_t id, const struct spa_pod* param) {
    auto* self = static_cast<PipeWireVideoSender*>(userdata);
    if (!param || id != SPA_PARAM_Format) return;

    uint8_t buffer[1024];
    struct spa_pod_builder b = SPA_POD_BUILDER_INIT(buffer, sizeof(buffer));
    const struct spa_pod* params[1];

    uint32_t size = self->width_ * self->height_ * 4;
    params[0] = static_cast<const struct spa_pod*>(spa_pod_builder_add_object(
        &b,
        SPA_TYPE_OBJECT_ParamBuffers, SPA_PARAM_Buffers,
        SPA_PARAM_BUFFERS_buffers, SPA_POD_CHOICE_RANGE_Int(4, 2, 8),
        SPA_PARAM_BUFFERS_blocks, SPA_POD_Int(1),
        SPA_PARAM_BUFFERS_size, SPA_POD_Int(static_cast<int32_t>(size)),
        SPA_PARAM_BUFFERS_stride, SPA_POD_Int(static_cast<int32_t>(self->width_ * 4)),
        SPA_PARAM_BUFFERS_dataType, SPA_POD_CHOICE_FLAGS_Int(
            (1 << SPA_DATA_MemPtr) | (1 << SPA_DATA_DmaBuf))));

    self->api_.pw_stream_update_params(self->stream_, params, 1);
  }

  void ensureConnected(uint32_t width, uint32_t height, PixelFormat format) {
    if (connected_ && width == width_ && height == height_ && format == format_) {
      return;
    }

    api_.pw_thread_loop_lock(loop_);
    if (connected_) {
      api_.pw_stream_disconnect(stream_);
      connected_ = false;
    }

    width_ = width;
    height_ = height;
    format_ = format;

    uint8_t buffer[1024];
    struct spa_pod_builder b = SPA_POD_BUILDER_INIT(buffer, sizeof(buffer));
    const struct spa_pod* params[1];

    struct spa_rectangle size = SPA_RECTANGLE(width, height);
    struct spa_fraction framerate = SPA_FRACTION(fps_, 1);

    params[0] = static_cast<const struct spa_pod*>(spa_pod_builder_add_object(
        &b,
        SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat,
        SPA_FORMAT_mediaType, SPA_POD_Id(SPA_MEDIA_TYPE_video),
        SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw),
        SPA_FORMAT_VIDEO_format, SPA_POD_Id(toSpaFormat(format)),
        SPA_FORMAT_VIDEO_size, SPA_POD_Rectangle(&size),
        SPA_FORMAT_VIDEO_framerate, SPA_POD_Fraction(&framerate)));

    int res = api_.pw_stream_connect(
        stream_,
        PW_DIRECTION_OUTPUT,
        PW_ID_ANY,
        static_cast<pw_stream_flags>(PW_STREAM_FLAG_DRIVER | PW_STREAM_FLAG_MAP_BUFFERS),
        params,
        1);

    connected_ = (res >= 0);
    api_.pw_thread_loop_unlock(loop_);

    if (!connected_) {
      throw std::runtime_error("Failed to connect PipeWire video stream");
    }
  }

  PipeWireApi& api_;
  std::string name_;
  uint32_t fps_;
  std::mutex mutex_;
  bool destroyed_ = false;
  bool connected_ = false;
  uint32_t width_ = 0;
  uint32_t height_ = 0;
  PixelFormat format_ = PixelFormat::BGRA;
  struct pw_thread_loop* loop_ = nullptr;
  struct pw_stream* stream_ = nullptr;
  struct pw_stream_events events_ = {};
};

class PipeWireVideoReceiver : public IVideoReceiver {
 public:
  explicit PipeWireVideoReceiver(const std::string& senderName)
      : api_(PipeWireApi::get()), senderName_(senderName) {
    loop_ = api_.pw_thread_loop_new("nfb-pw-receiver", nullptr);
    if (!loop_) {
      throw std::runtime_error("Failed to create PipeWire receiver thread loop");
    }

    events_.version = PW_VERSION_STREAM_EVENTS;
    events_.param_changed = &PipeWireVideoReceiver::onParamChanged;
    events_.process = &PipeWireVideoReceiver::onProcess;

    api_.pw_thread_loop_lock(loop_);
    auto* props = api_.pw_properties_new(
        PW_KEY_MEDIA_TYPE, "Video",
        PW_KEY_MEDIA_CATEGORY, "Capture",
        PW_KEY_MEDIA_ROLE, "Screen",
        PW_KEY_TARGET_OBJECT, senderName_.c_str(),
        nullptr);

    stream_ = api_.pw_stream_new_simple(
        api_.pw_thread_loop_get_loop(loop_),
        "nfb-loopback-receiver",
        props,
        &events_,
        this);

    uint8_t buffer[1024];
    struct spa_pod_builder b = SPA_POD_BUILDER_INIT(buffer, sizeof(buffer));
    const struct spa_pod* params[1];
    params[0] = static_cast<const struct spa_pod*>(spa_pod_builder_add_object(
        &b,
        SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat,
        SPA_FORMAT_mediaType, SPA_POD_Id(SPA_MEDIA_TYPE_video),
        SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw),
        SPA_FORMAT_VIDEO_format, SPA_POD_CHOICE_ENUM_Id(
            3, SPA_VIDEO_FORMAT_BGRA, SPA_VIDEO_FORMAT_BGRA, SPA_VIDEO_FORMAT_RGBA)));

    api_.pw_stream_connect(
        stream_,
        PW_DIRECTION_INPUT,
        PW_ID_ANY,
        static_cast<pw_stream_flags>(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS),
        params,
        1);

    api_.pw_thread_loop_unlock(loop_);
    api_.pw_thread_loop_start(loop_);
  }

  ~PipeWireVideoReceiver() override { destroy(); }

  bool receiveFrame(ReceivedFrame& out, uint32_t timeoutMs) override {
    std::unique_lock<std::mutex> lock(frameMutex_);
    if (!cv_.wait_for(lock, std::chrono::milliseconds(timeoutMs), [&]() { return hasFrame_; })) {
      return false;
    }
    out = latestFrame_;
    hasFrame_ = false;
    return true;
  }

  void destroy() override {
    if (destroyed_) return;
    destroyed_ = true;
    if (loop_) {
      api_.pw_thread_loop_stop(loop_);
    }
    if (stream_) {
      api_.pw_stream_destroy(stream_);
      stream_ = nullptr;
    }
    if (loop_) {
      api_.pw_thread_loop_destroy(loop_);
      loop_ = nullptr;
    }
  }

 private:
  static void onParamChanged(void* userdata, uint32_t id, const struct spa_pod* param) {
    auto* self = static_cast<PipeWireVideoReceiver*>(userdata);
    if (!param || id != SPA_PARAM_Format) return;
    struct spa_video_info_raw info = {};
    if (spa_format_video_raw_parse(param, &info) >= 0) {
      {
        std::lock_guard<std::mutex> lock(self->frameMutex_);
        self->width_ = info.size.width;
        self->height_ = info.size.height;
        self->format_ = (info.format == SPA_VIDEO_FORMAT_RGBA) ? PixelFormat::RGBA : PixelFormat::BGRA;
      }

      uint8_t buffer[1024];
      struct spa_pod_builder b = SPA_POD_BUILDER_INIT(buffer, sizeof(buffer));
      const struct spa_pod* params[1];
      uint32_t size = info.size.width * info.size.height * 4;
      params[0] = static_cast<const struct spa_pod*>(spa_pod_builder_add_object(
          &b,
          SPA_TYPE_OBJECT_ParamBuffers, SPA_PARAM_Buffers,
          SPA_PARAM_BUFFERS_buffers, SPA_POD_CHOICE_RANGE_Int(4, 2, 8),
          SPA_PARAM_BUFFERS_blocks, SPA_POD_Int(1),
          SPA_PARAM_BUFFERS_size, SPA_POD_Int(static_cast<int32_t>(size)),
          SPA_PARAM_BUFFERS_stride, SPA_POD_Int(static_cast<int32_t>(info.size.width * 4)),
          SPA_PARAM_BUFFERS_dataType, SPA_POD_CHOICE_FLAGS_Int(1 << SPA_DATA_MemPtr)));
      self->api_.pw_stream_update_params(self->stream_, params, 1);
    }
  }

  static void onProcess(void* userdata) {
    auto* self = static_cast<PipeWireVideoReceiver*>(userdata);
    struct pw_buffer* b = self->api_.pw_stream_dequeue_buffer(self->stream_);
    if (!b) return;

    struct spa_buffer* buf = b->buffer;
    if (buf->n_datas > 0 && buf->datas[0].data != nullptr && buf->datas[0].chunk->size > 0) {
      std::lock_guard<std::mutex> lock(self->frameMutex_);
      if (self->width_ > 0 && self->height_ > 0) {
        self->latestFrame_.width = self->width_;
        self->latestFrame_.height = self->height_;
        self->latestFrame_.format = self->format_;
        size_t sz = buf->datas[0].chunk->size;
        self->latestFrame_.data.resize(sz);
        std::memcpy(self->latestFrame_.data.data(), buf->datas[0].data, sz);
        self->hasFrame_ = true;
        self->cv_.notify_all();
      }
    }

    self->api_.pw_stream_queue_buffer(self->stream_, b);
  }

  PipeWireApi& api_;
  std::string senderName_;
  bool destroyed_ = false;
  struct pw_thread_loop* loop_ = nullptr;
  struct pw_stream* stream_ = nullptr;
  struct pw_stream_events events_ = {};

  std::mutex frameMutex_;
  std::condition_variable cv_;
  bool hasFrame_ = false;
  uint32_t width_ = 0;
  uint32_t height_ = 0;
  PixelFormat format_ = PixelFormat::BGRA;
  ReceivedFrame latestFrame_;
};

}  // namespace

std::unique_ptr<IVideoSender> createPlatformSender(const std::string& name, uint32_t fps) {
  return std::make_unique<PipeWireVideoSender>(name, fps);
}

std::unique_ptr<IVideoReceiver> createPlatformReceiver(const std::string& senderName) {
  return std::make_unique<PipeWireVideoReceiver>(senderName);
}

const char* getPlatformProtocol() { return "pipewire"; }

}  // namespace nfb

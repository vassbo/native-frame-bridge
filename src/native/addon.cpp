#include <napi.h>

#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>

#include "sender.h"

namespace {

nfb::PixelFormat parseFormat(const Napi::Object& obj) {
  if (!obj.Has("format") || obj.Get("format").IsUndefined() || obj.Get("format").IsNull()) {
    return nfb::PixelFormat::BGRA;
  }
  std::string fmt = obj.Get("format").As<Napi::String>().Utf8Value();
  if (fmt == "bgra") return nfb::PixelFormat::BGRA;
  if (fmt == "rgba") return nfb::PixelFormat::RGBA;
  throw std::invalid_argument("Unsupported pixel format: " + fmt);
}

uint64_t parseHandle(const Napi::Value& val) {
  if (val.IsNumber()) {
    double d = val.As<Napi::Number>().DoubleValue();
    if (d < 0) {
      throw std::invalid_argument("GPU handle number must be non-negative");
    }
    return static_cast<uint64_t>(d);
  }
  if (val.IsBigInt()) {
    bool lossless = false;
    uint64_t v = val.As<Napi::BigInt>().Uint64Value(&lossless);
    if (!lossless) {
      throw std::invalid_argument("GPU handle BigInt out of uint64 range");
    }
    return v;
  }
  if (val.IsBuffer()) {
    auto buf = val.As<Napi::Buffer<uint8_t>>();
    if (buf.Length() == 8) {
      uint64_t v = 0;
      std::memcpy(&v, buf.Data(), sizeof(uint64_t));
      return v;
    }
    if (buf.Length() == 4) {
      uint32_t v = 0;
      std::memcpy(&v, buf.Data(), sizeof(uint32_t));
      return static_cast<uint64_t>(v);
    }
    throw std::invalid_argument("GPU handle Buffer must be 4 or 8 bytes");
  }
  throw std::invalid_argument("GPU handle must be a Buffer, bigint, or number");
}

class NativeVideoSender : public Napi::ObjectWrap<NativeVideoSender> {
 public:
  static Napi::Object Init(Napi::Env env, Napi::Object exports) {
    Napi::Function func = DefineClass(
        env,
        "NativeVideoSender",
        {
            InstanceAccessor<&NativeVideoSender::GetName>("name"),
            InstanceAccessor<&NativeVideoSender::GetProtocol>("protocol"),
            InstanceMethod<&NativeVideoSender::Send>("send"),
            InstanceMethod<&NativeVideoSender::Destroy>("destroy"),
        });

    exports.Set("NativeVideoSender", func);
    return exports;
  }

  explicit NativeVideoSender(const Napi::CallbackInfo& info)
      : Napi::ObjectWrap<NativeVideoSender>(info) {
    Napi::Env env = info.Env();
    if (info.Length() < 1 || !info[0].IsObject()) {
      Napi::TypeError::New(env, "Expected options object").ThrowAsJavaScriptException();
      return;
    }
    Napi::Object opts = info[0].As<Napi::Object>();
    if (!opts.Has("name") || !opts.Get("name").IsString()) {
      Napi::TypeError::New(env, "options.name must be a non-empty string")
          .ThrowAsJavaScriptException();
      return;
    }
    name_ = opts.Get("name").As<Napi::String>().Utf8Value();
    uint32_t fps = 60;
    if (opts.Has("fps") && opts.Get("fps").IsNumber()) {
      fps = opts.Get("fps").As<Napi::Number>().Uint32Value();
    }

    try {
      sender_ = nfb::createPlatformSender(name_, fps);
    } catch (const std::exception& e) {
      Napi::Error::New(env, e.what()).ThrowAsJavaScriptException();
    }
  }

  ~NativeVideoSender() override {
    if (sender_) {
      try {
        sender_->destroy();
      } catch (...) {
      }
      sender_.reset();
    }
  }

 private:
  Napi::Value GetName(const Napi::CallbackInfo& info) {
    return Napi::String::New(info.Env(), name_);
  }

  Napi::Value GetProtocol(const Napi::CallbackInfo& info) {
    const char* proto = sender_ ? sender_->protocol() : nfb::getPlatformProtocol();
    return Napi::String::New(info.Env(), proto);
  }

  void Send(const Napi::CallbackInfo& info) {
    Napi::Env env = info.Env();
    if (!sender_) {
      Napi::Error::New(env, "VideoSender has been destroyed").ThrowAsJavaScriptException();
      return;
    }
    if (info.Length() < 1 || !info[0].IsObject()) {
      Napi::TypeError::New(env, "Expected frame object").ThrowAsJavaScriptException();
      return;
    }

    try {
      Napi::Object frameObj = info[0].As<Napi::Object>();
      std::string type = frameObj.Get("type").As<Napi::String>().Utf8Value();
      uint32_t width = frameObj.Get("width").As<Napi::Number>().Uint32Value();
      uint32_t height = frameObj.Get("height").As<Napi::Number>().Uint32Value();
      nfb::PixelFormat format = parseFormat(frameObj);
      uint32_t stride = width * 4;
      if (frameObj.Has("stride") && frameObj.Get("stride").IsNumber()) {
        stride = frameObj.Get("stride").As<Napi::Number>().Uint32Value();
      }

      if (type == "buffer") {
        Napi::Value dataVal = frameObj.Get("data");
        const uint8_t* ptr = nullptr;
        size_t len = 0;
        if (dataVal.IsBuffer()) {
          auto buf = dataVal.As<Napi::Buffer<uint8_t>>();
          ptr = buf.Data();
          len = buf.Length();
        } else if (dataVal.IsTypedArray()) {
          auto ta = dataVal.As<Napi::Uint8Array>();
          ptr = ta.Data();
          len = ta.ByteLength();
        } else {
          throw std::invalid_argument("frame.data must be a Buffer or Uint8Array");
        }

        nfb::BufferFrame frame;
        frame.data = ptr;
        frame.size = len;
        frame.width = width;
        frame.height = height;
        frame.format = format;
        frame.stride = stride;
        sender_->sendBuffer(frame);
      } else if (type == "gpu-handle") {
        nfb::GpuHandleFrame frame;
        frame.handle = parseHandle(frameObj.Get("handle"));
        frame.width = width;
        frame.height = height;
        frame.format = format;
        frame.stride = stride;
        if (frameObj.Has("modifier") && frameObj.Get("modifier").IsBigInt()) {
          bool lossless = false;
          frame.modifier = frameObj.Get("modifier").As<Napi::BigInt>().Uint64Value(&lossless);
          frame.hasModifier = true;
        }
        sender_->sendGpuHandle(frame);
      } else {
        throw std::invalid_argument("Unknown frame type: " + type);
      }
    } catch (const std::exception& e) {
      Napi::Error::New(env, e.what()).ThrowAsJavaScriptException();
    }
  }

  void Destroy(const Napi::CallbackInfo&) {
    if (sender_) {
      sender_->destroy();
      sender_.reset();
    }
  }

  std::string name_;
  std::unique_ptr<nfb::IVideoSender> sender_;
};

class NativeVideoReceiver : public Napi::ObjectWrap<NativeVideoReceiver> {
 public:
  static Napi::Object Init(Napi::Env env, Napi::Object exports) {
    Napi::Function func = DefineClass(
        env,
        "NativeVideoReceiver",
        {
            InstanceMethod<&NativeVideoReceiver::ReceiveFrame>("receiveFrame"),
            InstanceMethod<&NativeVideoReceiver::Destroy>("destroy"),
        });

    exports.Set("_NativeVideoReceiver", func);
    return exports;
  }

  explicit NativeVideoReceiver(const Napi::CallbackInfo& info)
      : Napi::ObjectWrap<NativeVideoReceiver>(info) {
    Napi::Env env = info.Env();
    if (info.Length() < 1 || !info[0].IsString()) {
      Napi::TypeError::New(env, "Expected sender name string").ThrowAsJavaScriptException();
      return;
    }
    std::string senderName = info[0].As<Napi::String>().Utf8Value();
    try {
      receiver_ = nfb::createPlatformReceiver(senderName);
    } catch (const std::exception& e) {
      Napi::Error::New(env, e.what()).ThrowAsJavaScriptException();
    }
  }

  ~NativeVideoReceiver() override {
    if (receiver_) {
      try {
        receiver_->destroy();
      } catch (...) {
      }
      receiver_.reset();
    }
  }

 private:
  Napi::Value ReceiveFrame(const Napi::CallbackInfo& info) {
    Napi::Env env = info.Env();
    if (!receiver_) {
      Napi::Error::New(env, "Receiver has been destroyed").ThrowAsJavaScriptException();
      return env.Null();
    }
    uint32_t timeoutMs = 1000;
    if (info.Length() >= 1 && info[0].IsNumber()) {
      timeoutMs = info[0].As<Napi::Number>().Uint32Value();
    }

    try {
      nfb::ReceivedFrame frame;
      if (!receiver_->receiveFrame(frame, timeoutMs)) {
        return env.Null();
      }
      Napi::Object res = Napi::Object::New(env);
      res.Set("width", Napi::Number::New(env, frame.width));
      res.Set("height", Napi::Number::New(env, frame.height));
      res.Set(
          "format",
          Napi::String::New(env, frame.format == nfb::PixelFormat::RGBA ? "rgba" : "bgra"));
      res.Set("data", Napi::Buffer<uint8_t>::Copy(env, frame.data.data(), frame.data.size()));
      return res;
    } catch (const std::exception& e) {
      Napi::Error::New(env, e.what()).ThrowAsJavaScriptException();
      return env.Null();
    }
  }

  void Destroy(const Napi::CallbackInfo&) {
    if (receiver_) {
      receiver_->destroy();
      receiver_.reset();
    }
  }

  std::unique_ptr<nfb::IVideoReceiver> receiver_;
};

Napi::Object InitAll(Napi::Env env, Napi::Object exports) {
  NativeVideoSender::Init(env, exports);
  NativeVideoReceiver::Init(env, exports);
  exports.Set("protocol", Napi::String::New(env, nfb::getPlatformProtocol()));
  return exports;
}

}  // namespace

NODE_API_MODULE(native_frame_bridge, InitAll)

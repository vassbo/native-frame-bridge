# native-frame-bridge

Cross-platform Node.js and Electron video texture output package for streaming frames to native OS texture-sharing protocols with zero-copy GPU handle support and raw pixel buffer fallback.

| Platform    | Architectures  | Protocol                                                     | Backend                                                |
| ----------- | -------------- | ------------------------------------------------------------ | ------------------------------------------------------ |
| **Windows** | `x64`, `arm64` | **[Spout2](https://github.com/leadedge/Spout2)**             | DirectX 11 (`SpoutDX`, statically linked)              |
| **macOS**   | `x64`, `arm64` | **[Syphon](https://github.com/Syphon/Syphon-Framework)**     | Metal / `IOSurface` (`Syphon.framework` bundled)       |
| **Linux**   | `x64`, `arm64` | **[PipeWire](https://pipewire.org/)**                        | `libpipewire-0.3` (`dlopen` at runtime, DMA-BUF & SHM) |

---

## Installation

```bash
npm install native-frame-bridge
```

Prebuilt N-API (`NAPI_VERSION=8`) binaries are downloaded automatically on install via `prebuild-install` and work across both Node.js and Electron without ABI mismatches. If a prebuild is unavailable for your platform, `node-gyp rebuild` runs as a fallback.

> **Linux note:** `libpipewire-0.3` is loaded dynamically at runtime (`dlopen`). Ensure PipeWire is installed on the target system (`sudo apt install libpipewire-0.3-0`).

---

## Quick Start

### Sending a raw pixel buffer (e.g. Electron `NativeImage.toBitmap()`)

```ts
import { createSender } from "native-frame-bridge"

const sender = createSender({
    name: "MyApp Output",
    fps: 60 // Optional framerate hint (used by PipeWire)
})

console.log(`Streaming over ${sender.protocol}`) // 'spout' | 'syphon' | 'pipewire'

const width = 1920
const height = 1080
const bgraBuffer = Buffer.alloc(width * height * 4)

sender.send({
    type: "buffer",
    data: bgraBuffer,
    width,
    height,
    format: "bgra" // 'bgra' (default) | 'rgba'
})

// Always release GPU/OS resources when done
sender.destroy()
```

### Sending a zero-copy GPU texture handle (e.g. Electron OSR)

```ts
import { createSender } from "native-frame-bridge"

const sender = createSender({ name: "Electron OSR" })

// Windows: DX11 shared texture HANDLE (Buffer | bigint | number)
// macOS:   IOSurfaceID (number) or IOSurfaceRef pointer (Buffer | bigint)
// Linux:   DMA-BUF file descriptor (number)
sender.send({
    type: "gpu-handle",
    handle: sharedTextureHandle,
    width: 1920,
    height: 1080,
    format: "bgra"
})
```

---

## API Reference

### `createSender(options: SenderOptions): VideoSender`

Creates a new native video sender for the current OS.

#### `SenderOptions`

- `name: string` — Stream name visible in Spout, Syphon, or PipeWire receivers.
- `fps?: number` — Optional target framerate hint for PipeWire negotiation (default: `60`).

#### `VideoSender`

- `readonly name: string` — The stream name.
- `readonly protocol: 'spout' | 'syphon' | 'pipewire'` — Active native protocol.
- `send(frame: FrameInput): void` — Publishes a single frame. Automatically initializes or resizes internal GPU resources when dimensions or pixel format change.
- `destroy(): void` — Idempotently releases GPU resources, shared textures, and sender handles.

#### `FrameInput`

```ts
export type PixelFormat = "bgra" | "rgba"

export type FrameInput =
    | {
          type: "gpu-handle"
          handle: Buffer | bigint | number
          width: number
          height: number
          format?: PixelFormat // Defaults to 'bgra'
          stride?: number
          modifier?: bigint // Optional DRM format modifier for Linux DMA-BUF
      }
    | {
          type: "buffer"
          data: Uint8Array | Buffer
          width: number
          height: number
          format?: PixelFormat // Defaults to 'bgra'
          stride?: number
      }
```

---

## Building from Source

### Prerequisites

- **Node.js** `>= 18` and **Python 3** (for `node-gyp`)
- **Windows:** Visual Studio Build Tools with C++ Desktop Development workload (`Spout2` SDK is downloaded automatically during `npm run build:native` / fallback `postinstall`).
- **macOS:** Xcode Command Line Tools (`Syphon.framework` is downloaded automatically during `npm run build:native` / fallback `postinstall`).
- **Linux:** `libpipewire-0.3-dev` and `pkg-config`.

### Commands

```bash
npm install --ignore-scripts
npm run build        # Compiles TypeScript (dist/) and native addon (build/Release/)
```

---

## Testing

```bash
npm run test:unit      # Input validation & platform routing tests
npm run test:loopback  # Native sender -> receiver 256x256 BGRA pixel verification
npm test               # Run all tests
```

On headless Linux environments, run the loopback test under a temporary PipeWire daemon:

```bash
dbus-run-session -- bash -c "pipewire & sleep 1 && npm test"
```

---

## License

MIT

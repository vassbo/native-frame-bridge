import fs from "node:fs"
import path from "node:path"

export type PixelFormat = "bgra" | "rgba"

export type FrameInput =
    | {
          type: "gpu-handle"
          /**
           * Windows: DX11 shared texture HANDLE (Buffer/bigint/number)
           * macOS: IOSurfaceID (number) or IOSurfaceRef pointer (Buffer/bigint)
           * Linux: DMA-BUF file descriptor (number)
           */
          handle: Buffer | bigint | number
          width: number
          height: number
          format?: PixelFormat // Defaults to 'bgra'
          stride?: number
          modifier?: bigint // Optional DRM format modifier for Linux DMA-BUF
      }
    | {
          type: "buffer"
          /** Raw pixel buffer (e.g., from Electron NativeImage.toBitmap(), defaults to BGRA) */
          data: Uint8Array | Buffer
          width: number
          height: number
          format?: PixelFormat // Defaults to 'bgra'
          stride?: number
      }

export interface SenderOptions {
    /** Stream name visible in Spout, Syphon, or PipeWire receivers */
    name: string
    /** Optional target framerate hint for PipeWire negotiation (default: 60) */
    fps?: number
}

export interface VideoSender {
    readonly name: string
    readonly protocol: "spout" | "syphon" | "pipewire"
    /** Publishes a single frame (zero-copy if gpu-handle, staging upload if buffer) */
    send(frame: FrameInput): void
    /** Releases GPU resources, shared textures, and sender handles */
    destroy(): void
}

export interface ReceivedFrame {
    width: number
    height: number
    format: PixelFormat
    data: Buffer
}

export interface LoopbackReceiver {
    receiveFrame(timeoutMs?: number): ReceivedFrame | null
    destroy(): void
}

interface NativeAddon {
    NativeVideoSender: new (options: { name: string; fps: number }) => VideoSender
    _NativeVideoReceiver: new (senderName: string) => LoopbackReceiver
    protocol: "spout" | "syphon" | "pipewire"
}

let cachedAddon: NativeAddon | null = null

function loadNativeAddon(): NativeAddon {
    if (cachedAddon) return cachedAddon

    const rootDir = path.resolve(__dirname, "..")
    const candidates = [
        path.join(rootDir, "build", "Release", "native_frame_bridge.node"),
        path.join(rootDir, "build", "Debug", "native_frame_bridge.node"),
        path.join(rootDir, "prebuilds", `${process.platform}-${process.arch}`, "native_frame_bridge.node")
    ]

    for (const candidate of candidates) {
        if (fs.existsSync(candidate)) {
            // eslint-disable-next-line @typescript-eslint/no-require-imports
            cachedAddon = require(candidate) as NativeAddon
            return cachedAddon
        }
    }

    throw new Error(`Failed to locate native_frame_bridge.node. Checked:\n${candidates.join("\n")}\n` + `Run "npm run build:native" to compile the native addon.`)
}

export function getExpectedProtocol(platform: NodeJS.Platform = process.platform): "spout" | "syphon" | "pipewire" {
    switch (platform) {
        case "win32":
            return "spout"
        case "darwin":
            return "syphon"
        case "linux":
            return "pipewire"
        default:
            throw new Error(`Unsupported platform: ${platform}`)
    }
}

export function validateSenderOptions(options: SenderOptions): { name: string; fps: number } {
    if (!options || typeof options !== "object") {
        throw new TypeError("SenderOptions must be an object")
    }
    if (typeof options.name !== "string" || options.name.trim().length === 0) {
        throw new TypeError("SenderOptions.name must be a non-empty string")
    }
    const fps = options.fps ?? 60
    if (typeof fps !== "number" || !Number.isInteger(fps) || fps <= 0) {
        throw new RangeError("SenderOptions.fps must be a positive integer")
    }
    return { name: options.name, fps }
}

export function validateFrameInput(frame: FrameInput): void {
    if (!frame || typeof frame !== "object") {
        throw new TypeError("FrameInput must be an object")
    }
    if (frame.type !== "buffer" && frame.type !== "gpu-handle") {
        throw new TypeError(`Invalid frame type: ${String((frame as { type?: unknown }).type)}`)
    }
    if (!Number.isInteger(frame.width) || frame.width <= 0) {
        throw new RangeError("Frame width must be a positive integer")
    }
    if (!Number.isInteger(frame.height) || frame.height <= 0) {
        throw new RangeError("Frame height must be a positive integer")
    }
    if (frame.format !== undefined && frame.format !== "bgra" && frame.format !== "rgba") {
        throw new TypeError(`Unsupported pixel format: ${String(frame.format)}`)
    }

    const minStride = frame.width * 4
    const stride = frame.stride ?? minStride
    if (!Number.isInteger(stride) || stride < minStride) {
        throw new RangeError(`Frame stride (${stride}) must be an integer >= width * 4 (${minStride})`)
    }

    if (frame.type === "buffer") {
        if (!(frame.data instanceof Uint8Array)) {
            throw new TypeError("Buffer frame.data must be a Buffer or Uint8Array")
        }
        const requiredBytes = stride * frame.height
        if (frame.data.byteLength < requiredBytes) {
            throw new RangeError(`Buffer size (${frame.data.byteLength}) is smaller than required (${requiredBytes} bytes for ${frame.width}x${frame.height} with stride ${stride})`)
        }
    } else {
        const h = frame.handle
        if (h === undefined || h === null) {
            throw new TypeError("GPU handle frame requires a handle (Buffer, bigint, or number)")
        }
        if (typeof h === "number") {
            if (!Number.isFinite(h) || h < 0 || !Number.isInteger(h)) {
                throw new RangeError("GPU handle number must be a non-negative integer")
            }
        } else if (typeof h === "bigint") {
            if (h < 0n) {
                throw new RangeError("GPU handle bigint must be non-negative")
            }
        } else if (Buffer.isBuffer(h)) {
            if (h.byteLength !== 4 && h.byteLength !== 8) {
                throw new RangeError("GPU handle Buffer must be 4 or 8 bytes")
            }
        } else {
            throw new TypeError("GPU handle must be a Buffer, bigint, or number")
        }
    }
}

export function createSender(options: SenderOptions): VideoSender {
    const validated = validateSenderOptions(options)
    // Ensure platform is supported
    getExpectedProtocol()

    const addon = loadNativeAddon()
    const nativeSender = new addon.NativeVideoSender(validated)
    let destroyed = false

    return {
        get name() {
            return nativeSender.name
        },
        get protocol() {
            return nativeSender.protocol
        },
        send(frame: FrameInput): void {
            if (destroyed) {
                throw new Error("VideoSender has been destroyed")
            }
            validateFrameInput(frame)
            nativeSender.send(frame)
        },
        destroy(): void {
            if (destroyed) return
            destroyed = true
            nativeSender.destroy()
        }
    }
}

/**
 * Internal helper for automated loopback integration testing.
 */
export function _createLoopbackReceiver(senderName: string): LoopbackReceiver {
    if (typeof senderName !== "string" || senderName.trim().length === 0) {
        throw new TypeError("senderName must be a non-empty string")
    }
    const addon = loadNativeAddon()
    return new addon._NativeVideoReceiver(senderName)
}

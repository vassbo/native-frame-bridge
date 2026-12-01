import { describe, expect, it } from "vitest"
import { _createLoopbackReceiver, createSender, getExpectedProtocol } from "../src/index"

/**
 * Generates a deterministic 256x256 BGRA test pattern:
 * - Top-Left:     Red   (B=0,   G=0,   R=255, A=255)
 * - Top-Right:    Green (B=0,   G=255, R=0,   A=255)
 * - Bottom-Left:  Blue  (B=255, G=0,   R=0,   A=255)
 * - Bottom-Right: Frame counter encoded in channels (B=frameIndex, G=128, R=255-frameIndex, A=255)
 */
function generateTestPattern(width: number, height: number, frameIndex: number): Buffer {
    const buf = Buffer.alloc(width * height * 4)
    const halfW = width >> 1
    const halfH = height >> 1

    for (let y = 0; y < height; y++) {
        for (let x = 0; x < width; x++) {
            const offset = (y * width + x) * 4
            if (y < halfH && x < halfW) {
                buf[offset] = 0
                buf[offset + 1] = 0
                buf[offset + 2] = 255
                buf[offset + 3] = 255
            } else if (y < halfH && x >= halfW) {
                buf[offset] = 0
                buf[offset + 1] = 255
                buf[offset + 2] = 0
                buf[offset + 3] = 255
            } else if (y >= halfH && x < halfW) {
                buf[offset] = 255
                buf[offset + 1] = 0
                buf[offset + 2] = 0
                buf[offset + 3] = 255
            } else {
                buf[offset] = frameIndex & 0xff
                buf[offset + 1] = 128
                buf[offset + 2] = (255 - frameIndex) & 0xff
                buf[offset + 3] = 255
            }
        }
    }
    return buf
}

function assertPixelNear(buf: Buffer, width: number, x: number, y: number, expected: [number, number, number, number], tolerance = 2) {
    const offset = (y * width + x) * 4
    for (let c = 0; c < 4; c++) {
        const actual = buf[offset + c]
        const diff = Math.abs(actual - expected[c])
        expect(diff, `Pixel (${x},${y}) channel ${c}: expected ${expected[c]} ± ${tolerance}, got ${actual}`).toBeLessThanOrEqual(tolerance)
    }
}

describe("native loopback integration", () => {
    it("sends and receives a 256x256 BGRA test pattern within ±2 per channel", () => {
        const streamName = `nfb-loopback-${process.pid}-${Date.now()}`
        const width = 256
        const height = 256
        const frameCounter = 42

        const sender = createSender({ name: streamName, fps: 60 })
        expect(sender.name).toBe(streamName)
        expect(sender.protocol).toBe(getExpectedProtocol())

        const receiver = _createLoopbackReceiver(streamName)

        try {
            const pattern = generateTestPattern(width, height, frameCounter)

            // Publish several frames so receiver can negotiate & latch onto the stream
            let received = null
            for (let i = 0; i < 15 && !received; i++) {
                sender.send({
                    type: "buffer",
                    data: pattern,
                    width,
                    height,
                    format: "bgra"
                })
                received = receiver.receiveFrame(200)
            }

            expect(received).not.toBeNull()
            if (!received) return

            expect(received.width).toBe(width)
            expect(received.height).toBe(height)
            expect(received.data.byteLength).toBe(width * height * 4)

            // Verify all 4 quadrants
            assertPixelNear(received.data, width, 32, 32, [0, 0, 255, 255]) // Top-Left: Red
            assertPixelNear(received.data, width, 192, 32, [0, 255, 0, 255]) // Top-Right: Green
            assertPixelNear(received.data, width, 32, 192, [255, 0, 0, 255]) // Bottom-Left: Blue
            assertPixelNear(received.data, width, 192, 192, [frameCounter, 128, 255 - frameCounter, 255]) // Bottom-Right: Counter
        } finally {
            receiver.destroy()
            sender.destroy()
            // Verify destroy() is idempotent
            sender.destroy()
        }
    })
})

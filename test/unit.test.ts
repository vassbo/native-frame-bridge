import { describe, expect, it } from "vitest"
import { getExpectedProtocol, validateFrameInput, validateSenderOptions, type FrameInput } from "../src/index"

describe("platform protocol routing", () => {
    it("maps win32 to spout", () => {
        expect(getExpectedProtocol("win32")).toBe("spout")
    })

    it("maps darwin to syphon", () => {
        expect(getExpectedProtocol("darwin")).toBe("syphon")
    })

    it("maps linux to pipewire", () => {
        expect(getExpectedProtocol("linux")).toBe("pipewire")
    })

    it("throws on unsupported platform", () => {
        expect(() => getExpectedProtocol("freebsd" as NodeJS.Platform)).toThrow(/Unsupported platform/)
    })
})

describe("validateSenderOptions", () => {
    it("accepts valid options and defaults fps to 60", () => {
        expect(validateSenderOptions({ name: "TestStream" })).toEqual({
            name: "TestStream",
            fps: 60
        })
    })

    it("rejects empty name", () => {
        expect(() => validateSenderOptions({ name: "" })).toThrow(TypeError)
        expect(() => validateSenderOptions({ name: "   " })).toThrow(TypeError)
    })

    it("rejects invalid fps", () => {
        expect(() => validateSenderOptions({ name: "Test", fps: 0 })).toThrow(RangeError)
        expect(() => validateSenderOptions({ name: "Test", fps: -30 })).toThrow(RangeError)
        expect(() => validateSenderOptions({ name: "Test", fps: 59.94 })).toThrow(RangeError)
    })
})

describe("validateFrameInput", () => {
    it("accepts valid buffer frame", () => {
        const data = Buffer.alloc(64 * 64 * 4)
        expect(() =>
            validateFrameInput({
                type: "buffer",
                data,
                width: 64,
                height: 64,
                format: "bgra"
            })
        ).not.toThrow()
    })

    it("rejects zero or negative dimensions", () => {
        const data = Buffer.alloc(16)
        expect(() => validateFrameInput({ type: "buffer", data, width: 0, height: 2 })).toThrow(RangeError)
        expect(() => validateFrameInput({ type: "buffer", data, width: 2, height: -2 })).toThrow(RangeError)
    })

    it("rejects undersized buffer", () => {
        const data = Buffer.alloc(100)
        expect(() => validateFrameInput({ type: "buffer", data, width: 10, height: 10 })).toThrow(RangeError)
    })

    it("rejects invalid stride", () => {
        const data = Buffer.alloc(10 * 10 * 4)
        expect(() => validateFrameInput({ type: "buffer", data, width: 10, height: 10, stride: 20 })).toThrow(RangeError)
    })

    it("rejects invalid pixel format", () => {
        const data = Buffer.alloc(16)
        expect(() =>
            validateFrameInput({
                type: "buffer",
                data,
                width: 2,
                height: 2,
                format: "yuv420" as unknown as "bgra"
            })
        ).toThrow(TypeError)
    })

    it("rejects missing or invalid gpu-handle", () => {
        expect(() =>
            validateFrameInput({
                type: "gpu-handle",
                handle: undefined as unknown as number,
                width: 16,
                height: 16
            })
        ).toThrow(TypeError)

        expect(() =>
            validateFrameInput({
                type: "gpu-handle",
                handle: -1,
                width: 16,
                height: 16
            })
        ).toThrow(RangeError)

        expect(() =>
            validateFrameInput({
                type: "gpu-handle",
                handle: Buffer.alloc(3),
                width: 16,
                height: 16
            })
        ).toThrow(RangeError)
    })

    it("accepts valid gpu-handle variants", () => {
        const validFrames: FrameInput[] = [
            { type: "gpu-handle", handle: 42, width: 16, height: 16 },
            { type: "gpu-handle", handle: 0x1234567890n, width: 16, height: 16 },
            { type: "gpu-handle", handle: Buffer.alloc(8), width: 16, height: 16 }
        ]
        for (const f of validFrames) {
            expect(() => validateFrameInput(f)).not.toThrow()
        }
    })
})

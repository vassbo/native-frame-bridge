"use strict"

const { execFileSync } = require("node:child_process")

function checkPipeWire() {
    try {
        execFileSync("pkg-config", ["--exists", "libpipewire-0.3"], { stdio: "ignore" })
    } catch {
        throw new Error(
            "PipeWire development headers (libpipewire-0.3) not found via pkg-config.\n" +
                "Install them to build from source on Linux:\n" +
                "  Debian/Ubuntu: sudo apt install libpipewire-0.3-dev pkg-config\n" +
                "  Fedora:        sudo dnf install pipewire-devel pkgconf-pkg-config\n" +
                "  Arch:          sudo pacman -S pipewire pkgconf"
        )
    }
}

module.exports = checkPipeWire

if (require.main === module) {
    try {
        checkPipeWire()
    } catch (err) {
        console.error("[native-frame-bridge]", err.message)
        process.exit(1)
    }
}

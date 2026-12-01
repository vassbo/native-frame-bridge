"use strict"

const { execFileSync } = require("node:child_process")
const fs = require("node:fs")
const os = require("node:os")
const path = require("node:path")

const SYPHON_URL = "https://github.com/Syphon/Syphon-Framework/releases/latest/download/Syphon.framework.zip"

function fetchSyphon() {
    const syphonDir = path.resolve(__dirname, "..", "deps", "syphon")
    const frameworkPath = path.join(syphonDir, "Syphon.framework")
    if (fs.existsSync(frameworkPath)) {
        return
    }

    const tmpZip = path.join(os.tmpdir(), `Syphon.framework-${process.pid}.zip`)
    console.log("[native-frame-bridge] Downloading Syphon.framework for macOS...")
    fs.mkdirSync(syphonDir, { recursive: true })

    try {
        execFileSync("curl", ["-fsSL", SYPHON_URL, "-o", tmpZip], { stdio: "inherit" })
        execFileSync("unzip", ["-q", "-o", tmpZip, "-d", syphonDir], { stdio: "inherit" })
    } finally {
        if (fs.existsSync(tmpZip)) {
            fs.unlinkSync(tmpZip)
        }
    }

    if (!fs.existsSync(frameworkPath)) {
        throw new Error("Failed to extract Syphon.framework into deps/syphon/")
    }

    console.log("[native-frame-bridge] Syphon.framework ready.")
}

module.exports = fetchSyphon

if (require.main === module) {
    try {
        fetchSyphon()
    } catch (err) {
        console.error("[native-frame-bridge]", err.message)
        process.exit(1)
    }
}

"use strict"

const { execFileSync } = require("node:child_process")
const fs = require("node:fs")
const os = require("node:os")
const path = require("node:path")

async function findReleaseZipUrl() {
    try {
        const res = await fetch("https://api.github.com/repos/Syphon/Syphon-Framework/releases/latest", {
            headers: { "User-Agent": "native-frame-bridge" }
        })
        if (!res.ok) return null
        const data = await res.json()
        const asset = (data.assets || []).find((a) => a.name && a.name.endsWith(".zip"))
        return asset ? asset.browser_download_url : null
    } catch {
        return null
    }
}

function buildFromSource(syphonDir) {
    const tmpDir = fs.mkdtempSync(path.join(os.tmpdir(), "syphon-src-"))
    try {
        console.log("[native-frame-bridge] Building Syphon.framework from source via xcodebuild...")
        execFileSync("git", ["clone", "--depth", "1", "https://github.com/Syphon/Syphon-Framework.git", tmpDir], { stdio: "inherit" })
        const buildDir = path.join(tmpDir, "build")
        execFileSync("xcodebuild", ["-project", path.join(tmpDir, "Syphon.xcodeproj"), "-scheme", "Syphon", "-configuration", "Release", `CONFIGURATION_BUILD_DIR=${buildDir}`, "CODE_SIGN_IDENTITY=-", "CODE_SIGNING_REQUIRED=NO"], { stdio: "inherit" })
        const builtFramework = path.join(buildDir, "Syphon.framework")
        execFileSync("cp", ["-R", builtFramework, syphonDir], { stdio: "inherit" })
    } finally {
        fs.rmSync(tmpDir, { recursive: true, force: true })
    }
}

async function fetchSyphon() {
    const syphonDir = path.resolve(__dirname, "..", "deps", "syphon")
    const frameworkPath = path.join(syphonDir, "Syphon.framework")
    if (fs.existsSync(frameworkPath)) {
        return
    }

    fs.mkdirSync(syphonDir, { recursive: true })

    const zipUrl = await findReleaseZipUrl()
    if (zipUrl) {
        const tmpZip = path.join(os.tmpdir(), `Syphon.framework-${process.pid}.zip`)
        console.log(`[native-frame-bridge] Downloading Syphon.framework from ${zipUrl}...`)
        try {
            execFileSync("curl", ["-fsSL", zipUrl, "-o", tmpZip], { stdio: "inherit" })
            execFileSync("unzip", ["-q", "-o", tmpZip, "-d", syphonDir], { stdio: "inherit" })
        } finally {
            if (fs.existsSync(tmpZip)) {
                fs.unlinkSync(tmpZip)
            }
        }
    }

    if (!fs.existsSync(frameworkPath)) {
        buildFromSource(syphonDir)
    }

    if (!fs.existsSync(frameworkPath)) {
        throw new Error("Failed to prepare Syphon.framework in deps/syphon/")
    }

    console.log("[native-frame-bridge] Syphon.framework ready.")
}

module.exports = fetchSyphon

if (require.main === module) {
    fetchSyphon().catch((err) => {
        console.error("[native-frame-bridge]", err.message)
        process.exit(1)
    })
}

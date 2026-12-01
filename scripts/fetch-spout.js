"use strict"

const fs = require("node:fs")
const path = require("node:path")

const SPOUT2_REF = "master"
const SPOUT2_FILES = [
    "SPOUTSDK/SpoutDirectX/SpoutDX/SpoutDX.h",
    "SPOUTSDK/SpoutDirectX/SpoutDX/SpoutDX.cpp",
    "SPOUTSDK/SpoutGL/SpoutCommon.h",
    "SPOUTSDK/SpoutGL/SpoutCopy.h",
    "SPOUTSDK/SpoutGL/SpoutCopy.cpp",
    "SPOUTSDK/SpoutGL/SpoutDirectX.h",
    "SPOUTSDK/SpoutGL/SpoutDirectX.cpp",
    "SPOUTSDK/SpoutGL/SpoutFrameCount.h",
    "SPOUTSDK/SpoutGL/SpoutFrameCount.cpp",
    "SPOUTSDK/SpoutGL/SpoutSenderNames.h",
    "SPOUTSDK/SpoutGL/SpoutSenderNames.cpp",
    "SPOUTSDK/SpoutGL/SpoutSharedMemory.h",
    "SPOUTSDK/SpoutGL/SpoutSharedMemory.cpp",
    "SPOUTSDK/SpoutGL/SpoutUtils.h",
    "SPOUTSDK/SpoutGL/SpoutUtils.cpp"
]

async function fetchSpout() {
    const spoutDir = path.resolve(__dirname, "..", "deps", "spout2")
    if (fs.existsSync(path.join(spoutDir, "SpoutDX.cpp"))) {
        return
    }

    console.log("[native-frame-bridge] Downloading Spout2 SDK for Windows...")
    fs.mkdirSync(spoutDir, { recursive: true })

    await Promise.all(
        SPOUT2_FILES.map(async (repoPath) => {
            const url = `https://raw.githubusercontent.com/leadedge/Spout2/${SPOUT2_REF}/${repoPath}`
            const res = await fetch(url)
            if (!res.ok) {
                throw new Error(`Failed to download ${url}: ${res.status} ${res.statusText}`)
            }
            const content = Buffer.from(await res.arrayBuffer())
            fs.writeFileSync(path.join(spoutDir, path.basename(repoPath)), content)
        })
    )

    console.log("[native-frame-bridge] Spout2 SDK ready.")
}

module.exports = fetchSpout

if (require.main === module) {
    fetchSpout().catch((err) => {
        console.error("[native-frame-bridge]", err.message)
        process.exit(1)
    })
}

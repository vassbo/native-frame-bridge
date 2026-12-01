"use strict"

const fetchSpout = require("./fetch-spout")
const fetchSyphon = require("./fetch-syphon")
const checkPipeWire = require("./check-pipewire")

async function main() {
    if (process.platform === "win32") {
        await fetchSpout()
    } else if (process.platform === "darwin") {
        await fetchSyphon()
    } else if (process.platform === "linux") {
        checkPipeWire()
    }
}

main().catch((err) => {
    console.error("[native-frame-bridge] Failed to prepare native dependencies:", err.message)
    process.exit(1)
})

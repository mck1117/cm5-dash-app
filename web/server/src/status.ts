import { execFile } from "node:child_process";
import { readFile, statfs } from "node:fs/promises";
import os from "node:os";
import path from "node:path";

import type { AccessPoint, DiskUsage, InterfaceAddress, Status } from "../../shared/api.ts";
import { readDashConfig } from "./dashConfig.ts";
import type { Settings } from "./settings.ts";

// The same file and format raydash's status page reads (src/sysinfo/system_status.h).
export function parseAccessPoint(text: string): AccessPoint | null {
    const ap: AccessPoint = { ssid: "", psk: "" };
    for (const raw of text.split("\n")) {
        const line = raw.trim();
        if (line === "" || line.startsWith("#")) continue;
        const eq = line.indexOf("=");
        if (eq < 0) continue;
        const key = line.slice(0, eq).trim();
        const value = line.slice(eq + 1).trim();
        if (key === "ssid") ap.ssid = value;
        else if (key === "psk") ap.psk = value;
    }
    return ap.ssid ? ap : null;
}

// IPv4 only, like the dash's status page: these are for typing in.
export function ipv4Addresses(interfaces: NodeJS.Dict<os.NetworkInterfaceInfo[]>): InterfaceAddress[] {
    const result: InterfaceAddress[] = [];
    for (const [name, infos] of Object.entries(interfaces)) {
        for (const info of infos ?? []) {
            if (info.family === "IPv4" && !info.internal) result.push({ name, address: info.address });
        }
    }
    return result;
}

// A log directory not created yet is measured where it will be: its nearest existing ancestor.
export async function diskUsage(dir: string): Promise<DiskUsage | null> {
    for (let probe = path.resolve(dir); ; probe = path.dirname(probe)) {
        try {
            const stats = await statfs(probe);
            return { path: dir, totalBytes: stats.blocks * stats.bsize, availableBytes: stats.bavail * stats.bsize };
        } catch {
            if (probe === path.dirname(probe)) return null;
        }
    }
}

function serviceState(unit: string): Promise<string> {
    return new Promise((resolve) => {
        // is-active exits non-zero for anything but active, and still prints the state
        execFile("systemctl", ["is-active", unit], { timeout: 2000 }, (_error, stdout) => {
            resolve(stdout.trim() || "unknown");
        });
    });
}

export async function readStatus(settings: Settings): Promise<Status> {
    const problems: string[] = [];

    const config = readDashConfig(settings.configValue, settings.resourceRoots);
    if (config.problem) problems.push(config.problem);
    const logDir = settings.logDirOverride ?? config.logDir;

    const accessPoint = await readFile(settings.accessPointFile, "utf8").then(parseAccessPoint, () => null);

    return {
        version: settings.version,
        hostname: os.hostname(),
        addresses: ipv4Addresses(os.networkInterfaces()),
        accessPoint,
        dashService: await serviceState("dash.service"),
        config: config.file,
        logDir,
        logDisk: logDir ? await diskUsage(logDir) : null,
        problems,
    };
}

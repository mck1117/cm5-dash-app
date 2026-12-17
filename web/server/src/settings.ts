import { execFileSync } from "node:child_process";
import path from "node:path";

// Everything the server needs from its environment, in one place. dash.service and
// raydash-web.service both read /etc/default/raydash, so they agree on the config.
export interface Settings {
    host: string;
    port: number;
    wwwDir: string; // the built page
    resourceRoots: string[]; // as raydash searches them
    configValue: string; // RAYDASH_CONFIG
    trackDir: string | null; // where uploaded tracks go: the override directory's tracks/
    logDirOverride: string | null; // RAYDASH_WEB_LOG_DIR, for development
    accessPointFile: string;
    version: string;
}

declare const RAYDASH_WEB_VERSION: string; // defined by build.mjs

// Installed, the package's version: the server is only rebuilt when the web sources change, so the
// version baked in at build time can be older than the package it's in. Otherwise (development),
// the baked-in one.
function version(serverDir: string): string {
    const built = typeof RAYDASH_WEB_VERSION === "string" ? RAYDASH_WEB_VERSION : "dev";
    if (!serverDir.startsWith("/usr/")) return built;
    try {
        const installed = execFileSync("dpkg-query", ["-W", "-f=${Version}", "raydash"], {
            encoding: "utf8",
            stdio: ["ignore", "pipe", "ignore"],
            timeout: 2000,
        }).trim();
        return installed || built;
    } catch {
        return built;
    }
}

export function settingsFromEnv(env: NodeJS.ProcessEnv, serverDir: string): Settings {
    // Installed: /usr/lib/raydash/web/server.js, so /usr/share/raydash is three levels up
    const shareDir = env.RAYDASH_SHARE_DIR ?? path.resolve(serverDir, "../../../share/raydash");

    const roots = [];
    if (env.RAYDASH_OVERRIDE_DIR) roots.push(env.RAYDASH_OVERRIDE_DIR);
    roots.push(shareDir);

    return {
        host: env.RAYDASH_WEB_HOST ?? "0.0.0.0",
        port: Number(env.RAYDASH_WEB_PORT ?? 80),
        wwwDir: env.RAYDASH_WEB_ROOT ?? path.join(shareDir, "web"),
        resourceRoots: roots,
        configValue: env.RAYDASH_CONFIG ?? "",
        trackDir: env.RAYDASH_OVERRIDE_DIR ? path.join(env.RAYDASH_OVERRIDE_DIR, "tracks") : null,
        logDirOverride: env.RAYDASH_WEB_LOG_DIR ?? null,
        accessPointFile: env.RAYDASH_WIFI_AP_FILE ?? "/data/wifi-ap.conf",
        version: version(serverDir),
    };
}

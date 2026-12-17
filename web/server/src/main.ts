import { createServer, type IncomingMessage, type ServerResponse } from "node:http";
import path from "node:path";
import { fileURLToPath } from "node:url";

import type { ApiError, LogList, TrackList } from "../../shared/api.ts";
import { readBody, replaceConfig, resetConfig, sendConfig } from "./config.ts";
import { readDashConfig } from "./dashConfig.ts";
import { deleteLog, listLogs, sendLog, sendLogZip } from "./logs.ts";
import { settingsFromEnv } from "./settings.ts";
import { sendStatic } from "./staticFiles.ts";
import { readStatus } from "./status.ts";
import { deleteTrack, listTracks, reloadIfUsed, saveTrack, sendTrack } from "./tracks.ts";

const settings = settingsFromEnv(process.env, path.dirname(fileURLToPath(import.meta.url)));

function sendJson(res: ServerResponse, body: unknown, status = 200) {
    const json = JSON.stringify(body);
    res.writeHead(status, {
        "Content-Type": "application/json",
        "Content-Length": Buffer.byteLength(json),
        "Cache-Control": "no-store",
    });
    res.end(json);
}

// Re-read on every request: the config (and so log.dir) can change under us, like raydash's hot
// reload, and it's one small file.
function logDir(): string | null {
    return settings.logDirOverride ?? readDashConfig(settings.configValue, settings.resourceRoots).logDir;
}

async function handle(req: IncomingMessage, res: ServerResponse) {
    const url = new URL(req.url ?? "/", "http://localhost");
    const route = url.pathname;

    // DELETE (a log, a track, or the config: a reset) and PUT (a track, or the config) are the only
    // changes anything can make. A page on another
    // site can't send either here: they aren't "simple" requests, so the browser asks first (CORS preflight, an OPTIONS request),
    // and this server never says yes.
    const isLogFile = route.startsWith("/api/logs/");
    const isConfig = route === "/api/config";
    const isTrackFile = route.startsWith("/api/tracks/");
    const allowed = isLogFile
        ? ["GET", "HEAD", "DELETE"]
        : isConfig || isTrackFile
          ? ["GET", "HEAD", "PUT", "DELETE"]
          : ["GET", "HEAD"];
    if (!allowed.includes(req.method ?? "")) {
        res.writeHead(405, { Allow: allowed.join(", ") }).end();
        return;
    }

    if (isTrackFile) {
        const name = decodeURIComponent(route.slice("/api/tracks/".length));
        if (req.method === "GET" || req.method === "HEAD") {
            await sendTrack(settings.trackDir, name, req, res);
            return;
        }
        const remove = req.method === "DELETE";
        const result = remove
            ? await deleteTrack(settings.trackDir, name)
            : await saveTrack(settings.trackDir, name, await readBody(req));
        if (result.status === 204) {
            console.log(`${remove ? "deleted" : "saved"} track ${name} (requested by ${req.socket.remoteAddress ?? "unknown"})`);
            if (!remove) await reloadIfUsed(readDashConfig(settings.configValue, settings.resourceRoots).file, name);
            res.writeHead(204).end();
        } else {
            sendJson(res, { error: result.error ?? "failed" } satisfies ApiError, result.status);
        }
    } else if (route === "/api/tracks") {
        sendJson(res, { tracks: await listTracks(settings.trackDir) } satisfies TrackList);
    } else if (isConfig) {
        const { file } = readDashConfig(settings.configValue, settings.resourceRoots);
        if (req.method === "GET" || req.method === "HEAD") {
            await sendConfig(file, req, res);
            return;
        }
        const reset = req.method === "DELETE";
        const result = reset
            ? await resetConfig(file, settings.resourceRoots)
            : await replaceConfig(file, await readBody(req));
        if (result.status === 204) {
            console.log(`${reset ? "reset" : "replaced"} config ${file} (requested by ${req.socket.remoteAddress ?? "unknown"})`);
            res.writeHead(204).end();
        } else {
            sendJson(res, { error: result.error ?? "failed" } satisfies ApiError, result.status);
        }
    } else if (req.method === "DELETE") {
        const dir = logDir();
        if (!dir) {
            sendJson(res, { error: "not logging" } satisfies ApiError, 404);
            return;
        }
        const name = decodeURIComponent(route.slice("/api/logs/".length));
        const result = await deleteLog(dir, name);
        if (result.status === 204) {
            console.log(`deleted log ${name} (requested by ${req.socket.remoteAddress ?? "unknown"})`);
            res.writeHead(204).end();
        } else {
            sendJson(res, { error: result.error ?? "failed" } satisfies ApiError, result.status);
        }
    } else if (route === "/api/status") {
        sendJson(res, await readStatus(settings));
    } else if (route === "/api/logs") {
        const dir = logDir();
        const body: LogList = { dir, logs: dir ? await listLogs(dir) : [] };
        sendJson(res, body);
    } else if (route.startsWith("/api/logs/")) {
        const dir = logDir();
        if (!dir) {
            res.writeHead(404).end("not logging");
            return;
        }
        const name = decodeURIComponent(route.slice("/api/logs/".length));
        if (url.searchParams.has("zip")) await sendLogZip(dir, name, req, res);
        else await sendLog(dir, name, req, res);
    } else if (route.startsWith("/api/")) {
        res.writeHead(404).end();
    } else {
        await sendStatic(settings.wwwDir, route, req, res);
    }
}

const server = createServer((req, res) => {
    handle(req, res).catch((e: unknown) => {
        console.error(`${req.method} ${req.url}:`, e);
        if (!res.headersSent) res.writeHead(500).end();
        else res.destroy();
    });
});

server.listen(settings.port, settings.host, () => {
    console.log(`raydash-web ${settings.version} on http://${settings.host}:${settings.port}`);
    console.log(`  page: ${settings.wwwDir}`);
    console.log(`  config: ${settings.configValue || "(RAYDASH_CONFIG not set)"} in ${settings.resourceRoots.join(", ")}`);
});

// systemd stops us with SIGTERM: finish quickly rather than wait out open downloads
process.on("SIGTERM", () => {
    server.close();
    server.closeAllConnections();
});

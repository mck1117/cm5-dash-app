import { createReadStream } from "node:fs";
import { mkdir, readdir, readFile, stat, unlink, utimes } from "node:fs/promises";
import type { IncomingMessage, ServerResponse } from "node:http";
import path from "node:path";

import type { TrackFile } from "../../shared/api.ts";
import { writeAtomically } from "./config.ts";
import { parseJsonc } from "./jsonc.ts";

// Listing, downloading, uploading and deleting the tracks in the override directory
// ($RAYDASH_OVERRIDE_DIR/tracks). The packaged ones aren't listed: they can't be changed.
//
// A track's name is its path below that directory, which is also what a config's trackPath says
// to use it: "ridge.csv", or "ridge_new/ridge.csv" for one copied in by hand.

// Names come from the URL: plain path segments only, nothing starting with a dot (so no "..", no
// hidden files), no quotes or control characters (they go in a header).
export function isTrackName(name: string): boolean {
    return name.endsWith(".csv") && name.split("/").every((part) => /^[^.\\"\x00-\x1f][^\\"\x00-\x1f]*$/.test(part));
}

// As raydash reads them (src/laps/track_file.cpp): lines of lat,lon, anything else skipped.
export function hasTrackPoints(text: string): boolean {
    return /^\s*[-+]?(\d+\.?\d*|\.\d+)\s*,\s*[-+]?(\d+\.?\d*|\.\d+)/m.test(text);
}

export async function listTracks(dir: string | null): Promise<TrackFile[]> {
    if (!dir) return [];
    let names: string[];
    try {
        names = await readdir(dir, { recursive: true });
    } catch {
        return [];
    }

    const tracks: TrackFile[] = [];
    for (const name of names.filter(isTrackName)) {
        try {
            const s = await stat(path.join(dir, name));
            if (s.isFile()) tracks.push({ name, sizeBytes: s.size, modified: s.mtime.toISOString() });
        } catch {
            // deleted since readdir
        }
    }
    return tracks.sort((a, b) => a.name.localeCompare(b.name));
}

export async function sendTrack(dir: string | null, name: string, req: IncomingMessage, res: ServerResponse) {
    if (!isTrackName(name)) {
        res.writeHead(400).end("bad track name");
        return;
    }

    let file: string;
    let size: number;
    try {
        if (!dir) throw new Error("no track directory");
        file = path.join(dir, name);
        const s = await stat(file);
        if (!s.isFile()) throw new Error("not a file");
        size = s.size;
    } catch {
        res.writeHead(404).end("no such track");
        return;
    }

    const base = path.basename(name);
    const ascii = base.replace(/[^\x20-\x7e]/g, "_");
    res.writeHead(200, {
        "Content-Type": "text/csv; charset=utf-8",
        "Content-Length": size,
        "Content-Disposition": `attachment; filename="${ascii}"; filename*=UTF-8''${encodeURIComponent(base)}`,
        "Cache-Control": "no-store",
    });
    if (req.method === "HEAD" || size === 0) {
        res.end();
        return;
    }
    createReadStream(file, { end: size - 1 })
        .on("error", () => res.destroy())
        .pipe(res);
}

export interface TrackResult {
    status: 204 | 400 | 404 | 413 | 500;
    error?: string;
}

export async function saveTrack(dir: string | null, name: string, body: Buffer | null): Promise<TrackResult> {
    if (!dir) return { status: 500, error: "no track directory (RAYDASH_OVERRIDE_DIR isn't set)" };
    if (!isTrackName(name)) return { status: 400, error: "bad track name: it needs to end in .csv" };
    if (body === null) return { status: 413, error: "that file is too big to be a track" };
    if (!hasTrackPoints(body.toString("utf8"))) return { status: 400, error: "not a track: no lat,lon lines in it" };

    const file = path.join(dir, name);
    try {
        await mkdir(path.dirname(file), { recursive: true });
        await writeAtomically(file, body);
        return { status: 204 };
    } catch (e) {
        const code = (e as NodeJS.ErrnoException).code;
        return { status: 500, error: `couldn't write ${file}: ${code ?? (e as Error).message}` };
    }
}

export async function deleteTrack(dir: string | null, name: string): Promise<TrackResult> {
    if (!isTrackName(name)) return { status: 400, error: "bad track name" };
    if (!dir) return { status: 404, error: "no such track" };

    try {
        await unlink(path.join(dir, name));
        return { status: 204 };
    } catch (e) {
        const code = (e as NodeJS.ErrnoException).code;
        if (code === "ENOENT") return { status: 404, error: "no such track" };
        return { status: 500, error: `couldn't delete ${name}: ${code ?? (e as Error).message}` };
    }
}

// raydash loads tracks when it loads its config, and only watches the config for changes. So after
// uploading a track the config uses, touch the config: that's what makes the dash pick it up.
export async function reloadIfUsed(configFile: string | null, name: string, now = new Date()) {
    if (!configFile) return;
    try {
        const config = parseJsonc(await readFile(configFile, "utf8")) as { lap_timer?: unknown } | null;
        const timers = [config?.lap_timer ?? []].flat() as ({ trackPath?: unknown } | null)[];
        if (timers.some((t) => t?.trackPath === name)) await utimes(configFile, now, now);
    } catch {
        // no config, or one that doesn't parse: nothing is using the track
    }
}

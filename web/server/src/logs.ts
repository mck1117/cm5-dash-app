import { createReadStream } from "node:fs";
import { readdir, stat, unlink } from "node:fs/promises";
import type { IncomingMessage, ServerResponse } from "node:http";
import path from "node:path";

import type { LogFile } from "../../shared/api.ts";
import { writeZip } from "./zip.ts";

// Log names come from the URL, so only plain file names are accepted: no separators, nothing
// starting with a dot (so no "..", no hidden files), no quotes or control characters (they go in a
// header). Anything else ending in .log is fine, spaces included: people rename logs by hand.
export function isLogName(name: string): boolean {
    return /^[^./\\"\x00-\x1f][^/\\"\x00-\x1f]*\.log$/.test(name);
}

// The logger flushes every second, so a log written to within this long is the one it has open.
// The server's clock, not the browser's: the two needn't agree.
export const RECORDING_WINDOW_MS = 10_000;

export function isRecording(modifiedMs: number, nowMs: number): boolean {
    return nowMs - modifiedMs < RECORDING_WINDOW_MS;
}

export async function listLogs(dir: string, nowMs = Date.now()): Promise<LogFile[]> {
    let names: string[];
    try {
        names = await readdir(dir);
    } catch {
        return [];
    }

    const logs: LogFile[] = [];
    for (const name of names.filter(isLogName)) {
        try {
            const s = await stat(path.join(dir, name));
            if (s.isFile()) {
                logs.push({
                    name,
                    sizeBytes: s.size,
                    modified: s.mtime.toISOString(),
                    recording: isRecording(s.mtimeMs, nowMs),
                });
            }
        } catch {
            // renamed or deleted since readdir (the logger renames its file when the clock steps)
        }
    }
    return logs.sort((a, b) => b.modified.localeCompare(a.modified));
}

// bytes=<start>-<end>, one range, as browsers send when resuming a download. null: serve it all.
export function parseRange(header: string | undefined, size: number): { start: number; end: number } | "invalid" | null {
    if (!header) return null;
    const match = /^bytes=(\d*)-(\d*)$/.exec(header.trim());
    if (!match || (match[1] === "" && match[2] === "")) return "invalid";

    let start: number;
    let end: number;
    if (match[1] === "") {
        // suffix: the last N bytes
        start = Math.max(0, size - Number(match[2]));
        end = size - 1;
    } else {
        start = Number(match[1]);
        end = match[2] === "" ? size - 1 : Math.min(Number(match[2]), size - 1);
    }
    return start <= end && start < size ? { start, end } : "invalid";
}

// The log the dash is writing keeps growing while it downloads: the download is the file as it was
// when the request arrived, Content-Length and all.
export async function sendLog(dir: string, name: string, req: IncomingMessage, res: ServerResponse) {
    if (!isLogName(name)) {
        res.writeHead(400).end("bad log name");
        return;
    }

    const file = path.join(dir, name);
    let size: number;
    try {
        const s = await stat(file);
        if (!s.isFile()) throw new Error("not a file");
        size = s.size;
    } catch {
        res.writeHead(404).end("no such log");
        return;
    }

    const range = parseRange(req.headers.range, size);
    if (range === "invalid") {
        res.writeHead(416, { "Content-Range": `bytes */${size}` }).end();
        return;
    }

    const { start, end } = range ?? { start: 0, end: size - 1 };
    const headers: Record<string, string | number> = {
        "Content-Type": "text/tab-separated-values; charset=utf-8",
        "Content-Disposition": attachment(name),
        "Accept-Ranges": "bytes",
        "Content-Length": Math.max(0, end - start + 1),
    };
    if (range) headers["Content-Range"] = `bytes ${start}-${end}/${size}`;
    res.writeHead(range ? 206 : 200, headers);

    if (size === 0 || req.method === "HEAD") {
        res.end();
        return;
    }
    createReadStream(file, { start, end })
        .on("error", () => res.destroy())
        .pipe(res);
}

export interface DeleteResult {
    status: 204 | 400 | 404 | 409 | 500;
    error?: string;
}

// Deleting the log the dash is writing would only unlink it: the logger keeps writing into the
// nameless file, losing that session, and the space isn't freed until the dash restarts. So the
// recording log is refused, and the page doesn't offer it.
export async function deleteLog(dir: string, name: string, nowMs = Date.now()): Promise<DeleteResult> {
    if (!isLogName(name)) return { status: 400, error: "bad log name" };

    const file = path.join(dir, name);
    try {
        const s = await stat(file);
        if (!s.isFile()) return { status: 404, error: "no such log" };
        if (isRecording(s.mtimeMs, nowMs)) {
            return { status: 409, error: `${name} is being recorded: stop the dash to delete it` };
        }
        await unlink(file);
        return { status: 204 };
    } catch (e) {
        const code = (e as NodeJS.ErrnoException).code;
        if (code === "ENOENT") return { status: 404, error: "no such log" };
        return { status: 500, error: `couldn't delete ${name}: ${code ?? (e as Error).message}` };
    }
}

// The download's file name, in both forms browsers read: a plain one, and RFC 5987's for names
// that aren't ASCII.
function attachment(filename: string): string {
    const ascii = filename.replace(/[^\x20-\x7e]/g, "_");
    return `attachment; filename="${ascii}"; filename*=UTF-8''${encodeURIComponent(filename)}`;
}

// The log as a .zip of just that file, compressed as it's sent (zip.ts). Like sendLog(), a log
// still being written is zipped as it was when the request arrived. No Content-Length (the
// compressed size isn't known until the end) and so no resuming: the plain download has both.
export async function sendLogZip(dir: string, name: string, req: IncomingMessage, res: ServerResponse) {
    if (!isLogName(name)) {
        res.writeHead(400).end("bad log name");
        return;
    }

    const file = path.join(dir, name);
    let size: number;
    let modified: Date;
    try {
        const s = await stat(file);
        if (!s.isFile()) throw new Error("not a file");
        size = s.size;
        modified = s.mtime;
    } catch {
        res.writeHead(404).end("no such log");
        return;
    }

    res.writeHead(200, {
        "Content-Type": "application/zip",
        "Content-Disposition": attachment(name.replace(/\.log$/, ".zip")),
        "Cache-Control": "no-store",
    });
    if (req.method === "HEAD") {
        res.end();
        return;
    }

    try {
        await writeZip({ name, file, size, modified }, res);
    } catch {
        // The browser gave up (or the file went away mid-read): nothing to tell anyone
        res.destroy();
    }
}

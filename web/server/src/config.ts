import { open, readFile, rename, unlink } from "node:fs/promises";
import { createReadStream } from "node:fs";
import { stat } from "node:fs/promises";
import type { IncomingMessage, ServerResponse } from "node:http";
import path from "node:path";

import { findConfig } from "./dashConfig.ts";
import { parseJsonc } from "./jsonc.ts";

// Downloading, replacing and resetting the config the dash runs.

// Far more than any real config, and small enough to hold in memory
export const MAX_CONFIG_BYTES = 4 * 1024 * 1024;

export interface ConfigResult {
    status: 204 | 400 | 404 | 413 | 500;
    error?: string;
}

export async function sendConfig(file: string | null, req: IncomingMessage, res: ServerResponse) {
    let size: number;
    try {
        if (!file) throw new Error("no config");
        const s = await stat(file);
        if (!s.isFile()) throw new Error("not a file");
        size = s.size;
    } catch {
        res.writeHead(404).end("no config");
        return;
    }

    res.writeHead(200, {
        "Content-Type": "application/json",
        "Content-Length": size,
        "Content-Disposition": 'attachment; filename="dash_config.json"',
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

// The request's body, or null if it's over the limit. An oversized body is still read to the end,
// so the browser gets the error response rather than a reset connection.
export async function readBody(req: AsyncIterable<Buffer>, limit = MAX_CONFIG_BYTES): Promise<Buffer | null> {
    const chunks: Buffer[] = [];
    let size = 0;
    for await (const chunk of req) {
        size += chunk.length;
        if (size <= limit) chunks.push(chunk);
    }
    return size <= limit ? Buffer.concat(chunks) : null;
}

// Replaces `file` with `body`, byte for byte (comments and all), if it parses. Only the syntax is
// checked: raydash validates the rest when it reloads, and shows what's wrong on the dash.
// Write, sync, then rename: a power cut or raydash's hot reload sees the old file or the new one,
// never half of one.
export async function replaceConfig(file: string | null, body: Buffer | null): Promise<ConfigResult> {
    if (!file) return { status: 404, error: "no config file to replace" };
    if (body === null) return { status: 413, error: "that file is too big to be a config" };

    let parsed: unknown;
    try {
        parsed = parseJsonc(body.toString("utf8"));
    } catch (e) {
        return { status: 400, error: `not valid JSON: ${(e as Error).message}` };
    }
    if (typeof parsed !== "object" || parsed === null || Array.isArray(parsed)) {
        return { status: 400, error: "not a config: the top level must be an object" };
    }

    try {
        await writeAtomically(file, body);
        return { status: 204 };
    } catch (e) {
        const code = (e as NodeJS.ErrnoException).code;
        return { status: 500, error: `couldn't write ${file}: ${code ?? (e as Error).message}` };
    }
}

// Replaces `file` with the packaged stub (configs/default.json), the same one a new dash starts with.
export async function resetConfig(file: string | null, roots: string[]): Promise<ConfigResult> {
    const source = findConfig("default", roots);
    if (!source) return { status: 500, error: `default config not found in ${roots.join(", ")}` };
    let body: Buffer;
    try {
        body = await readFile(source);
    } catch (e) {
        return { status: 500, error: `couldn't read ${source}: ${(e as Error).message}` };
    }
    return replaceConfig(file, body);
}

export async function writeAtomically(file: string, body: Buffer) {
    const tmp = path.join(path.dirname(file), `.${path.basename(file)}.upload`);
    try {
        const handle = await open(tmp, "w", 0o644);
        try {
            await handle.writeFile(body);
            await handle.sync();
        } finally {
            await handle.close();
        }
        await rename(tmp, file);
    } catch (e) {
        await unlink(tmp).catch(() => {});
        throw e;
    }
}

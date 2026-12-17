import { createReadStream } from "node:fs";
import { stat } from "node:fs/promises";
import type { IncomingMessage, ServerResponse } from "node:http";
import path from "node:path";

const types: Record<string, string> = {
    ".html": "text/html; charset=utf-8",
    ".js": "text/javascript; charset=utf-8",
    ".css": "text/css; charset=utf-8",
    ".svg": "image/svg+xml",
    ".png": "image/png",
    ".ico": "image/x-icon",
    ".json": "application/json",
    ".woff2": "font/woff2",
};

// Whether the browser accepts gzip (every one does; the check is for curl and the like)
export function acceptsGzip(header: string | string[] | undefined): boolean {
    const value = Array.isArray(header) ? header.join(",") : (header ?? "");
    return value.split(",").some((part) => {
        const [coding, ...params] = part.trim().split(";");
        const q = params.map((p) => p.trim()).find((p) => p.startsWith("q="));
        return coding.trim().toLowerCase() === "gzip" && (q === undefined || Number(q.slice(2)) > 0);
    });
}

// The built page. Anything that isn't a file is the app's index.html, so the page owns its own
// routes. Vite names assets by content hash, so those can be cached for good; index.html can't.
// build.mjs leaves a .gz of each text file, sent when the browser accepts gzip.
export async function sendStatic(wwwDir: string, urlPath: string, req: IncomingMessage, res: ServerResponse) {
    const root = path.resolve(wwwDir);
    let file = path.resolve(root, "." + decodeURIComponent(urlPath));
    if (file !== root && !file.startsWith(root + path.sep)) {
        res.writeHead(400).end();
        return;
    }

    let size: number;
    try {
        const s = await stat(file);
        if (!s.isFile()) throw new Error("not a file");
        size = s.size;
    } catch {
        file = path.join(root, "index.html");
        try {
            size = (await stat(file)).size;
        } catch {
            res.writeHead(500, { "Content-Type": "text/plain" }).end(`the page isn't installed (${root})`);
            return;
        }
    }

    const immutable = file.startsWith(path.join(root, "assets") + path.sep);
    const headers: Record<string, string | number> = {
        "Content-Type": types[path.extname(file)] ?? "application/octet-stream",
        "Cache-Control": immutable ? "public, max-age=31536000, immutable" : "no-cache",
        Vary: "Accept-Encoding",
    };

    let body = file;
    if (acceptsGzip(req.headers["accept-encoding"])) {
        try {
            size = (await stat(file + ".gz")).size;
            body = file + ".gz";
            headers["Content-Encoding"] = "gzip";
        } catch {
            // no .gz of this one: send it as it is
        }
    }
    headers["Content-Length"] = size;

    res.writeHead(200, headers);
    if (req.method === "HEAD") {
        res.end();
        return;
    }
    createReadStream(body)
        .on("error", () => res.destroy())
        .pipe(res);
}

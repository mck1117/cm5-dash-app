// Builds the web interface:
//   node build.mjs [outDir]               type-check, then <outDir>/www (the page) and
//                                         <outDir>/server.js (the server, one file, every npm
//                                         dependency bundled in: nothing to install on the Pi)
//   node build.mjs --server-only <outDir> just server.js, for npm run dev:server
//   node build.mjs --tests-only           the server's tests, into dist-test/
//
// outDir defaults to dist/. CMake (web/CMakeLists.txt) passes its build directory.
import { execFileSync } from "node:child_process";
import { readdirSync, readFileSync, statSync, writeFileSync } from "node:fs";
import { constants, gzipSync } from "node:zlib";
import path from "node:path";
import { fileURLToPath } from "node:url";

import { build as esbuild } from "esbuild";
import { build as viteBuild } from "vite";

const webDir = path.dirname(fileURLToPath(import.meta.url));
const args = process.argv.slice(2);
const mode = args[0]?.startsWith("--") ? args.shift() : "--all";
const outDir = path.resolve(args[0] ?? path.join(webDir, mode === "--tests-only" ? "dist-test" : "dist"));

// The same scheme as the package (cmake/cpack_version.cmake): 0.<commits>+g<hash>[.dirty]
function version() {
    const git = (...a) => execFileSync("git", a, { cwd: webDir, encoding: "utf8", stdio: ["ignore", "pipe", "ignore"] }).trim();
    try {
        const v = `0.${git("rev-list", "--count", "HEAD")}+g${git("rev-parse", "--short=7", "HEAD")}`;
        return git("status", "--porcelain", "--untracked-files=no") ? `${v}.dirty` : v;
    } catch {
        return "0";
    }
}

// Node 20 is Debian trixie's, which the image runs the server on
const serverOptions = {
    bundle: true,
    platform: "node",
    format: "esm",
    target: "node20",
    logLevel: "warning",
};

// <file>.gz next to each text file of the page, served instead when the browser takes gzip
// (server/src/staticFiles.ts): React's 220 kB is ~70 kB. Done once here at the best level, not per
// request on the Pi.
function precompress(dir) {
    for (const entry of readdirSync(dir, { recursive: true })) {
        const file = path.join(dir, entry);
        if (!/\.(html|js|css|svg|json)$/.test(file) || !statSync(file).isFile()) continue;
        const gz = gzipSync(readFileSync(file), { level: constants.Z_BEST_COMPRESSION });
        writeFileSync(file + ".gz", gz);
    }
}

async function buildServer(dir) {
    await esbuild({
        ...serverOptions,
        entryPoints: [path.join(webDir, "server/src/main.ts")],
        outfile: path.join(dir, "server.js"),
        define: { RAYDASH_WEB_VERSION: JSON.stringify(version()) },
        // esbuild's ESM output has no require(); a bundled CommonJS dependency may want one
        banner: { js: "import { createRequire } from 'node:module'; const require = createRequire(import.meta.url);" },
    });
}

if (mode === "--tests-only") {
    const testDir = path.join(webDir, "server/test");
    await esbuild({
        ...serverOptions,
        entryPoints: readdirSync(testDir)
            .filter((f) => f.endsWith(".test.ts"))
            .map((f) => path.join(testDir, f)),
        outdir: outDir,
        outExtension: { ".js": ".mjs" },
        external: ["node:*"],
    });
} else if (mode === "--server-only") {
    await buildServer(outDir);
} else {
    execFileSync(path.join(webDir, "node_modules/.bin/tsc"), ["-p", "app"], { cwd: webDir, stdio: "inherit" });
    execFileSync(path.join(webDir, "node_modules/.bin/tsc"), ["-p", "server"], { cwd: webDir, stdio: "inherit" });

    await viteBuild({
        configFile: path.join(webDir, "vite.config.ts"),
        logLevel: "warn",
        build: { outDir: path.join(outDir, "www"), emptyOutDir: true },
    });
    precompress(path.join(outDir, "www"));
    await buildServer(outDir);
    console.log(`raydash-web ${version()} built in ${outDir}`);
}

import { existsSync, readFileSync, statSync } from "node:fs";
import path from "node:path";

import { parseJsonc } from "./jsonc.ts";

// Finds the config the dash runs the way raydash does (src/resources/resources.h): a path is used
// as is; a name is configs/<name>.json in the first resource root that has it.

export function isPath(value: string): boolean {
    return path.isAbsolute(value) || value.startsWith("./") || value.startsWith("../");
}

export function findConfig(value: string, roots: string[]): string | null {
    if (value === "") return null;
    if (isPath(value)) return value;

    for (const root of roots) {
        for (const candidate of [path.join(root, "configs", value + ".json"), path.join(root, "configs", value)]) {
            try {
                if (statSync(candidate).isFile()) return candidate;
            } catch {
                // not in this root
            }
        }
    }
    return null;
}

export interface DashConfig {
    file: string | null;
    logDir: string | null;
    problem: string | null;
}

// `configValue` is RAYDASH_CONFIG. logDir is the config's log.dir, null when it doesn't log.
export function readDashConfig(configValue: string, roots: string[]): DashConfig {
    const file = findConfig(configValue, roots);
    if (!file) {
        return { file: null, logDir: null, problem: `config "${configValue}" not found in ${roots.join(", ")}` };
    }
    if (!existsSync(file)) {
        return { file, logDir: null, problem: `config ${file} doesn't exist` };
    }

    let config: unknown;
    try {
        config = parseJsonc(readFileSync(file, "utf8"));
    } catch (e) {
        return { file, logDir: null, problem: `config ${file}: ${(e as Error).message}` };
    }

    const log = (config as { log?: { dir?: unknown } } | null)?.log;
    if (log === undefined) {
        return { file, logDir: null, problem: null };
    }
    // raydash's default, relative to its working directory: / for dash.service
    const dir = typeof log.dir === "string" ? log.dir : ".";
    return { file, logDir: path.resolve("/", dir), problem: null };
}

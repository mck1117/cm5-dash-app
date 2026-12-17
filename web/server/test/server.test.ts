import assert from "node:assert/strict";
import { existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, statSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import path from "node:path";
import { test } from "node:test";

import { readBody, replaceConfig, resetConfig } from "../src/config.ts";
import { findConfig, readDashConfig } from "../src/dashConfig.ts";
import { parseJsonc } from "../src/jsonc.ts";
import { deleteLog, isLogName, listLogs, parseRange, RECORDING_WINDOW_MS } from "../src/logs.ts";
import { acceptsGzip } from "../src/staticFiles.ts";
import { deleteTrack, isTrackName, listTracks, reloadIfUsed, saveTrack } from "../src/tracks.ts";
import { diskUsage, ipv4Addresses, parseAccessPoint } from "../src/status.ts";

test("jsonc: comments stripped, strings left alone", () => {
    const text = `{
        // a comment
        "url": "http://example.com/a//b", /* block */ "n": 1
    }`;
    assert.deepEqual(parseJsonc(text), { url: "http://example.com/a//b", n: 1 });
    assert.deepEqual(parseJsonc(`{"s": "quote \\" // still string"}`), { s: 'quote " // still string' });
});

test("config: names searched in root order, paths used as is", () => {
    const base = mkdtempSync(path.join(tmpdir(), "raydash-web-"));
    const override = path.join(base, "override");
    const share = path.join(base, "share");
    mkdirSync(path.join(override, "configs"), { recursive: true });
    mkdirSync(path.join(share, "configs"), { recursive: true });
    writeFileSync(path.join(share, "configs/volvo.json"), `{"log": {"dir": "/home/pi/logs/"}}`);
    writeFileSync(path.join(share, "configs/nolog.json"), `{}`);

    assert.equal(findConfig("volvo", [override, share]), path.join(share, "configs/volvo.json"));

    writeFileSync(path.join(override, "configs/volvo.json"), `{"log": {"dir": "logs"}} // relative`);
    assert.equal(findConfig("volvo", [override, share]), path.join(override, "configs/volvo.json"));
    assert.equal(findConfig("/abs/config.json", [override, share]), "/abs/config.json");
    assert.equal(findConfig("missing", [override, share]), null);

    // relative to dash.service's working directory, /
    assert.equal(readDashConfig("volvo", [override, share]).logDir, "/logs");
    assert.equal(readDashConfig("nolog", [override, share]).logDir, null);
    assert.match(readDashConfig("missing", [override, share]).problem ?? "", /not found/);
});

test("access point file: same format as the dash reads", () => {
    assert.deepEqual(parseAccessPoint("# c\nssid = raydash-ab12 \npsk=abcdefgh\ncountry=US\n"), {
        ssid: "raydash-ab12",
        psk: "abcdefgh",
    });
    assert.equal(parseAccessPoint("psk=abcdefgh\n"), null);
});

test("addresses: IPv4 only, no loopback", () => {
    const iface = (address: string, family: "IPv4" | "IPv6", internal = false) => ({
        address,
        family,
        internal,
        netmask: "",
        mac: "",
        cidr: null,
    });
    assert.deepEqual(
        ipv4Addresses({
            lo: [iface("127.0.0.1", "IPv4", true)],
            eth0: [iface("192.168.1.2", "IPv4"), iface("fe80::1", "IPv6")],
            wlan0: [iface("10.42.0.1", "IPv4")],
        }),
        [
            { name: "eth0", address: "192.168.1.2" },
            { name: "wlan0", address: "10.42.0.1" },
        ],
    );
});

test("disk usage: a missing directory is measured at its nearest ancestor", async () => {
    const usage = await diskUsage(path.join(tmpdir(), "raydash-no-such-dir/logs"));
    assert.ok(usage && usage.totalBytes > 0 && usage.availableBytes <= usage.totalBytes);
});

test("log names: only plain .log file names", () => {
    assert.ok(isLogName("2026-09-13T17-50-00Z.log"));
    assert.ok(isLogName("2026-09-13T17-50-00Z-1.log"));
    assert.ok(isLogName("02 Sunday Matthew.log"));
    for (const bad of ["../etc/passwd.log", "a/b.log", "a\\b.log", ".hidden.log", "x.csv", "", "..log", 'a"b.log', "a\nb.log"]) {
        assert.ok(!isLogName(bad), bad);
    }
});

test("logs: listed newest first", async () => {
    const dir = mkdtempSync(path.join(tmpdir(), "raydash-web-logs-"));
    writeFileSync(path.join(dir, "old.log"), "a");
    writeFileSync(path.join(dir, "notes.txt"), "a");
    await new Promise((r) => setTimeout(r, 20));
    writeFileSync(path.join(dir, "new.log"), "abc");

    const logs = await listLogs(dir);
    assert.deepEqual(
        logs.map((l) => [l.name, l.sizeBytes]),
        [
            ["new.log", 3],
            ["old.log", 1],
        ],
    );
    assert.deepEqual(await listLogs(path.join(dir, "missing")), []);
});

test("range: one range, clamped, suffixes, and nonsense rejected", () => {
    assert.equal(parseRange(undefined, 100), null);
    assert.deepEqual(parseRange("bytes=10-", 100), { start: 10, end: 99 });
    assert.deepEqual(parseRange("bytes=10-19", 100), { start: 10, end: 19 });
    assert.deepEqual(parseRange("bytes=90-200", 100), { start: 90, end: 99 });
    assert.deepEqual(parseRange("bytes=-10", 100), { start: 90, end: 99 });
    assert.equal(parseRange("bytes=100-", 100), "invalid");
    assert.equal(parseRange("bytes=5-1", 100), "invalid");
    assert.equal(parseRange("bytes=0-1,5-6", 100), "invalid");
    assert.equal(parseRange("items=0-1", 100), "invalid");
});

test("logs: the one written in the last few seconds is recording", async () => {
    const dir = mkdtempSync(path.join(tmpdir(), "raydash-web-logs-"));
    writeFileSync(path.join(dir, "a.log"), "a");

    assert.equal((await listLogs(dir))[0].recording, true);
    assert.equal((await listLogs(dir, Date.now() + RECORDING_WINDOW_MS + 1000))[0].recording, false);
});

test("delete: old logs go, the recording one and anything else don't", async () => {
    const dir = mkdtempSync(path.join(tmpdir(), "raydash-web-logs-"));
    writeFileSync(path.join(dir, "old.log"), "a");
    writeFileSync(path.join(dir, "notes.txt"), "a");
    const later = Date.now() + RECORDING_WINDOW_MS + 1000;

    // just written: recording
    assert.equal((await deleteLog(dir, "old.log")).status, 409);
    assert.ok(existsSync(path.join(dir, "old.log")));

    assert.equal((await deleteLog(dir, "old.log", later)).status, 204);
    assert.ok(!existsSync(path.join(dir, "old.log")));

    assert.equal((await deleteLog(dir, "old.log", later)).status, 404);
    assert.equal((await deleteLog(dir, "notes.txt", later)).status, 400);
    assert.equal((await deleteLog(dir, "../old.log", later)).status, 400);
    assert.ok(existsSync(path.join(dir, "notes.txt")));
});

test("gzip: taken unless refused", () => {
    assert.ok(acceptsGzip("gzip, deflate, br, zstd"));
    assert.ok(acceptsGzip("br;q=1.0, GZIP;q=0.5"));
    assert.ok(!acceptsGzip("gzip;q=0"));
    assert.ok(!acceptsGzip("br"));
    assert.ok(!acceptsGzip(undefined));
});

test("config upload: replaced as is if it parses, untouched if not", async () => {
    const dir = mkdtempSync(path.join(tmpdir(), "raydash-web-config-"));
    const file = path.join(dir, "dash_config.json");
    writeFileSync(file, "{}");

    for (const bad of ["", "{", "[]", "null"]) {
        assert.equal((await replaceConfig(file, Buffer.from(bad))).status, 400, bad);
    }
    assert.equal((await replaceConfig(file, null)).status, 413);
    assert.equal(readFileSync(file, "utf8"), "{}");

    const good = '// kept\n{"providers": {}}\n';
    assert.equal((await replaceConfig(file, Buffer.from(good))).status, 204);
    assert.equal(readFileSync(file, "utf8"), good);
    assert.deepEqual(readdirSync(dir), ["dash_config.json"]);

    assert.equal((await replaceConfig(null, Buffer.from(good))).status, 404);
    assert.equal((await replaceConfig(path.join(dir, "missing/x.json"), Buffer.from(good))).status, 500);
});

test("config upload: body size limit", async () => {
    async function* body() {
        yield Buffer.from("1234");
        yield Buffer.from("5678");
    }
    assert.equal((await readBody(body(), 8))?.toString(), "12345678");
    assert.equal(await readBody(body(), 7), null);
});

test("config reset: replaced with the packaged default, untouched without one", async () => {
    const dir = mkdtempSync(path.join(tmpdir(), "raydash-web-reset-"));
    const file = path.join(dir, "dash_config.json");
    writeFileSync(file, "mine");

    assert.equal((await resetConfig(file, [dir])).status, 500);
    assert.equal(readFileSync(file, "utf8"), "mine");

    mkdirSync(path.join(dir, "configs"));
    writeFileSync(path.join(dir, "configs/default.json"), "// stub\n{}");
    assert.equal((await resetConfig(file, [dir])).status, 204);
    assert.equal(readFileSync(file, "utf8"), "// stub\n{}");
});

test("track names: .csv files below the track directory, nothing outside it", () => {
    for (const good of ["ridge.csv", "ridge_new/ridge.csv", "Thunderhill West.csv"]) {
        assert.ok(isTrackName(good), good);
    }
    for (const bad of ["../x.csv", "a/../x.csv", "/etc/x.csv", "a//x.csv", ".hidden.csv", "a\\x.csv", "x.json", "", 'a"b.csv']) {
        assert.ok(!isTrackName(bad), bad);
    }
});

test("tracks: upload, list, delete", async () => {
    const dir = mkdtempSync(path.join(tmpdir(), "raydash-web-tracks-"));
    const track = Buffer.from("47.25,-123.19\n47.26,-123.18\n");

    assert.equal((await saveTrack(dir, "b.csv", track)).status, 204);
    assert.equal((await saveTrack(dir, "a/nested.csv", track)).status, 204);
    assert.equal((await saveTrack(dir, "junk.csv", Buffer.from("hello"))).status, 400);
    assert.equal((await saveTrack(dir, "../out.csv", track)).status, 400);
    assert.equal((await saveTrack(dir, "big.csv", null)).status, 413);
    assert.deepEqual(
        (await listTracks(dir)).map((t) => t.name),
        ["a/nested.csv", "b.csv"],
    );

    assert.equal((await deleteTrack(dir, "b.csv")).status, 204);
    assert.equal((await deleteTrack(dir, "b.csv")).status, 404);
    assert.deepEqual(await listTracks(path.join(dir, "missing")), []);
});

test("tracks: uploading one the config uses touches the config", async () => {
    const file = path.join(mkdtempSync(path.join(tmpdir(), "raydash-web-tracks-")), "config.json");
    const when = new Date("2040-01-01T00:00:00Z");

    writeFileSync(file, `{"lap_timer": [{"trackPath": "used.csv"}]} // comment`);
    await reloadIfUsed(file, "other.csv", when);
    assert.notEqual(statSync(file).mtimeMs, when.getTime());
    await reloadIfUsed(file, "used.csv", when);
    assert.equal(statSync(file).mtimeMs, when.getTime());
});

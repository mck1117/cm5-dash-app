import assert from "node:assert/strict";
import { createWriteStream, mkdtempSync, readFileSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import path from "node:path";
import { test } from "node:test";
import { crc32, inflateRawSync } from "node:zlib";

import { writeZip } from "../src/zip.ts";

// Just enough of a zip reader to check what writeZip() makes: the end records lead to the central
// directory, which leads to the entry's data, which must inflate to the original and match the CRC.
function readSingleEntryZip(zip: Buffer): { name: string; data: Buffer; crc: number; zip64: boolean } {
    const eocd = zip.lastIndexOf(Buffer.from([0x50, 0x4b, 0x05, 0x06]));
    assert.ok(eocd >= 0, "end of central directory");
    assert.equal(zip.readUInt16LE(eocd + 10), 1, "one entry");

    let cdOffset = zip.readUInt32LE(eocd + 16);
    let zip64 = false;
    if (cdOffset === 0xffffffff) {
        zip64 = true;
        const locator = eocd - 20;
        assert.equal(zip.readUInt32LE(locator), 0x07064b50, "zip64 locator");
        const record = Number(zip.readBigUInt64LE(locator + 8));
        assert.equal(zip.readUInt32LE(record), 0x06064b50, "zip64 end record");
        cdOffset = Number(zip.readBigUInt64LE(record + 48));
    }

    assert.equal(zip.readUInt32LE(cdOffset), 0x02014b50, "central directory header");
    const crc = zip.readUInt32LE(cdOffset + 16);
    let compressed = zip.readUInt32LE(cdOffset + 20);
    let uncompressed = zip.readUInt32LE(cdOffset + 24);
    const nameLength = zip.readUInt16LE(cdOffset + 28);
    const extraLength = zip.readUInt16LE(cdOffset + 30);
    const localOffset = zip.readUInt32LE(cdOffset + 42);
    const name = zip.toString("utf8", cdOffset + 46, cdOffset + 46 + nameLength);

    if (compressed === 0xffffffff) {
        let p = cdOffset + 46 + nameLength;
        const end = p + extraLength;
        while (p < end) {
            const id = zip.readUInt16LE(p);
            const size = zip.readUInt16LE(p + 2);
            if (id === 0x0001) {
                uncompressed = Number(zip.readBigUInt64LE(p + 4));
                compressed = Number(zip.readBigUInt64LE(p + 12));
            }
            p += 4 + size;
        }
    }

    assert.equal(zip.readUInt32LE(localOffset), 0x04034b50, "local header");
    const dataStart = localOffset + 30 + zip.readUInt16LE(localOffset + 26) + zip.readUInt16LE(localOffset + 28);
    const data = inflateRawSync(zip.subarray(dataStart, dataStart + compressed));
    assert.equal(data.length, uncompressed);

    const descriptor = dataStart + compressed;
    assert.equal(zip.readUInt32LE(descriptor), 0x08074b50, "data descriptor");
    assert.equal(zip.readUInt32LE(descriptor + 4), crc);

    return { name, data, crc, zip64 };
}

async function zipToBuffer(file: string, name: string, size: number, forceZip64 = false): Promise<Buffer> {
    const out = path.join(path.dirname(file), "out.zip");
    await writeZip({ name, file, size, modified: new Date("2026-09-13T17:50:00Z") }, createWriteStream(out), {
        forceZip64,
    });
    return readFileSync(out);
}

const sample = Buffer.from(
    Array.from({ length: 5000 }, (_, i) => `${i * 0.02}\t${(Math.sin(i / 50) * 100).toFixed(1)}\t3000\n`).join(""),
);

for (const forceZip64 of [false, true]) {
    test(`zip${forceZip64 ? "64" : ""}: round-trips a log`, async () => {
        const dir = mkdtempSync(path.join(tmpdir(), "raydash-web-zip-"));
        const file = path.join(dir, "02 Sunday Matthew.log");
        writeFileSync(file, sample);

        const zip = await zipToBuffer(file, "02 Sunday Matthew.log", sample.length, forceZip64);
        const entry = readSingleEntryZip(zip);

        assert.equal(entry.zip64, forceZip64);
        assert.equal(entry.name, "02 Sunday Matthew.log");
        assert.ok(entry.data.equals(sample));
        assert.equal(entry.crc, crc32(sample));
        assert.ok(zip.length < sample.length / 3, "compressed");
    });
}

test("zip: only the size asked for, as of a log still growing", async () => {
    const dir = mkdtempSync(path.join(tmpdir(), "raydash-web-zip-"));
    const file = path.join(dir, "growing.log");
    writeFileSync(file, sample);

    const entry = readSingleEntryZip(await zipToBuffer(file, "growing.log", 1000));
    assert.ok(entry.data.equals(sample.subarray(0, 1000)));
});

test("zip: an empty log", async () => {
    const dir = mkdtempSync(path.join(tmpdir(), "raydash-web-zip-"));
    const file = path.join(dir, "empty.log");
    writeFileSync(file, "");

    const entry = readSingleEntryZip(await zipToBuffer(file, "empty.log", 0));
    assert.equal(entry.data.length, 0);
});

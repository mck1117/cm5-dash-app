import { createReadStream } from "node:fs";
import { Readable, Transform, type Writable } from "node:stream";
import { pipeline } from "node:stream/promises";
import { constants, crc32, createDeflateRaw } from "node:zlib";

// A zip of one file, streamed as it's compressed: nothing is written to disk and the size needn't
// be known in advance. .zip because it's the one archive format every Windows PC opens with
// nothing installed.
//
// The CRC and compressed size aren't known until the data has gone by, so the entry uses a data
// descriptor (general purpose flag bit 3) after the data instead of sizes in its local header.
// Past 4 GB, sizes and offsets need Zip64 records, which every current tool (Windows Explorer
// included) reads.
//
// Deflate level 1, measured on the Pi with a race log: 71 MB/s at 5.1x, against 17 MB/s at 6.7x
// for the default level 6. Over 5 GHz Wi-Fi level 6 would make the Pi's CPU the bottleneck; level 1
// keeps the network the limit, and the dash's own CPU free.
export const ZIP_LEVEL = 1;

const ZIP32_LIMIT = 0xffffffff;
// Deflate can make incompressible data slightly bigger: switch to Zip64 with room to spare
const ZIP64_THRESHOLD = 0xf0000000;

const FLAG_DATA_DESCRIPTOR = 0x0008;
const FLAG_UTF8_NAME = 0x0800;
const METHOD_DEFLATE = 8;
const VERSION_ZIP32 = 20;
const VERSION_ZIP64 = 45;
const MADE_BY_UNIX = 3 << 8;

export interface ZipEntry {
    name: string; // the file's name inside the zip
    file: string; // the file to read
    size: number; // how many bytes of it: a log still being written is zipped as it was
    modified: Date;
}

export interface ZipOptions {
    level?: number;
    forceZip64?: boolean; // for tests: Zip64 records without a 4 GB file
}

// MS-DOS date and time, in local time as zip tools write them (the Pi runs on UTC). Two-second
// resolution; the extended timestamp field below carries the exact time.
function dosDateTime(date: Date): { time: number; date: number } {
    const year = Math.max(1980, date.getFullYear());
    return {
        time: (date.getHours() << 11) | (date.getMinutes() << 5) | Math.floor(date.getSeconds() / 2),
        date: ((year - 1980) << 9) | ((date.getMonth() + 1) << 5) | date.getDate(),
    };
}

// Extended timestamp (0x5455): the modification time as Unix seconds
function timestampField(date: Date): Buffer {
    const b = Buffer.alloc(9);
    b.writeUInt16LE(0x5455, 0);
    b.writeUInt16LE(5, 2);
    b.writeUInt8(1, 4); // flags: modification time present
    b.writeUInt32LE(Math.floor(date.getTime() / 1000) >>> 0, 5);
    return b;
}

// Zip64 extended information (0x0001), holding the fields whose 32-bit slots say 0xFFFFFFFF
function zip64Field(...values: number[]): Buffer {
    const b = Buffer.alloc(4 + values.length * 8);
    b.writeUInt16LE(0x0001, 0);
    b.writeUInt16LE(values.length * 8, 2);
    values.forEach((v, i) => b.writeBigUInt64LE(BigInt(v), 4 + i * 8));
    return b;
}

function localHeader(name: Buffer, modified: Date, zip64: boolean): Buffer {
    // Sizes and CRC are zero here (bit 3): they follow the data. With Zip64, the 0xFFFFFFFF sizes
    // and the (zeroed) Zip64 field tell readers the data descriptor's sizes are 8 bytes each.
    const extra = Buffer.concat([timestampField(modified), ...(zip64 ? [zip64Field(0, 0)] : [])]);
    const { time, date } = dosDateTime(modified);

    const b = Buffer.alloc(30);
    b.writeUInt32LE(0x04034b50, 0);
    b.writeUInt16LE(zip64 ? VERSION_ZIP64 : VERSION_ZIP32, 4);
    b.writeUInt16LE(FLAG_DATA_DESCRIPTOR | FLAG_UTF8_NAME, 6);
    b.writeUInt16LE(METHOD_DEFLATE, 8);
    b.writeUInt16LE(time, 10);
    b.writeUInt16LE(date, 12);
    b.writeUInt32LE(0, 14); // crc
    b.writeUInt32LE(zip64 ? ZIP32_LIMIT : 0, 18); // compressed size
    b.writeUInt32LE(zip64 ? ZIP32_LIMIT : 0, 22); // uncompressed size
    b.writeUInt16LE(name.length, 26);
    b.writeUInt16LE(extra.length, 28);
    return Buffer.concat([b, name, extra]);
}

function dataDescriptor(crc: number, compressed: number, uncompressed: number, zip64: boolean): Buffer {
    const b = Buffer.alloc(zip64 ? 24 : 16);
    b.writeUInt32LE(0x08074b50, 0);
    b.writeUInt32LE(crc, 4);
    if (zip64) {
        b.writeBigUInt64LE(BigInt(compressed), 8);
        b.writeBigUInt64LE(BigInt(uncompressed), 16);
    } else {
        b.writeUInt32LE(compressed, 8);
        b.writeUInt32LE(uncompressed, 12);
    }
    return b;
}

function centralDirectory(
    name: Buffer,
    modified: Date,
    crc: number,
    compressed: number,
    uncompressed: number,
    zip64: boolean,
): Buffer {
    // The one entry's local header is at offset 0, which always fits in 32 bits
    const extra = Buffer.concat([timestampField(modified), ...(zip64 ? [zip64Field(uncompressed, compressed)] : [])]);
    const version = zip64 ? VERSION_ZIP64 : VERSION_ZIP32;
    const { time, date } = dosDateTime(modified);

    const b = Buffer.alloc(46);
    b.writeUInt32LE(0x02014b50, 0);
    b.writeUInt16LE(MADE_BY_UNIX | version, 4);
    b.writeUInt16LE(version, 6);
    b.writeUInt16LE(FLAG_DATA_DESCRIPTOR | FLAG_UTF8_NAME, 8);
    b.writeUInt16LE(METHOD_DEFLATE, 10);
    b.writeUInt16LE(time, 12);
    b.writeUInt16LE(date, 14);
    b.writeUInt32LE(crc, 16);
    b.writeUInt32LE(zip64 ? ZIP32_LIMIT : compressed, 20);
    b.writeUInt32LE(zip64 ? ZIP32_LIMIT : uncompressed, 24);
    b.writeUInt16LE(name.length, 28);
    b.writeUInt16LE(extra.length, 30);
    b.writeUInt16LE(0, 32); // comment length
    b.writeUInt16LE(0, 34); // disk number
    b.writeUInt16LE(0, 36); // internal attributes
    b.writeUInt32LE((0o100644 << 16) >>> 0, 38); // external attributes: a regular file, rw-r--r--
    b.writeUInt32LE(0, 42); // local header offset
    return Buffer.concat([b, name, extra]);
}

function endOfCentralDirectory(cdOffset: number, cdSize: number, zip64: boolean): Buffer {
    const parts: Buffer[] = [];

    if (zip64) {
        const record = Buffer.alloc(56);
        record.writeUInt32LE(0x06064b50, 0);
        record.writeBigUInt64LE(44n, 4); // size of the rest of this record
        record.writeUInt16LE(MADE_BY_UNIX | VERSION_ZIP64, 12);
        record.writeUInt16LE(VERSION_ZIP64, 14);
        record.writeUInt32LE(0, 16); // this disk
        record.writeUInt32LE(0, 20); // disk with the central directory
        record.writeBigUInt64LE(1n, 24); // entries on this disk
        record.writeBigUInt64LE(1n, 32); // entries
        record.writeBigUInt64LE(BigInt(cdSize), 40);
        record.writeBigUInt64LE(BigInt(cdOffset), 48);

        const locator = Buffer.alloc(20);
        locator.writeUInt32LE(0x07064b50, 0);
        locator.writeUInt32LE(0, 4); // disk with the Zip64 record
        locator.writeBigUInt64LE(BigInt(cdOffset + cdSize), 8); // the Zip64 record's offset
        locator.writeUInt32LE(1, 16); // disks
        parts.push(record, locator);
    }

    const end = Buffer.alloc(22);
    end.writeUInt32LE(0x06054b50, 0);
    end.writeUInt16LE(0, 4); // this disk
    end.writeUInt16LE(0, 6); // disk with the central directory
    end.writeUInt16LE(1, 8); // entries on this disk
    end.writeUInt16LE(1, 10); // entries
    end.writeUInt32LE(zip64 ? ZIP32_LIMIT : cdSize, 12);
    end.writeUInt32LE(zip64 ? ZIP32_LIMIT : cdOffset, 16);
    end.writeUInt16LE(0, 20); // comment length
    parts.push(end);

    return Buffer.concat(parts);
}

function writeAsync(dest: Writable, chunk: Buffer): Promise<void> {
    return new Promise((resolve, reject) => {
        dest.write(chunk, (error) => (error ? reject(error) : resolve()));
    });
}

// Writes the whole zip to `dest`, and ends it.
export async function writeZip(entry: ZipEntry, dest: Writable, options: ZipOptions = {}): Promise<void> {
    const zip64 = options.forceZip64 === true || entry.size >= ZIP64_THRESHOLD;
    const name = Buffer.from(entry.name, "utf8");

    const header = localHeader(name, entry.modified, zip64);
    await writeAsync(dest, header);

    let crc = 0;
    let uncompressed = 0;
    let compressed = 0;

    const checksum = new Transform({
        transform(chunk: Buffer, _encoding, callback) {
            crc = crc32(chunk, crc);
            uncompressed += chunk.length;
            callback(null, chunk);
        },
    });
    const count = new Transform({
        transform(chunk: Buffer, _encoding, callback) {
            compressed += chunk.length;
            callback(null, chunk);
        },
    });

    const source = entry.size > 0 ? createReadStream(entry.file, { start: 0, end: entry.size - 1 }) : Readable.from([]);
    await pipeline(
        source,
        checksum,
        createDeflateRaw({ level: options.level ?? ZIP_LEVEL, strategy: constants.Z_DEFAULT_STRATEGY }),
        count,
        dest,
        { end: false },
    );

    const descriptor = dataDescriptor(crc, compressed, uncompressed, zip64);
    const cdOffset = header.length + compressed + descriptor.length;
    const cd = centralDirectory(name, entry.modified, crc, compressed, uncompressed, zip64);

    await writeAsync(dest, Buffer.concat([descriptor, cd, endOfCentralDirectory(cdOffset, cd.length, zip64)]));
    await new Promise<void>((resolve) => dest.end(resolve));
}

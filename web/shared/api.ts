// What the server's /api endpoints return: the contract between server/ and app/.

export interface AccessPoint {
    ssid: string;
    psk: string;
}

export interface DiskUsage {
    path: string; // the log directory, as configured
    totalBytes: number;
    availableBytes: number;
}

export interface InterfaceAddress {
    name: string;
    address: string;
}

export interface Status {
    version: string;
    hostname: string;
    addresses: InterfaceAddress[];
    accessPoint: AccessPoint | null;
    // systemctl is-active dash.service: "active", "activating", "failed", "inactive", ...
    dashService: string;
    config: string | null; // the config file the dash runs, resolved like raydash does
    logDir: string | null; // null: the config doesn't log, or couldn't be read
    logDisk: DiskUsage | null;
    problems: string[]; // anything above that couldn't be worked out, and why
}

export interface LogFile {
    name: string;
    sizeBytes: number;
    modified: string; // ISO 8601
    // Written to in the last few seconds: the dash's current log, which can't be deleted
    recording: boolean;
}

// A track in the override directory
export interface TrackFile {
    name: string; // what a config's trackPath says to use it
    sizeBytes: number;
    modified: string; // ISO 8601
}

export interface TrackList {
    tracks: TrackFile[]; // by name
}

// What a failed request says, as JSON, for the page to show
export interface ApiError {
    error: string;
}

export interface LogList {
    dir: string | null;
    logs: LogFile[]; // newest first
}

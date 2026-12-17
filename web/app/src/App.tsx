import { useRef, useState } from "react";

import type { ApiError, LogFile, LogList, Status, TrackFile, TrackList } from "../../shared/api.ts";
import { formatBytes, formatDate } from "./format.ts";
import { usePolling } from "./usePolling.ts";

export function App() {
    const status = usePolling<Status>("/api/status", 2000);
    const logs = usePolling<LogList>("/api/logs", 5000);
    const tracks = usePolling<TrackList>("/api/tracks", 5000);

    return (
        <main>
            <header>
                <h1>raydash</h1>
                {status.data && <span className="muted">{status.data.version}</span>}
                {status.error && <span className="offline">can't reach the dash: {status.error}</span>}
            </header>
            {status.data ? <StatusCard status={status.data} /> : <section className="card">Loading…</section>}
            <ConfigCard onChanged={status.refresh} />
            <TracksCard tracks={tracks.data} onChanged={tracks.refresh} />
            <LogsCard logs={logs.data} onChanged={logs.refresh} />
        </main>
    );
}

function StatusCard({ status }: { status: Status }) {
    const disk = status.logDisk;
    const used = disk && disk.totalBytes > 0 ? 1 - disk.availableBytes / disk.totalBytes : null;

    return (
        <section className="card">
            <h2>Status</h2>
            <dl>
                <dt>Dash</dt>
                <dd>
                    <span className={`pill ${status.dashService}`}>{status.dashService}</span>
                </dd>

                <dt>Config</dt>
                <dd>{status.config ?? "none"}</dd>

                {status.accessPoint && (
                    <>
                        <dt>Wi-Fi</dt>
                        <dd>
                            {status.accessPoint.ssid} <span className="muted">password</span> {status.accessPoint.psk}
                        </dd>
                    </>
                )}

                <dt>Hostname</dt>
                <dd>
                    {status.hostname} <span className="muted">/</span> {status.hostname}.local
                </dd>

                {status.addresses.map((a) => (
                    <div className="row" key={a.name + a.address}>
                        <dt>{a.name}</dt>
                        <dd>{a.address}</dd>
                    </div>
                ))}

                <dt>Log disk</dt>
                <dd>
                    {disk && used !== null ? (
                        <>
                            {formatBytes(disk.availableBytes)} free of {formatBytes(disk.totalBytes)}
                            <div className="bar">
                                <div
                                    className={used > 0.95 ? "critical" : used > 0.8 ? "warn" : ""}
                                    style={{ width: `${(used * 100).toFixed(1)}%` }}
                                />
                            </div>
                        </>
                    ) : (
                        "not logging"
                    )}
                </dd>
            </dl>
            {status.problems.map((p) => (
                <p className="problem" key={p}>
                    {p}
                </p>
            ))}
        </section>
    );
}

// Uploads `file` as the config, or with null resets it to the default
async function changeConfig(file: File | null): Promise<string | null> {
    const res = await fetch("/api/config", file ? { method: "PUT", body: file } : { method: "DELETE" });
    if (res.ok) return null;
    const body = (await res.json().catch(() => null)) as ApiError | null;
    return body?.error ?? `${res.status} ${res.statusText}`;
}

function ConfigCard({ onChanged }: { onChanged: () => void }) {
    const input = useRef<HTMLInputElement>(null);
    const [busy, setBusy] = useState(false);
    const [result, setResult] = useState<{ ok: boolean; message: string } | null>(null);

    const change = async (file: File | null) => {
        const what = file ? `Replace the dash's config with ${file.name}?` : "Reset the dash's config to the default?";
        if (!window.confirm(`${what}\n\nDownload the current one first if you want to keep it.`)) return;
        setBusy(true);
        setResult(null);
        try {
            const error = await changeConfig(file);
            const done = file ? `Uploaded ${file.name}` : "Config reset to default";
            setResult(error ? { ok: false, message: error } : { ok: true, message: done });
        } catch (e) {
            setResult({ ok: false, message: (e as Error).message });
        } finally {
            setBusy(false);
            onChanged();
        }
    };

    return (
        <section className="card">
            <h2>Config</h2>
            <div className="buttons">
                <a className="button" href="/api/config" download="dash_config.json">
                    Download
                </a>
                <button disabled={busy} onClick={() => input.current?.click()}>
                    Upload
                </button>
                <button className="danger" disabled={busy} onClick={() => void change(null)}>
                    Reset to default
                </button>
                {/* No accept=: some phones grey out .json files with it */}
                <input
                    ref={input}
                    type="file"
                    hidden
                    onChange={(e) => {
                        const file = e.target.files?.[0];
                        e.target.value = ""; // so picking the same file again still fires
                        if (file) void change(file);
                    }}
                />
            </div>
            {result && <p className={result.ok ? "muted" : "problem"}>{result.message}</p>}
        </section>
    );
}

const trackUrl = (name: string) => `/api/tracks/${encodeURIComponent(name)}`;

function TracksCard({ tracks, onChanged }: { tracks: TrackList | null; onChanged: () => void }) {
    const input = useRef<HTMLInputElement>(null);
    const [busy, setBusy] = useState(false);
    const [error, setError] = useState<string | null>(null);

    const request = async (name: string, init: RequestInit) => {
        setBusy(true);
        setError(null);
        try {
            const res = await fetch(trackUrl(name), init);
            if (!res.ok) {
                const body = (await res.json().catch(() => null)) as ApiError | null;
                setError(body?.error ?? `${res.status} ${res.statusText}`);
            }
        } catch (e) {
            setError((e as Error).message);
        } finally {
            setBusy(false);
            onChanged();
        }
    };

    const upload = (file: File) => {
        const exists = tracks?.tracks.some((t) => t.name === file.name);
        if (exists && !window.confirm(`Replace ${file.name}?`)) return;
        void request(file.name, { method: "PUT", body: file });
    };

    const remove = (track: TrackFile) => {
        if (!window.confirm(`Delete ${track.name}?\n\nThis can't be undone.`)) return;
        void request(track.name, { method: "DELETE" });
    };

    return (
        <section className="card">
            <h2>Tracks</h2>
            {error && <p className="problem">{error}</p>}
            {!tracks ? (
                <p>Loading…</p>
            ) : tracks.tracks.length === 0 ? (
                <p className="muted">No uploaded tracks.</p>
            ) : (
                <table>
                    <tbody>
                        {tracks.tracks.map((track) => (
                            <tr key={track.name}>
                                <td>
                                    <a href={trackUrl(track.name)} download>
                                        {track.name}
                                    </a>
                                </td>
                                <td className="muted">{formatDate(track.modified)}</td>
                                <td className="size">{formatBytes(track.sizeBytes)}</td>
                                <td className="actions">
                                    <button className="danger" disabled={busy} onClick={() => remove(track)}>
                                        Delete
                                    </button>
                                </td>
                            </tr>
                        ))}
                    </tbody>
                </table>
            )}
            <div className="buttons below">
                <button disabled={busy} onClick={() => input.current?.click()}>
                    Upload
                </button>
                <input
                    ref={input}
                    type="file"
                    hidden
                    onChange={(e) => {
                        const file = e.target.files?.[0];
                        e.target.value = "";
                        if (file) upload(file);
                    }}
                />
            </div>
        </section>
    );
}

async function deleteLog(log: LogFile): Promise<string | null> {
    const res = await fetch(`/api/logs/${encodeURIComponent(log.name)}`, { method: "DELETE" });
    if (res.ok) return null;
    const body = (await res.json().catch(() => null)) as ApiError | null;
    return body?.error ?? `${res.status} ${res.statusText}`;
}

function LogsCard({ logs, onChanged }: { logs: LogList | null; onChanged: () => void }) {
    const [deleting, setDeleting] = useState<string | null>(null);
    const [error, setError] = useState<string | null>(null);

    const remove = async (log: LogFile) => {
        if (!window.confirm(`Delete ${log.name} (${formatBytes(log.sizeBytes)})?\n\nThis can't be undone.`)) return;
        setDeleting(log.name);
        setError(null);
        try {
            setError(await deleteLog(log));
        } catch (e) {
            setError((e as Error).message);
        } finally {
            setDeleting(null);
            onChanged();
        }
    };

    return (
        <section className="card">
            <h2>Logs</h2>
            {logs?.dir && <p className="muted">{logs.dir}</p>}
            {error && <p className="problem">{error}</p>}
            {!logs ? (
                "Loading…"
            ) : logs.logs.length === 0 ? (
                <p className="muted">No logs yet.</p>
            ) : (
                <table>
                    <tbody>
                        {logs.logs.map((log) => (
                            <tr key={log.name}>
                                <td>
                                    {/* The zip: ~5x smaller over Wi-Fi, and Windows opens it. The raw
                                        file resumes if the connection drops; the zip can't. */}
                                    <a href={`/api/logs/${encodeURIComponent(log.name)}?zip`} download>
                                        {log.name}
                                    </a>
                                    <a className="raw" href={`/api/logs/${encodeURIComponent(log.name)}`} download>
                                        raw
                                    </a>
                                    {log.recording && <span className="pill active">recording</span>}
                                </td>
                                <td className="muted">{formatDate(log.modified)}</td>
                                <td className="size">{formatBytes(log.sizeBytes)}</td>
                                <td className="actions">
                                    {!log.recording && (
                                        <button
                                            className="danger"
                                            disabled={deleting !== null}
                                            onClick={() => void remove(log)}
                                        >
                                            {deleting === log.name ? "Deleting…" : "Delete"}
                                        </button>
                                    )}
                                </td>
                            </tr>
                        ))}
                    </tbody>
                </table>
            )}
        </section>
    );
}

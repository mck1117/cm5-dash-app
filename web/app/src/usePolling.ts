import { useCallback, useEffect, useState } from "react";

export interface Polled<T> {
    data: T | null;
    error: string | null;
    refresh: () => void; // poll now, e.g. after changing something
}

// GETs `url` now and every `intervalMs`, keeping the last good answer through failures: on flaky
// Wi-Fi, a missed poll shouldn't blank the page.
export function usePolling<T>(url: string, intervalMs: number): Polled<T> {
    const [state, setState] = useState<{ data: T | null; error: string | null }>({ data: null, error: null });
    const [generation, setGeneration] = useState(0);
    const refresh = useCallback(() => setGeneration((g) => g + 1), []);

    useEffect(() => {
        let cancelled = false;
        const poll = async () => {
            try {
                const res = await fetch(url, { signal: AbortSignal.timeout(intervalMs * 2) });
                if (!res.ok) throw new Error(`${res.status} ${res.statusText}`);
                const data = (await res.json()) as T;
                if (!cancelled) setState({ data, error: null });
            } catch (e) {
                if (!cancelled) setState((s) => ({ data: s.data, error: (e as Error).message }));
            }
        };
        void poll();
        const timer = setInterval(poll, intervalMs);
        return () => {
            cancelled = true;
            clearInterval(timer);
        };
    }, [url, intervalMs, generation]);

    return { ...state, refresh };
}

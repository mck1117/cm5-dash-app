// raydash reads its configs with comments allowed (nlohmann::json's ignore_comments), so a config
// isn't necessarily valid JSON. Strips // and /* */ comments outside strings, then parses.
export function parseJsonc(text: string): unknown {
    let out = "";
    let i = 0;
    while (i < text.length) {
        const c = text[i];
        if (c === '"') {
            const start = i++;
            while (i < text.length && text[i] !== '"') {
                i += text[i] === "\\" ? 2 : 1;
            }
            out += text.slice(start, ++i);
        } else if (c === "/" && text[i + 1] === "/") {
            while (i < text.length && text[i] !== "\n") i++;
        } else if (c === "/" && text[i + 1] === "*") {
            const end = text.indexOf("*/", i + 2);
            i = end < 0 ? text.length : end + 2;
        } else {
            out += c;
            i++;
        }
    }
    return JSON.parse(out);
}

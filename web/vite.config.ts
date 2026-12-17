import react from "@vitejs/plugin-react";
import { defineConfig } from "vite";

// `npm run dev`: the page with hot reload, its /api calls proxied to a server. That's
// `npm run dev:server` on this machine by default, or a real dash: RAYDASH_WEB_API=http://10.42.0.1
export default defineConfig({
    root: "app",
    plugins: [react()],
    server: {
        proxy: {
            "/api": process.env.RAYDASH_WEB_API ?? "http://localhost:8080",
        },
    },
});

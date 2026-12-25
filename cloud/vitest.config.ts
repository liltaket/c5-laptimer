import { cloudflareTest } from "@cloudflare/vitest-plugin";
import { defineConfig } from "vitest/config";

export default defineConfig({
  plugins: [cloudflareTest({ wrangler: { configPath: "./wrangler.jsonc" }, miniflare: { bindings: { CODES: "only for the tests, only for the tests", OPENING: "only-for-all-the-tests", HISTORY: "open", ROOM: "100" } } })],
  test: { maxWorkers: 2, testTimeout: 30_000 },   // what is slow is the computer, not the server
});

// A server that answers as GitHub Pages does (2026-12-26): a page of ours under a path, with exactly the files that tools/pages-files.mjs
// puts there, and no header of ours. And the browser to look with: Chrome (CHROME: another path), or BROWSER=firefox or webkit, as
// `npx playwright-core install` gets them.
import { readFileSync } from "node:fs";
import { createServer } from "node:http";
import * as browsers from "playwright-core";
import { PAGES } from "../tools/pages-files.mjs";

const TYPES = {html: "text/html; charset=utf-8", js: "application/javascript; charset=utf-8", css: "text/css; charset=utf-8", woff2: "font/woff2", txt: "text/plain; charset=utf-8"};
/** @returns `home`, the page's address, `asked`, every request that has come, and `stop()` */
export async function likePages(folder, port) {
  const origin = `http://127.0.0.1:${port}`, home = `${origin}/c5-laptimer/${folder}/`, base = new URL(home).pathname, asked = [];
  const server = createServer((req, res) => {
    asked.push({method: req.method, url: req.url, referer: req.headers.referer});
    const {pathname, search} = new URL(req.url, origin), name = pathname.startsWith(base) ? pathname.slice(base.length) || "index.html" : "", file = Object.hasOwn(PAGES[folder].files, name) && PAGES[folder].files[name];
    if (`${pathname}/` === base) return res.writeHead(301, {Location: `${home}${search}`}).end();
    if (!file) return res.writeHead(404, {"Content-Type": TYPES.html, "Content-Security-Policy": "default-src 'none'; style-src 'unsafe-inline'; img-src data:; connect-src 'self'"}).end("<title>Site not found</title>");
    res.writeHead(200, {"Content-Type": TYPES[name.split(".").at(-1)], "Cache-Control": "max-age=600", "Access-Control-Allow-Origin": "*"}).end(readFileSync(new URL(`../${file}`, import.meta.url)));
  });
  await new Promise((ok, no) => server.once("error", no).listen(port, "127.0.0.1", ok));
  return {origin, home, asked, stop() { server.closeAllConnections(); server.close(); }};
}
export const kind = process.env.BROWSER ?? "chromium";
export const browse = () => browsers[kind].launch(kind === "chromium" ? {executablePath: process.env.CHROME ?? "/usr/bin/google-chrome"} : {});

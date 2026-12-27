// What lies on GitHub Pages: a folder of the branch gh-pages for each page, and which file of ours each of its files is, byte for byte.
// Used by tools/pages.mjs, which puts it there, and by the pages' tests, which serve the same.
export const PAGES = {
  return: {
    what: "the page that brings people back from Spotify", test: "test/return.mjs",
    files: {"index.html": "return/site/index.html", "return.css": "return/site/return.css", "return.js": "return/site/return.js"},
  },
  pack: {
    what: "the pack report", test: "test/pack.mjs",
    files: {"index.html": "pack/index.html", "report.js": "site/report.js", "pack.js": "site/pack.js", "dom.js": "site/dom.js", "style.css": "site/style.css", "fonts/geist.woff2": "site/fonts/geist.woff2", "fonts/LICENSE.txt": "site/fonts/LICENSE.txt"},
  },
};

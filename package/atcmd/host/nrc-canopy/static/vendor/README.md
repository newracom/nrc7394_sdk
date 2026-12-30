# Vendored scripts

Served from here so that the UI works on a Pi with no Internet access (no CDN at run time).

| file | what | from | sha256 |
|---|---|---|---|
| `d3.v7.min.js` | d3 7.9.0 (ISC License, Copyright 2010-2023 Mike Bostock; the header line is kept in the file) | https://cdnjs.cloudflare.com/ajax/libs/d3/7.9.0/d3.min.js (same bytes as npm `d3@7.9.0/dist/d3.min.js`) | `f2094bbf6141b359722c4fe454eb6c4b0f0e42cc10cc7af921fc158fceb86539` |

To check: `sha256sum static/vendor/d3.v7.min.js`. To update: replace the file, the version and the hash here.

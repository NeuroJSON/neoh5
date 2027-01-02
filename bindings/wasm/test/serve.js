/*
 * A small web server for browser.html: it serves bindings/wasm, with HTTP Range requests and the headers that make a
 * page cross-origin isolated, which threads need.
 *   node serve.js [PORT]             then open the address that it prints
 *   node serve.js 0 CHROME [FILE]    runs the page in a Chrome without a window, with FILE as the file at a URL,
 *                                    prints what the page says, and ends with status 0 if all is good
 * Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
 * SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later
 */
'use strict';
const http = require('http'), fs = require('fs'), os = require('os'), path = require('path');
const { spawn } = require('child_process');
const root = path.join(__dirname, '..'), [port, chrome, file] = process.argv.slice(2);
const types = { '.html': 'text/html; charset=utf-8', '.js': 'text/javascript', '.wasm': 'application/wasm' };

function end(text) {
    console.log(text);
    process.exit(/all good\s*$/.test(text) ? 0 : 1);
}
const server = http.createServer((q, a) => {
    if (q.method === 'POST') {                          // the page's result
        let text = '';
        q.on('data', (d) => (text += d));
        q.on('end', () => {
            a.end();
            if (chrome) browser.kill();
            if (chrome) end(text);
        });
        return;
    }
    const url = q.url.split('?')[0], name = url === '/file' && file ? file : path.join(root, path.normalize('/' + decodeURIComponent(url)));
    const head = { 'Cross-Origin-Opener-Policy': 'same-origin', 'Cross-Origin-Embedder-Policy': 'require-corp', 'Accept-Ranges': 'bytes' };
    fs.readFile(name, (e, b) => {
        if (e) {
            a.writeHead(404);
            return a.end();
        }
        head['Content-Type'] = types[path.extname(name)] || 'application/octet-stream';
        const m = /bytes=(\d+)-(\d*)/.exec(q.headers.range || ''), s = m ? Number(m[1]) : 0;
        const stop = m && m[2] ? Math.min(b.length, Number(m[2]) + 1) : b.length;
        if (m) head['Content-Range'] = 'bytes ' + s + '-' + (stop - 1) + '/' + b.length;
        a.writeHead(m ? 206 : 200, head);
        a.end(b.subarray(s, stop));
    });
});
let browser;
server.listen(Number(port || 8765), '127.0.0.1', () => {
    const url = 'http://localhost:' + server.address().port + '/test/browser.html' + (file ? '#/file' : '');
    if (!chrome) return console.log(url);
    const profile = fs.mkdtempSync(path.join(os.tmpdir(), 'neoh5_chrome_'));
    browser = spawn(chrome, ['--headless=new', '--no-sandbox', '--disable-gpu', '--user-data-dir=' + profile, url], { stdio: 'ignore' });
    browser.on('error', (e) => end(e.message));
    process.on('exit', () => fs.rmSync(profile, { recursive: true, force: true, maxRetries: 5 }));
    setTimeout(() => {
        browser.kill();
        end('no result after a minute');
    }, 60000);
});

// capture.mjs — headless harness for the M0 smoke test.
//
// Loads the built page in Chromium (SwiftShader-backed WebGL2), collects all
// console output and page errors, waits for the render loop to report in, and
// writes a screenshot so the result can be inspected without a GPU.
//
// Exit code 0 only if the wasm module actually reached its render loop.

import { chromium } from 'playwright';
import { writeFileSync } from 'node:fs';

const URL = process.env.SMOKE_URL || 'http://127.0.0.1:8099/smoke.html';
const OUT = process.env.SMOKE_OUT || 'smoke';
const WAIT_MS = Number(process.env.SMOKE_WAIT_MS || 45000);
// Marker printed by the target page once it is running (M0: render loop,
// M1: frame loop).
const MARKER = process.env.SMOKE_MARKER || 'M0 OK';

const transcript = [];
let sawRenderLoop = false;

const browser = await chromium.launch({
    args: [
        '--use-gl=angle',
        '--use-angle=swiftshader',
        '--enable-unsafe-swiftshader',
        '--ignore-gpu-blocklist',
        '--enable-webgl',
        '--disable-gpu-sandbox',
    ],
});

const page = await browser.newPage({ viewport: { width: 1280, height: 800 } });

page.on('console', (msg) => {
    const line = `[${msg.type()}] ${msg.text()}`;
    transcript.push(line);
    // Honour the configured marker, not a hard-coded 'M0 OK'. The old literal
    // made this fast path dead for every target whose marker differs (M4 uses
    // 'M4 RENDER OK'), so success then depended entirely on the DOM poll below.
    if (msg.text().includes(MARKER) || msg.text().includes('entering render loop')) {
        sawRenderLoop = true;
    }
});
page.on('pageerror', (err) => {
    transcript.push(`[pageerror] ${err.message}`);
});
page.on('requestfailed', (req) => {
    transcript.push(`[requestfailed] ${req.url()} ${req.failure()?.errorText ?? ''}`);
});

let navError = null;
try {
    await page.goto(URL, { waitUntil: 'load', timeout: 60000 });
} catch (e) {
    navError = String(e);
    transcript.push(`[navigation] ${navError}`);
}

// The wasm module compiles a large OSG build; give it room. Poll rather than
// sleeping the full budget so a fast success exits early.
//
// Module.print is wired to the page's log panel, not to console, so the
// success marker has to be read out of the DOM as well.
async function pollForRenderLoop() {
    try {
        const domText = await page.evaluate(
            () => document.getElementById('lines')?.textContent ?? '',
        );
        if (domText.includes(MARKER)) {
            sawRenderLoop = true;
            transcript.push(`[dom] found marker "${MARKER}" in the page log`);
        }
    } catch (e) {
        // Page may be navigating; retry on the next tick.
    }
}

const deadline = Date.now() + WAIT_MS;
while (Date.now() < deadline && !sawRenderLoop) {
    await pollForRenderLoop();
    if (sawRenderLoop) break;
    await page.waitForTimeout(500);
}

// Let the module run on past the start marker so periodic heartbeat lines are
// included: M1 reports its integrated state once a second of wall time.
if (sawRenderLoop) {
    await page.waitForTimeout(Number(process.env.SMOKE_SETTLE_MS || 1800));
}

// Capture the page's own log panel verbatim: Module.print goes there rather
// than to console, so this is the real evidence of what the wasm module did.
try {
    const panelText = await page.evaluate(
        () => document.getElementById('lines')?.textContent ?? '',
    );
    writeFileSync(`${OUT}/page-log.txt`, panelText.trim() + '\n');
    transcript.push(`[page-log] ${panelText.trim().split('\n').length} line(s) captured`);
} catch (e) {
    transcript.push(`[page-log] unavailable: ${e}`);
}

await page.screenshot({ path: `${OUT}/screenshot.png`, fullPage: false });

// Pull the GL strings straight from the page as independent evidence.
let glInfo = null;
try {
    glInfo = await page.evaluate(() => {
        const probe = document.createElement('canvas').getContext('webgl2');
        if (!probe) return { webgl2: false };
        const dbg = probe.getExtension('WEBGL_debug_renderer_info');
        return {
            webgl2: true,
            version: probe.getParameter(probe.VERSION),
            vendor: dbg ? probe.getParameter(dbg.UNMASKED_VENDOR_WEBGL) : probe.getParameter(probe.VENDOR),
            renderer: dbg ? probe.getParameter(dbg.UNMASKED_RENDERER_WEBGL) : probe.getParameter(probe.RENDERER),
        };
    });
} catch (e) {
    transcript.push(`[glprobe] ${e}`);
}

writeFileSync(`${OUT}/console.log`, transcript.join('\n') + '\n');
writeFileSync(
    `${OUT}/result.json`,
    JSON.stringify(
        {
            url: URL,
            reachedRenderLoop: sawRenderLoop,
            navigationError: navError,
            webgl2Context: glInfo,
            consoleLines: transcript.length,
        },
        null,
        2,
    ) + '\n',
);

await browser.close();

console.log('---- transcript ----');
console.log(transcript.join('\n'));
console.log('---- summary ----');
console.log(`reachedRenderLoop = ${sawRenderLoop}`);
console.log(`webgl2 = ${JSON.stringify(glInfo)}`);

if (!sawRenderLoop) {
    console.error(`FAILED: the wasm module never printed "${MARKER}"`);
    process.exit(1);
}
console.log(`PASSED: the wasm module reported "${MARKER}"`);

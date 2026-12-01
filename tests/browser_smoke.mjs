import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { mkdtemp, readFile, rm } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { setTimeout as delay } from 'node:timers/promises';

const origin = new URL(process.argv[2]);
assert(origin.protocol === 'http:' && origin.hostname === '127.0.0.1', 'Use a local HTTP preview.');
const chromePath = process.env.CHROME_BIN ?? (process.platform === 'darwin'
  ? '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome' : 'google-chrome');
const profile = await mkdtemp(join(tmpdir(), 'fortis-browser-'));
const chrome = spawn(chromePath, ['--headless', '--no-first-run', '--disable-background-networking',
  '--remote-debugging-port=0', '--user-data-dir=' + profile, 'about:blank'], { stdio: 'ignore' });
let launchError;
chrome.on('error', error => { launchError = error; });
let socket;

async function waitFor(test, label) {
  for (let i = 0; i < 100; ++i) {
    const value = await test();
    if (value) return value;
    await delay(100);
  }
  throw new Error(`Timed out waiting for ${label}`);
}

try {
  const endpoint = await waitFor(async () => {
    if (launchError) throw launchError;
    try {
      const [port] = (await readFile(join(profile, 'DevToolsActivePort'), 'utf8')).split('\n');
      const response = await fetch(`http://127.0.0.1:${port}/json/list`, { signal: AbortSignal.timeout(2000) });
      return (await response.json()).find(target => target.type === 'page')?.webSocketDebuggerUrl;
    } catch {
      return undefined;
    }
  }, 'Chrome DevTools');
  socket = new WebSocket(endpoint);
  await new Promise((resolve, reject) => {
    socket.addEventListener('open', resolve, { once: true });
    socket.addEventListener('error', reject, { once: true });
  });
  let id = 0;
  const waiting = new Map();
  socket.addEventListener('message', ({ data }) => {
    const reply = JSON.parse(data);
    waiting.get(reply.id)?.(reply);
  });
  async function cdp(method, params) {
    const key = ++id;
    let timer;
    try {
      const reply = await new Promise((resolve, reject) => {
        timer = setTimeout(() => reject(new Error(`Chrome command timed out: ${method}`)), 10000);
        waiting.set(key, resolve);
        socket.send(JSON.stringify({ id: key, method, params }));
      });
      if (reply.error) throw new Error(JSON.stringify(reply.error));
      return reply.result;
    } finally {
      clearTimeout(timer);
      waiting.delete(key);
    }
  }
  async function evaluate(expression) {
    const reply = await cdp('Runtime.evaluate', { expression, returnByValue: true });
    if (reply.exceptionDetails) throw new Error(reply.exceptionDetails.exception?.description ?? reply.exceptionDetails.text);
    return reply.result.value;
  }
  const ready = (expression, label) => waitFor(() => evaluate(expression), label);
  async function navigate(path) {
    const url = new URL(path, origin).href;
    await cdp('Page.navigate', { url });
    await ready(`location.href.startsWith(${JSON.stringify(url)}) && document.readyState === "complete"`, path);
  }
  const fits = () => evaluate(`(() => {
    const dialog = document.querySelector('dialog[open]');
    const rect = dialog.getBoundingClientRect();
    const body = dialog.querySelector('.api-dialog-body');
    return rect.left >= 0 && rect.right <= innerWidth + 1 && rect.bottom <= innerHeight + 1 &&
      body.scrollWidth <= body.clientWidth + 1 && dialog.querySelector('button').getBoundingClientRect().bottom <= innerHeight;
  })()`);

  await cdp('Emulation.setDeviceMetricsOverride', { width: 320, height: 568, mobile: true, deviceScaleFactor: 1 });
  await navigate('/news');
  await ready('!!document.querySelector(".api-operation") && !!document.querySelector(".traffic-totals dd")', 'news widgets');
  assert(await evaluate('document.documentElement.scrollWidth <= innerWidth + 1'), 'news page fits 320px');
  await evaluate(`document.querySelector('[data-open-api]').click();
    window.openerButton = document.querySelector('.api-operation');
    openerButton.focus(); openerButton.click();`);
  await ready('!!document.querySelector("dialog[open]")', 'news operation dialog');
  await evaluate(`(() => {
    const schema = document.querySelector('dialog details');
    schema.open = true;
    schema.querySelector('pre').textContent = 'Unbroken'.repeat(500);
    document.querySelector('.api-dialog-body').scrollTop = 10000;
  })()`);
  assert(await fits(), 'a long schema and the Close button fit in a 320px dialog');
  await cdp('Input.dispatchKeyEvent', { type: 'keyDown', key: 'Escape', code: 'Escape', windowsVirtualKeyCode: 27 });
  await cdp('Input.dispatchKeyEvent', { type: 'keyUp', key: 'Escape', code: 'Escape', windowsVirtualKeyCode: 27 });
  await ready('!document.querySelector("dialog[open]") && document.activeElement === openerButton', 'Escape and restored focus');

  await evaluate(`(() => {
    const panel = document.querySelector('[data-service-traffic]');
    const selects = panel.querySelectorAll('select');
    panel.querySelector('details').open = true;
    selects[1].value = '15';
    selects[1].dispatchEvent(new Event('change'));
  })()`);
  await ready('document.querySelectorAll(".traffic-table tbody tr").length === 3 && document.querySelector(".traffic-table tbody").textContent.includes("401")', '15-minute traffic and HTTP errors');
  assert(await evaluate('document.documentElement.scrollWidth <= innerWidth + 1'), 'traffic table scrolls within the page');

  await navigate('/networks');
  await ready('[...document.querySelectorAll(".api-operation")].some(button => button.textContent.includes("/networks/data/{id}"))', 'network preview operation');
  await evaluate(`document.querySelector('[data-open-api]').click();
    [...document.querySelectorAll('.api-operation')].find(button => button.textContent.includes('/networks/data/{id}')).click();`);
  await ready('!!document.querySelector("dialog[open] form input")', 'public request form');
  await evaluate(`const form = document.querySelector('dialog form');
    form.querySelector('input').value = 'eth-mainnet'; form.requestSubmit();`);
  await ready('document.querySelector("dialog form pre:not([hidden])")?.textContent.includes("eth-mainnet")', 'public API result');
  assert(await fits(), 'live response fits the mobile dialog');

  await navigate('/docs');
  await ready('!!document.querySelector("[data-api-try]:not([hidden])")', 'API docs runner');
  await evaluate('document.querySelector("[data-api-try]:not([hidden])").click()');
  await ready('!!document.querySelector("dialog[open]")', 'API docs dialog');
  assert(await fits(), 'API docs use the same responsive dialog');
  console.log('Browser smoke passed: 320px dialog, keyboard focus, traffic buckets, public API runner and /docs.');
} finally {
  socket?.close();
  if (chrome.pid && chrome.exitCode === null && chrome.signalCode === null) {
    const exited = new Promise(resolve => chrome.once('exit', resolve));
    chrome.kill();
    await exited;
  }
  // Chromium helper processes can still write to the profile after the browser exits.
  await rm(profile, { recursive: true, force: true, maxRetries: 5, retryDelay: 100 });
}

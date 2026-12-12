// Soundeet dashboard bridge (view only).
// Runs /tmp/sd_pub on the QNX VM over ssh, reads one JSON line per poll and streams
// it to the browser with Server-Sent Events. It never sends anything to the core.
// Listens on 127.0.0.1 only: the page is for this computer, not the network.
//
//   node dashboard/server.js            then open http://127.0.0.1:8080
// Settings (environment): SOUNDEET_QNX (default qnxuser@192.168.122.10), PORT (8080).
// Optional web relay: with SOUNDEET_RELAY_URL (e.g. https://soundeet.vercel.app) and
// SOUNDEET_PUSH_KEY set (start.sh reads them from the private .env), it also sends the
// recent snapshots to RELAY/api/push once a second, so the web page can show them live.
'use strict';
const http = require('http');
const fs = require('fs');
const path = require('path');
const { spawn } = require('child_process');

const HOST = process.env.SOUNDEET_QNX || 'qnxuser@192.168.122.10';
const PORT = Number(process.env.PORT || 8080);
const KEEP = 160; // snapshots kept for a page that opens late (40 s at 4 a second)
const PAGE = path.join(__dirname, 'index.html');

let history = [];      // recent snapshots, oldest first
let link = { up: false, why: 'starting' };
const clients = new Set();
let child = null, stopping = false;

function send(res, event, data) { res.write(`event: ${event}\ndata: ${JSON.stringify(data)}\n\n`); }
function broadcast(event, data) { for (const res of clients) send(res, event, data); }
function setLink(up, why) {
  if (link.up === up && link.why === why) return;
  link = { up, why };
  broadcast('link', link);
  console.log(`link ${up ? 'up' : 'down'}${why ? ': ' + why : ''}`);
}

function startPublisher() {
  if (stopping) return;
  // ServerAlive: notice a dead VM within ~6 s instead of hanging on a silent socket.
  child = spawn('ssh', ['-o', 'BatchMode=yes', '-o', 'ConnectTimeout=5',
    '-o', 'ServerAliveInterval=2', '-o', 'ServerAliveCountMax=3', HOST, '/tmp/sd_pub'],
    { stdio: ['ignore', 'pipe', 'pipe'] });
  let buf = '', errText = '';
  child.stdout.on('data', (chunk) => {
    buf += chunk;
    let i;
    while ((i = buf.indexOf('\n')) >= 0) {
      const line = buf.slice(0, i); buf = buf.slice(i + 1);
      let snap;
      try { snap = JSON.parse(line); } catch { continue; }
      snap.rx = Date.now();
      history.push(snap);
      if (history.length > KEEP) history.shift();
      setLink(true, '');
      broadcast('snap', snap);
    }
  });
  child.stderr.on('data', (d) => {
    const s = String(d).split('\n').filter((l) => l && !l.startsWith('**')).join(' ');
    if (s) errText = s.slice(0, 200);
  });
  child.on('exit', (code) => {
    child = null;
    if (stopping) return;
    setLink(false, errText || `ssh ended (code ${code}); is the VM up and sd_pub copied to /tmp?`);
    setTimeout(startPublisher, 2000);
  });
}

// ---- optional relay to the web page (view only: it only ever sends snapshots up) ----
const RELAY = (process.env.SOUNDEET_RELAY_URL || '').replace(/\/+$/, '');
const PUSH_KEY = process.env.SOUNDEET_PUSH_KEY || '';
let pushedUpTo = 0, relayOk = null, pushing = false;
async function relayPush() {
  if (!RELAY || !PUSH_KEY || pushing || !link.up || !history.length) return;
  const newest = history[history.length - 1].rx;
  if (newest <= pushedUpTo) return;
  pushing = true;
  try {
    const r = await fetch(`${RELAY}/api/push`, {
      method: 'POST', signal: AbortSignal.timeout(4000),
      headers: { Authorization: `Bearer ${PUSH_KEY}`, 'Content-Type': 'application/json' },
      body: JSON.stringify({ snaps: history.slice(-60) }),
    });
    if (!r.ok) throw new Error(`HTTP ${r.status} ${(await r.text()).slice(0, 120)}`);
    pushedUpTo = newest;
    if (relayOk !== true) console.log(`relay: sending live data to ${RELAY}`);
    relayOk = true;
  } catch (e) {
    if (relayOk !== false) console.log(`relay: cannot send to ${RELAY} (${e.message}); retrying every second`);
    relayOk = false;
  } finally { pushing = false; }
}
if (RELAY && PUSH_KEY) setInterval(relayPush, 1000);

const server = http.createServer((req, res) => {
  const url = req.url.split('?')[0];
  if (url === '/' || url === '/index.html') {
    fs.readFile(PAGE, (err, data) => {
      if (err) { res.writeHead(500); res.end('index.html missing'); return; }
      res.writeHead(200, { 'Content-Type': 'text/html; charset=utf-8', 'Cache-Control': 'no-store' });
      res.end(data);
    });
  } else if (url === '/events') {
    res.writeHead(200, { 'Content-Type': 'text/event-stream', 'Cache-Control': 'no-store', Connection: 'keep-alive' });
    send(res, 'hello', { host: HOST.replace(/^.*@/, ''), link, history });
    clients.add(res);
    const ping = setInterval(() => res.write(': ping\n\n'), 15000);
    req.on('close', () => { clearInterval(ping); clients.delete(res); });
  } else { res.writeHead(404); res.end('not found'); }
});

function stop() {
  if (stopping) return;
  stopping = true;
  // Closing ssh closes sd_pub's stdout on QNX, and sd_pub exits on its next write.
  if (child) child.kill('SIGTERM');
  for (const res of clients) res.end();
  server.close();
  setTimeout(() => process.exit(0), 300);
}
process.on('SIGINT', stop);
process.on('SIGTERM', stop);

server.listen(PORT, '127.0.0.1', () => {
  console.log(`Soundeet dashboard: http://127.0.0.1:${PORT}  (reading ${HOST}, view only)`);
  console.log(RELAY && PUSH_KEY ? `relay to the web page: on (${RELAY})` : 'relay to the web page: off (no SOUNDEET_RELAY_URL / SOUNDEET_PUSH_KEY)');
  startPublisher();
});

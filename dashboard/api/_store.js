// Shared by the two web functions: where the latest snapshots are kept.
// Works with either store Vercel's Marketplace connects:
//   Redis (Redis Cloud)  -> REDIS_URL           (redis:// or rediss://, via the redis package)
//   Upstash for Redis    -> KV_REST_API_URL/TOKEN or UPSTASH_REDIS_REST_URL/TOKEN (REST)
'use strict';
const REDIS_URL = process.env.REDIS_URL;
const REST_URL = process.env.KV_REST_API_URL || process.env.UPSTASH_REDIS_REST_URL;
const REST_TOKEN = process.env.KV_REST_API_TOKEN || process.env.UPSTASH_REDIS_REST_TOKEN;
const KEY = 'soundeet:live';

let clientPromise = null;   // one connection, reused while the function instance lives
function tcpClient() {
  if (!clientPromise) {
    const { createClient } = require('redis');
    const c = createClient({ url: REDIS_URL, socket: { connectTimeout: 4000, reconnectStrategy: false } });
    c.on('error', () => { clientPromise = null; });   // next call reconnects
    clientPromise = c.connect().then(() => c).catch((e) => { clientPromise = null; throw e; });
  }
  return clientPromise;
}

async function redis(cmd) {
  if (REDIS_URL) return (await tcpClient()).sendCommand(cmd);
  if (!REST_URL || !REST_TOKEN) throw new Error('store not configured');
  const r = await fetch(REST_URL, {
    method: 'POST',
    headers: { Authorization: `Bearer ${REST_TOKEN}`, 'Content-Type': 'application/json' },
    body: JSON.stringify(cmd),
  });
  if (!r.ok) throw new Error(`store error ${r.status}`);
  return (await r.json()).result;
}
module.exports = { redis, KEY, configured: () => Boolean(REDIS_URL || (REST_URL && REST_TOKEN)) };

// Shared by the two web functions: a tiny client for Upstash Redis (REST API),
// the store Vercel's Marketplace connects. No packages needed.
'use strict';
const URL_ = process.env.KV_REST_API_URL || process.env.UPSTASH_REDIS_REST_URL;
const TOKEN = process.env.KV_REST_API_TOKEN || process.env.UPSTASH_REDIS_REST_TOKEN;
const KEY = 'soundeet:live';

async function redis(cmd) {
  if (!URL_ || !TOKEN) throw new Error('store not configured');
  const r = await fetch(URL_, {
    method: 'POST',
    headers: { Authorization: `Bearer ${TOKEN}`, 'Content-Type': 'application/json' },
    body: JSON.stringify(cmd),
  });
  if (!r.ok) throw new Error(`store error ${r.status}`);
  return (await r.json()).result;
}
module.exports = { redis, KEY, configured: () => Boolean(URL_ && TOKEN) };

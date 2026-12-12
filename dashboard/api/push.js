// POST /api/push - the dashboard bridge on the ship computer sends its recent
// snapshots here about once a second. Needs the secret push key; anyone else is refused.
// Body: {"snaps":[...]} (sd_pub snapshots with the bridge's receive time "rx").
'use strict';
const crypto = require('crypto');
const { redis, KEY, configured } = require('./_store');

const MAX_SNAPS = 80;          // ~20 s at 4 a second
const EXPIRE_S = 120;          // the live view disappears 2 minutes after the last push

function keyOk(header) {
  const want = process.env.SOUNDEET_PUSH_KEY || '';
  const got = (header || '').replace(/^Bearer\s+/i, '');
  if (want.length < 32 || got.length !== want.length) return false;
  return crypto.timingSafeEqual(Buffer.from(got), Buffer.from(want));
}
const isSnap = (s) => s && typeof s === 'object' && Number.isFinite(s.rx) && typeof s.core === 'boolean'
  && (!s.core || Array.isArray(s.rows));

module.exports = async (req, res) => {
  if (req.method !== 'POST') { res.setHeader('Allow', 'POST'); return res.status(405).json({ error: 'POST only' }); }
  if (!keyOk(req.headers.authorization)) return res.status(401).json({ error: 'wrong or missing push key' });
  if (!configured()) return res.status(503).json({ error: 'store not connected to this project yet' });
  const snaps = req.body && Array.isArray(req.body.snaps) ? req.body.snaps.slice(-MAX_SNAPS) : null;
  if (!snaps || !snaps.length || !snaps.every(isSnap)) return res.status(400).json({ error: 'expected {"snaps":[...]}' });
  const doc = JSON.stringify({ at: Date.now(), snaps });
  if (doc.length > 400000) return res.status(413).json({ error: 'too large' });
  try { await redis(['SET', KEY, doc, 'EX', String(EXPIRE_S)]); } catch (e) { return res.status(502).json({ error: e.message }); }
  res.status(204).end();
};

// GET /api/live - the latest snapshots pushed by the ship computer, and how old they
// are. The page shows them live while fresh, and the recording otherwise. Read only.
'use strict';
const { redis, KEY, configured } = require('./_store');

module.exports = async (req, res) => {
  res.setHeader('Cache-Control', 'no-store');
  if (!configured()) return res.status(200).json({ configured: false, snaps: [] });
  try {
    const doc = await redis(['GET', KEY]);
    if (!doc) return res.status(200).json({ configured: true, snaps: [] });
    const { at, snaps } = JSON.parse(doc);
    res.status(200).json({ configured: true, ageMs: Math.max(0, Date.now() - at), snaps });
  } catch (e) { res.status(200).json({ configured: true, error: 'store unavailable', snaps: [] }); }
};

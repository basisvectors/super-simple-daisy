/* compare_js.js — renders the same scenarios through the C++ engine
 * (tools/render_raw.cpp) and web/kick_engine.js and reports the largest
 * sample difference. Run from tiSuperSimpleKick/:
 *   c++ -std=c++17 -O1 -Itools -I. tools/render_raw.cpp kick_voice.cpp -o /tmp/kick_raw
 *   node tools/compare_js.js /tmp/kick_raw */
const { execFileSync } = require("child_process");
const { KickVoice } = require("../web/kick_engine.js");
const bin = process.argv[2] || "/tmp/kick_raw";
const d = new KickVoice(); d.Init(48000);
const base = d.Defaults(0), alt = d.Defaults(1), alt2 = d.Defaults(2);
const cases = [
  ["defaults 96k", 96000, base, alt, alt2],
  ["defaults 48k", 48000, base, alt, alt2],
  ["drive 0", 96000, [0.3, 0.3, 0.3, 0.4, 0, 0.8], alt, alt2],
  ["full fold", 96000, [0.3, 0.3, 0.3, 0.9, 1, 0.8], alt, alt2],
  ["clip + hpf + tone", 96000, [0.7, 0.4, 0.5, 0.6, 0.6, 0.8], [0.4, 0.7, 0.5, 0.6, 1, 0.5], [0, 0, 0.4, 0.5, 0.5, 0.8]],
  ["gate mode, 5 oct, transient", 96000, [0.5, 0.8, 0.2, 1, 0.3, 0.5], [0.1, 0.2, 0.9, 1, 0.5, 0.9], [1, 1, 0, 1, 1, 0.5]],
];
const trig = [[0, 0], [0.12, 1], [0.5, 0]];
let worst = -Infinity;
for (const [name, sr, p, a, a2] of cases) {
  const sec = 0.9;
  const input = [sr, ...p, ...a, ...a2, sec, trig.length, ...trig.flat()].join(" ");
  const raw = execFileSync(bin, { input, maxBuffer: 1 << 26 });
  const ref = new Float32Array(raw.buffer, raw.byteOffset, raw.length / 4);
  const v = new KickVoice(); v.Init(sr);
  const total = Math.floor(sec * sr), glen = Math.floor(0.15 * sr);
  let prev = false, maxd = 0, at = 0, peak = 0, se = 0, ss = 0;
  const out = new Float32Array(ref.length);
  for (let s = 0, k = 0; s < total; s += 32) {
    let g = false, acc = false;
    for (const [t, ac] of trig) { const st = Math.floor(t * sr); if (s >= st && s < st + glen) { g = true; acc = !!ac; } }
    v.SetControls({ p, alt: a, alt2: a2, note: 36, gate: g, gate_on: g && !prev, gate_off: !g && prev, accent: acc });
    prev = g;
    for (let i = 0; i < 32; i++, k++) out[k] = v.Process();
  }
  for (let i = 0; i < ref.length; i++) {
    const e = Math.abs(out[i] - ref[i]);
    if (e > maxd) { maxd = e; at = i; }
    peak = Math.max(peak, Math.abs(ref[i]));
    se += e * e; ss += ref[i] * ref[i];
  }
  /* float32 vs double rounding is amplified by the fold and clip gain, so a
   * single sample can differ by ~1e-3; the whole-render error must sit far
   * below the signal. A porting slip shows up as -20 dB or worse. */
  const errDb = 10 * Math.log10(se / ss);
  worst = Math.max(worst, errDb);
  console.log(`${name.padEnd(30)} peak ${peak.toFixed(3)}  max diff ${maxd.toExponential(2)} at ${(at / sr * 1000).toFixed(1)} ms  error ${errDb.toFixed(1)} dB`);
}
console.log(worst < -50 ? 'MATCH' : 'MISMATCH');
process.exit(worst < -50 ? 0 : 1);

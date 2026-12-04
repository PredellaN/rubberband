#!/usr/bin/env python3
import json
import sys
from pathlib import Path

def fmt_time(sec):
    m = int(sec // 60)
    s = sec - m * 60
    return f"{m:02d}:{s:05.2f}"

def main():
    if len(sys.argv) < 4:
        print("Usage: generate_report.py <out.html> <perf.json> <diff_active.json> [diff_second.json]", file=sys.stderr)
        sys.exit(1)

    out_html = Path(sys.argv[1])
    perf = json.loads(Path(sys.argv[2]).read_text())
    diff0 = json.loads(Path(sys.argv[3]).read_text())
    diff01 = json.loads(Path(sys.argv[4]).read_text()) if len(sys.argv) >= 5 else diff0

    data_blob = json.dumps({
        "perf": perf,
        "diff0": diff0,
        "diff01": diff01,
        "single": len(sys.argv) < 5,
    })

    html = f"""<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<title>Rubber Band R3 Short — Performance &amp; Audio Quality Report</title>
<style>
  :root {{
    --bg: #0f1117;
    --card: #171a23;
    --border: #262b38;
    --text: #e6e8ef;
    --muted: #9aa3b2;
    --accent: #38bdf8;
    --amber: #f59e0b;
    --green: #34d399;
    --red: #f87171;
  }}
  * {{ box-sizing: border-box; }}
  body {{
    margin: 0; padding: 24px;
    background: var(--bg); color: var(--text);
    font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif;
    line-height: 1.5;
  }}
  h1, h2, h3 {{ margin: 0 0 12px 0; font-weight: 600; }}
  h1 {{ font-size: 22px; }}
  h2 {{ font-size: 16px; color: var(--accent); margin-top: 24px; }}
  .sub {{ color: var(--muted); font-size: 13px; margin-bottom: 20px; }}
  .grid {{ display: grid; grid-template-columns: repeat(auto-fit, minmax(210px, 1fr)); gap: 14px; margin-bottom: 20px; }}
  .card {{
    background: var(--card); border: 1px solid var(--border);
    border-radius: 10px; padding: 16px;
  }}
  .kpi-label {{ font-size: 12px; color: var(--muted); text-transform: uppercase; letter-spacing: .04em; }}
  .kpi-val {{ font-size: 24px; font-weight: 700; margin-top: 4px; }}
  .kpi-sub {{ font-size: 12px; color: var(--muted); margin-top: 2px; }}
  table {{ width: 100%; border-collapse: collapse; font-size: 13px; }}
  th, td {{ padding: 8px 10px; border-bottom: 1px solid var(--border); text-align: right; }}
  th:first-child, td:first-child {{ text-align: left; }}
  th {{ color: var(--muted); font-weight: 600; }}
  .tag {{
    display: inline-block; padding: 2px 8px; border-radius: 999px; font-size: 11px; font-weight: 600;
  }}
  .t-base {{ background: #262b38; color: #cbd5e1; }}
  .t-r0 {{ background: rgba(56,189,248,.15); color: var(--accent); }}
  .t-r1 {{ background: rgba(245,158,11,.15); color: var(--amber); }}
  canvas {{ width: 100%; display: block; background: #10131a; border-radius: 8px; border: 1px solid var(--border); }}
  .legend {{ display: flex; gap: 18px; font-size: 12px; color: var(--muted); margin-bottom: 8px; align-items: center; }}
  .dot {{ width: 10px; height: 10px; border-radius: 2px; display: inline-block; margin-right: 6px; }}
  .two-col {{ display: grid; grid-template-columns: 1fr 1fr; gap: 16px; }}
  @media (max-width: 900px) {{ .two-col {{ grid-template-columns: 1fr; }} }}
  #tooltip {{
    position: fixed; pointer-events: none; display: none;
    background: rgba(15,17,23,.95); border: 1px solid var(--border);
    padding: 8px 10px; border-radius: 6px; font-size: 12px; color: var(--text);
    box-shadow: 0 8px 24px rgba(0,0,0,.4);
  }}
</style>
</head>
<body>
  <h1>Rubber Band R3 Short Window — Performance &amp; Quality Report</h1>
  <div class="sub">Mixxx Real-Time Simulation (+8% tempo, keylock, 48 kHz stereo) &bull; Reference: <code>bench-baseline</code></div>

  <div class="grid" id="kpis"></div>

  <h2>1. Real-Time Performance Across Levels</h2>
  <div class="card">
    <table id="perf-table">
      <thead>
        <tr>
          <th>Level</th><th>Buf</th><th>Avg CPU</th><th>RTF</th><th>Speedup</th>
          <th>p50</th><th>p95</th><th>Max Spike</th><th>Max RAM</th><th>Misses</th>
        </tr>
      </thead>
      <tbody></tbody>
    </table>
  </div>

  <h2>2. Quantitative Audio Quality vs. Baseline</h2>
  <div class="two-col">
    <div class="card">
      <h3>Overall Waveform Fidelity</h3>
      <table id="qual-table">
        <thead>
          <tr><th>Level</th><th>SNR (dB)</th><th>RMS Diff</th><th>Max Abs Diff</th></tr>
        </thead>
        <tbody></tbody>
      </table>
    </div>
    <div class="card">
      <h3>Spectral Magnitude Error by Frequency Band</h3>
      <table id="band-table">
        <thead>
          <tr><th>Frequency Band</th><th>opt-risk-0</th><th>opt-risk-0-1</th></tr>
        </thead>
        <tbody></tbody>
      </table>
    </div>
  </div>

  <h2>3. Waveform &amp; Difference Timeline (Where Changes Occur)</h2>
  <div class="card">
    <div class="legend">
      <span><span class="dot" style="background:#64748b"></span>Baseline Waveform Peak</span>
      <span><span class="dot" style="background:#38bdf8"></span>opt-risk-0 Diff RMS (dBFS)</span>
      <span><span class="dot" style="background:#f59e0b"></span>opt-risk-0-1 Diff RMS (dBFS)</span>
      <span style="margin-left:auto">Hover over chart to inspect timestamp &amp; dBFS error</span>
    </div>
    <canvas id="waveCanvas" width="1200" height="320"></canvas>
  </div>

  <h2>4. Top 10 Highest-Difference Timestamps</h2>
  <div class="two-col">
    <div class="card">
      <h3>opt-risk-0 vs. Baseline</h3>
      <table id="peaks0"><thead><tr><th>Time</th><th>Diff RMS</th><th>Diff Max</th></tr></thead><tbody></tbody></table>
    </div>
    <div class="card">
      <h3>opt-risk-0-1 vs. Baseline</h3>
      <table id="peaks01"><thead><tr><th>Time</th><th>Diff RMS</th><th>Diff Max</th></tr></thead><tbody></tbody></table>
    </div>
  </div>

  <div id="tooltip"></div>

<script>
const DATA = {data_blob};

function fmtTime(sec) {{
  const m = Math.floor(sec / 60);
  const s = (sec - m * 60).toFixed(2).padStart(5, '0');
  return `${{String(m).padStart(2,'0')}}:${{s}}`;
}}

// Smooth red (#f87171) -> amber (#f59e0b) -> green (#34d399) color ramp for t in [0, 1]
function scoreColor(t) {{
  const c = Math.max(0, Math.min(1, t));
  let r, g, b;
  if (c < 0.5) {{
    const k = c * 2;
    r = Math.round(248 + (245 - 248) * k);
    g = Math.round(113 + (158 - 113) * k);
    b = Math.round(113 + (11 - 113) * k);
  }} else {{
    const k = (c - 0.5) * 2;
    r = Math.round(245 + (52 - 245) * k);
    g = Math.round(158 + (211 - 158) * k);
    b = Math.round(11 + (153 - 11) * k);
  }}
  return `rgb(${{r}},${{g}},${{b}})`;
}}
const lsdScore = (v) => 1 - (v - 0.5) / 5.5;    // <=0.5 dB (green) -> 6.0+ dB (red)
const corrScore = (v) => (v - 0.90) / 0.10;     // <=0.90 (red) -> 1.00 (green)
const snrScore = (v) => (v - 0) / 60;         // 0 dB (red) -> 60+ dB (green)
const rmsScore = (v) => (-v - 10) / 70;       // -10 dBFS (red) -> -80+ dBFS (green)
const maxDiffScore = (v) => (-v - 0) / 60;    // 0 dBFS (red) -> -60+ dBFS (green)
const cpuScore = (v) => 1 - (v - 1.5) / 10;   // <=1.5% (green) -> 11.5%+ (red)
const spdScore = (v) => (v - 0.8) / 2.2;      // <=0.8x (red) -> 3.0x+ (green)

function tagFor(lvl) {{
  if (lvl === 'bench-baseline' || lvl === 'upstream/default' || lvl === 'r3') return `<span class="tag t-base">${{lvl}}</span>`;
  if (lvl === 'opt-risk-0' || lvl === 'r3-short' || lvl === 'default') return `<span class="tag t-r0">${{lvl}}</span>`;
  return `<span class="tag t-r1">${{lvl}}</span>`;
}}

const baselineRow = DATA.perf.find(r => r.level === 'upstream/default' || r.level === 'bench-baseline' || r.level === 'r3') || DATA.perf[0];
const activeRows = DATA.perf.filter(r => r.level !== baselineRow.level);
const activeLabel = activeRows.length ? activeRows[0].level : 'active';
const r0_256 = activeRows.find(r => r.buf === 256) || activeRows[0] || baselineRow;
const r0_512 = activeRows.find(r => r.buf === 512) || activeRows[activeRows.length - 1] || baselineRow;
const hasPerceptual = typeof DATA.diff0.bark_lsd_db === 'number';
document.getElementById('kpis').innerHTML = `
  <div class="card">
    <div class="kpi-label">${{activeLabel}} Speedup (256 buf)</div>
    <div class="kpi-val" style="color:${{scoreColor(spdScore(r0_256.speedup))}}">${{r0_256.speedup.toFixed(2)}}x</div>
    <div class="kpi-sub">${{r0_256.avg_cpu_pct.toFixed(2)}}% CPU &bull; ${{r0_256.rtf.toFixed(1)}}x RTF</div>
  </div>
  <div class="card">
    <div class="kpi-label">${{activeLabel}} Speedup (512 buf)</div>
    <div class="kpi-val" style="color:${{scoreColor(spdScore(r0_512.speedup))}}">${{r0_512.speedup.toFixed(2)}}x</div>
    <div class="kpi-sub">${{r0_512.avg_cpu_pct.toFixed(2)}}% CPU &bull; ${{r0_512.rtf.toFixed(1)}}x RTF</div>
  </div>
  ${{hasPerceptual ? `
  <div class="card">
    <div class="kpi-label">Bark Log-Spectral Dist</div>
    <div class="kpi-val" style="color:${{scoreColor(lsdScore(DATA.diff0.bark_lsd_db))}}">${{DATA.diff0.bark_lsd_db.toFixed(2)}} dB</div>
    <div class="kpi-sub" style="color:${{scoreColor(corrScore(DATA.diff0.spectral_corr))}}">Spectral Corr: ${{DATA.diff0.spectral_corr.toFixed(4)}}</div>
  </div>
  <div class="card">
    <div class="kpi-label">Envelope Corr (5 ms)</div>
    <div class="kpi-val" style="color:${{scoreColor(corrScore(DATA.diff0.env_corr))}}">${{DATA.diff0.env_corr.toFixed(4)}}</div>
    <div class="kpi-sub" style="color:${{scoreColor(lsdScore(DATA.diff0.env_diff_db))}}">Env Diff: ${{DATA.diff0.env_diff_db.toFixed(2)}} dB (lag ${{DATA.diff0.env_lag_ms.toFixed(1)}} ms)</div>
  </div>
  ` : ''}}
  <div class="card">
    <div class="kpi-label">${{activeLabel}} Audio SNR</div>
    <div class="kpi-val" style="color:${{scoreColor(snrScore(DATA.diff0.snr_db))}}">${{DATA.diff0.snr_db.toFixed(1)}} dB</div>
    <div class="kpi-sub" style="color:${{scoreColor(rmsScore(DATA.diff0.rms_diff_db))}}">RMS Diff: ${{DATA.diff0.rms_diff_db.toFixed(1)}} dBFS</div>
  </div>
  <div class="card">
    <div class="kpi-label">Max Abs Diff</div>
    <div class="kpi-val" style="color:${{scoreColor(maxDiffScore(DATA.diff0.max_abs_diff_db))}}">${{DATA.diff0.max_abs_diff_db.toFixed(1)}} dBFS</div>
    <div class="kpi-sub">vs. ${{baselineRow.level}}</div>
  </div>
`;

// Perf table
const perfBody = document.querySelector('#perf-table tbody');
for (const r of DATA.perf) {{
  const missColor = r.misses === 0 ? '#34d399' : '#f87171';
  const maxRatio = r.cb_max_ms / (r.budget_ms || 10.67);
  const maxColor = scoreColor(1 - maxRatio);
  perfBody.innerHTML += `<tr>
    <td>${{tagFor(r.level)}}</td>
    <td>${{r.buf}}</td>
    <td style="color:${{scoreColor(cpuScore(r.avg_cpu_pct))}}">${{r.avg_cpu_pct.toFixed(2)}}%</td>
    <td>${{r.rtf.toFixed(2)}}x</td>
    <td style="color:${{scoreColor(spdScore(r.speedup))}}"><b>${{r.speedup.toFixed(2)}}x</b></td>
    <td>${{r.cb_p50_ms.toFixed(2)}} ms</td>
    <td>${{r.cb_p95_ms.toFixed(2)}} ms</td>
    <td style="color:${{maxColor}}">${{r.cb_max_ms.toFixed(2)}} ms</td>
    <td>${{(r.max_rss_mb || 0).toFixed(1)}} MB</td>
    <td style="color:${{missColor}}">${{r.misses}}/${{r.callbacks}}</td>
  </tr>`;
}}

// Quality table
const qualBody = document.querySelector('#qual-table tbody');
const qualEntries = DATA.single ? [[activeLabel, DATA.diff0]] : [['opt-risk-0', DATA.diff0], ['opt-risk-0-1', DATA.diff01]];
for (const [lvl, d] of qualEntries) {{
  qualBody.innerHTML += `<tr>
    <td>${{tagFor(lvl)}}</td>
    <td style="color:${{scoreColor(snrScore(d.snr_db))}};font-weight:600">${{d.snr_db.toFixed(2)}} dB</td>
    <td style="color:${{scoreColor(rmsScore(d.rms_diff_db))}};font-weight:600">${{d.rms_diff_db.toFixed(2)}} dBFS</td>
    <td style="color:${{scoreColor(maxDiffScore(d.max_abs_diff_db))}};font-weight:600">${{d.max_abs_diff_db.toFixed(2)}} dBFS</td>
  </tr>`;
}}

// Spectral bands
const bandHead = document.querySelector('#band-table thead tr');
if (DATA.single) {{
  bandHead.innerHTML = `<th>Frequency Band</th><th>${{activeLabel}} vs. ${{baselineRow.level}}</th>`;
}}
const bandBody = document.querySelector('#band-table tbody');
for (let i = 0; i < DATA.diff0.bands.length; i++) {{
  const b0 = DATA.diff0.bands[i];
  const b1 = DATA.diff01.bands[i];
  bandBody.innerHTML += DATA.single
    ? `<tr><td>${{b0.name}}</td><td style="color:${{scoreColor(rmsScore(b0.rel_err_db))}};font-weight:600">${{b0.rel_err_db.toFixed(2)}} dB</td></tr>`
    : `<tr><td>${{b0.name}}</td><td style="color:${{scoreColor(rmsScore(b0.rel_err_db))}};font-weight:600">${{b0.rel_err_db.toFixed(2)}} dB</td><td style="color:${{scoreColor(rmsScore(b1.rel_err_db))}};font-weight:600">${{b1.rel_err_db.toFixed(2)}} dB</td></tr>`;
}}

// Top peaks
const usePerceptualTimeline = DATA.single && hasPerceptual && DATA.diff0.snr_db < 15 && Array.isArray(DATA.diff0.top_perceptual_peaks);
if (DATA.single) {{
  const peaks01Card = document.getElementById('peaks01').closest('.card');
  peaks01Card.style.display = 'none';
  document.getElementById('peaks0').closest('.two-col').style.gridTemplateColumns = '1fr';
  document.getElementById('peaks0').previousElementSibling.textContent = `${{activeLabel}} vs. ${{baselineRow.level}}` + (usePerceptualTimeline ? ' (Ranked by Bark LSD)' : '');
  const leg = document.querySelector('.legend');
  if (usePerceptualTimeline) {{
    leg.innerHTML = `
      <span><span class="dot" style="background:#64748b"></span>Baseline Waveform Peak</span>
      <span><span class="dot" style="background:#38bdf8"></span>Bark LSD (dB, phase-invariant)</span>
      <span><span class="dot" style="background:#f59e0b"></span>5 ms Envelope Diff (dB, lag-aligned)</span>
      <span style="margin-left:auto">Hover over chart to inspect timestamp &amp; perceptual diff</span>`;
  }} else {{
    leg.innerHTML = `
      <span><span class="dot" style="background:#64748b"></span>Baseline Waveform Peak</span>
      <span><span class="dot" style="background:#38bdf8"></span>${{activeLabel}} Diff RMS (dBFS)</span>
      <span style="margin-left:auto">Hover over chart to inspect timestamp &amp; dBFS error</span>`;
  }}
}}

function fillPeaks(sel, arr) {{
  const tb = document.querySelector(sel);
  for (const p of arr) {{
    tb.innerHTML += `<tr><td>${{fmtTime(p.t_s)}}</td><td style="color:${{scoreColor(rmsScore(p.diff_rms_db))}}">${{p.diff_rms_db.toFixed(2)}} dBFS</td><td style="color:${{scoreColor(maxDiffScore(p.diff_max_db))}}">${{p.diff_max_db.toFixed(2)}} dBFS</td></tr>`;
  }}
}}
if (usePerceptualTimeline) {{
  const th = document.querySelector('#peaks0 thead tr');
  th.innerHTML = '<th>Time</th><th>Bark LSD</th><th>5 ms Env Diff</th>';
  const tb = document.querySelector('#peaks0 tbody');
  for (const p of DATA.diff0.top_perceptual_peaks) {{
    tb.innerHTML += `<tr><td>${{fmtTime(p.t_s)}}</td><td style="color:${{scoreColor(lsdScore(p.bark_lsd_db))}};font-weight:600">${{p.bark_lsd_db.toFixed(2)}} dB</td><td style="color:${{scoreColor(lsdScore(p.env_diff_db))}}">${{p.env_diff_db.toFixed(2)}} dB</td></tr>`;
  }}
}} else {{
  fillPeaks('#peaks0 tbody', DATA.diff0.top_peaks);
  if (!DATA.single) fillPeaks('#peaks01 tbody', DATA.diff01.top_peaks);
}}

// Waveform + Diff Timeline Canvas
const canvas = document.getElementById('waveCanvas');
const ctx = canvas.getContext('2d');
const W = canvas.width, H = canvas.height;
const padL = 56, padR = 16, padT = 14, padB = 24;
const plotW = W - padL - padR;
const waveH = 110;
const diffTop = padT + waveH + 22;
const diffH = H - diffTop - padB;
const b0 = DATA.diff0.buckets;
const b1 = DATA.diff01.buckets;

function drawChart(hoverIdx = -1) {{
  ctx.clearRect(0, 0, W, H);
  ctx.fillStyle = '#10131a';
  ctx.fillRect(0, 0, W, H);

  // Waveform center line
  const waveMid = padT + waveH / 2;
  ctx.strokeStyle = '#1e2433';
  ctx.beginPath(); ctx.moveTo(padL, waveMid); ctx.lineTo(W - padR, waveMid); ctx.stroke();

  // Waveform bars
  const n = b0.length;
  const step = plotW / n;
  ctx.fillStyle = '#475569';
  for (let i = 0; i < n; i++) {{
    const pk = Math.min(1.0, b0[i][1]);
    const h = pk * (waveH / 2);
    ctx.fillRect(padL + i * step, waveMid - h, Math.max(1, step - 0.5), h * 2);
  }}

  // Diff grid
  const minVal = usePerceptualTimeline ? 0 : -120;
  const maxVal = usePerceptualTimeline ? 10 : -20;
  const ticks = usePerceptualTimeline ? [0, 2, 4, 6, 8, 10] : [-20, -40, -60, -80, -100, -120];
  ctx.font = '11px sans-serif';
  ctx.fillStyle = '#64748b';
  ctx.textAlign = 'right';
  for (const v of ticks) {{
    const y = diffTop + ((maxVal - v) / (maxVal - minVal)) * diffH;
    ctx.strokeStyle = '#1e2433';
    ctx.beginPath(); ctx.moveTo(padL, y); ctx.lineTo(W - padR, y); ctx.stroke();
    ctx.fillText(`${{v}}dB`, padL - 6, y + 4);
  }}

  function drawLine(buckets, colIdx, color) {{
    ctx.strokeStyle = color;
    ctx.lineWidth = 1.6;
    ctx.beginPath();
    for (let i = 0; i < buckets.length; i++) {{
      const val = Math.max(minVal, Math.min(maxVal, buckets[i][colIdx] ?? minVal));
      const x = padL + i * step + step / 2;
      const y = diffTop + ((maxVal - val) / (maxVal - minVal)) * diffH;
      if (i === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y);
    }}
    ctx.stroke();
    ctx.lineWidth = 1;
  }}

  if (usePerceptualTimeline) {{
    drawLine(b0, 5, '#38bdf8'); // barkLsdDb
    drawLine(b0, 4, '#f59e0b'); // envDiffDb
  }} else {{
    drawLine(b0, 2, '#38bdf8');
    if (!DATA.single) drawLine(b1, 2, '#f59e0b');
  }}

  // Time axis labels
  ctx.fillStyle = '#64748b';
  ctx.textAlign = 'center';
  const totalSec = DATA.diff0.duration_s;
  for (let t = 0; t <= totalSec; t += 20) {{
    const x = padL + (t / totalSec) * plotW;
    ctx.fillText(fmtTime(t), x, H - 6);
  }}

  if (hoverIdx >= 0 && hoverIdx < n) {{
    const x = padL + hoverIdx * step + step / 2;
    ctx.strokeStyle = 'rgba(255,255,255,0.35)';
    ctx.beginPath(); ctx.moveTo(x, padT); ctx.lineTo(x, H - padB); ctx.stroke();
  }}
}}

drawChart();

const tooltip = document.getElementById('tooltip');
canvas.addEventListener('mousemove', (e) => {{
  const rect = canvas.getBoundingClientRect();
  const scaleX = canvas.width / rect.width;
  const cx = (e.clientX - rect.left) * scaleX;
  const idx = Math.floor(((cx - padL) / plotW) * b0.length);
  if (idx < 0 || idx >= b0.length) {{
    tooltip.style.display = 'none';
    drawChart(-1);
    return;
  }}
  drawChart(idx);
  const d0 = b0[idx], d1 = b1[idx] || d0;
  tooltip.style.display = 'block';
  tooltip.style.left = (e.clientX + 14) + 'px';
  tooltip.style.top = (e.clientY - 10) + 'px';
  tooltip.innerHTML = usePerceptualTimeline ? `
    <b>Time: ${{fmtTime(d0[0])}}</b><br>
    Waveform Peak: ${{(20*Math.log10(Math.max(d0[1],1e-6))).toFixed(1)}} dBFS<br>
    <span style="color:#38bdf8">Bark LSD</span>: ${{(d0[5] ?? 0).toFixed(2)}} dB<br>
    <span style="color:#f59e0b">5 ms Env Diff</span>: ${{(d0[4] ?? 0).toFixed(2)}} dB
  ` : (DATA.single ? `
    <b>Time: ${{fmtTime(d0[0])}}</b><br>
    Waveform Peak: ${{(20*Math.log10(Math.max(d0[1],1e-6))).toFixed(1)}} dBFS<br>
    <span style="color:#38bdf8">${{activeLabel}}</span>: ${{d0[2].toFixed(1)}} dBFS (max ${{d0[3].toFixed(1)}})
  ` : `
    <b>Time: ${{fmtTime(d0[0])}}</b><br>
    Waveform Peak: ${{(20*Math.log10(Math.max(d0[1],1e-6))).toFixed(1)}} dBFS<br>
    <span style="color:#38bdf8">opt-risk-0</span>: ${{d0[2].toFixed(1)}} dBFS (max ${{d0[3].toFixed(1)}})<br>
    <span style="color:#f59e0b">opt-risk-0-1</span>: ${{d1[2].toFixed(1)}} dBFS (max ${{d1[3].toFixed(1)}})
  `);
}});
canvas.addEventListener('mouseleave', () => {{
  tooltip.style.display = 'none';
  drawChart(-1);
}});
</script>
</body>
</html>
"""
    out_html.write_text(html)
    print(f"HTML report generated: {out_html}")

if __name__ == "__main__":
    main()

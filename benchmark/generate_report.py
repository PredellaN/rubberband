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

function tagFor(lvl) {{
  if (lvl === 'bench-baseline') return '<span class="tag t-base">bench-baseline</span>';
  if (lvl === 'opt-risk-0') return '<span class="tag t-r0">opt-risk-0</span>';
  return '<span class="tag t-r1">opt-risk-0-1</span>';
}}

const baselineRow = DATA.perf.find(r => r.level === 'upstream/default' || r.level === 'bench-baseline') || DATA.perf[0];
const activeRows = DATA.perf.filter(r => r.level !== baselineRow.level);
const activeLabel = activeRows.length ? activeRows[0].level : 'active';
const r0_256 = activeRows.find(r => r.buf === 256) || activeRows[0] || baselineRow;
const r0_512 = activeRows.find(r => r.buf === 512) || activeRows[activeRows.length - 1] || baselineRow;
document.getElementById('kpis').innerHTML = `
  <div class="card">
    <div class="kpi-label">${{activeLabel}} Speedup (256 buf)</div>
    <div class="kpi-val" style="color:var(--accent)">${{r0_256.speedup.toFixed(2)}}x</div>
    <div class="kpi-sub">${{r0_256.avg_cpu_pct.toFixed(2)}}% CPU &bull; ${{r0_256.rtf.toFixed(1)}}x RTF</div>
  </div>
  <div class="card">
    <div class="kpi-label">${{activeLabel}} Speedup (512 buf)</div>
    <div class="kpi-val" style="color:var(--amber)">${{r0_512.speedup.toFixed(2)}}x</div>
    <div class="kpi-sub">${{r0_512.avg_cpu_pct.toFixed(2)}}% CPU &bull; ${{r0_512.rtf.toFixed(1)}}x RTF</div>
  </div>
  <div class="card">
    <div class="kpi-label">${{activeLabel}} Audio SNR</div>
    <div class="kpi-val" style="color:var(--green)">${{DATA.diff0.snr_db.toFixed(1)}} dB</div>
    <div class="kpi-sub">RMS Diff: ${{DATA.diff0.rms_diff_db.toFixed(1)}} dBFS</div>
  </div>
  <div class="card">
    <div class="kpi-label">Max Abs Diff</div>
    <div class="kpi-val" style="color:var(--green)">${{DATA.diff0.max_abs_diff_db.toFixed(1)}} dBFS</div>
    <div class="kpi-sub">vs. ${{baselineRow.level}}</div>
  </div>
`;

// Perf table
const perfBody = document.querySelector('#perf-table tbody');
for (const r of DATA.perf) {{
  perfBody.innerHTML += `<tr>
    <td>${{tagFor(r.level)}}</td>
    <td>${{r.buf}}</td>
    <td>${{r.avg_cpu_pct.toFixed(2)}}%</td>
    <td>${{r.rtf.toFixed(2)}}x</td>
    <td><b>${{r.speedup.toFixed(2)}}x</b></td>
    <td>${{r.cb_p50_ms.toFixed(2)}} ms</td>
    <td>${{r.cb_p95_ms.toFixed(2)}} ms</td>
    <td>${{r.cb_max_ms.toFixed(2)}} ms</td>
    <td>${{(r.max_rss_mb || 0).toFixed(1)}} MB</td>
    <td>${{r.misses}}/${{r.callbacks}}</td>
  </tr>`;
}}

// Quality table
const qualBody = document.querySelector('#qual-table tbody');
for (const [lvl, d] of [['opt-risk-0', DATA.diff0], ['opt-risk-0-1', DATA.diff01]]) {{
  qualBody.innerHTML += `<tr>
    <td>${{tagFor(lvl)}}</td>
    <td>${{d.snr_db.toFixed(2)}} dB</td>
    <td>${{d.rms_diff_db.toFixed(2)}} dBFS</td>
    <td>${{d.max_abs_diff_db.toFixed(2)}} dBFS</td>
  </tr>`;
}}

// Spectral bands
const bandBody = document.querySelector('#band-table tbody');
for (let i = 0; i < DATA.diff0.bands.length; i++) {{
  const b0 = DATA.diff0.bands[i];
  const b1 = DATA.diff01.bands[i];
  bandBody.innerHTML += `<tr>
    <td>${{b0.name}}</td>
    <td>${{b0.rel_err_db.toFixed(2)}} dB</td>
    <td>${{b1.rel_err_db.toFixed(2)}} dB</td>
  </tr>`;
}}

// Top peaks
function fillPeaks(sel, arr) {{
  const tb = document.querySelector(sel);
  for (const p of arr) {{
    tb.innerHTML += `<tr><td>${{fmtTime(p.t_s)}}</td><td>${{p.diff_rms_db.toFixed(2)}} dBFS</td><td>${{p.diff_max_db.toFixed(2)}} dBFS</td></tr>`;
  }}
}}
fillPeaks('#peaks0 tbody', DATA.diff0.top_peaks);
fillPeaks('#peaks01 tbody', DATA.diff01.top_peaks);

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

  // Diff grid (-120 dB to -20 dB)
  const minDb = -120, maxDb = -20;
  ctx.font = '11px sans-serif';
  ctx.fillStyle = '#64748b';
  ctx.textAlign = 'right';
  for (const db of [-20, -40, -60, -80, -100, -120]) {{
    const y = diffTop + ((maxDb - db) / (maxDb - minDb)) * diffH;
    ctx.strokeStyle = '#1e2433';
    ctx.beginPath(); ctx.moveTo(padL, y); ctx.lineTo(W - padR, y); ctx.stroke();
    ctx.fillText(`${{db}}dB`, padL - 6, y + 4);
  }}

  function drawLine(buckets, color) {{
    ctx.strokeStyle = color;
    ctx.lineWidth = 1.6;
    ctx.beginPath();
    for (let i = 0; i < buckets.length; i++) {{
      const db = Math.max(minDb, Math.min(maxDb, buckets[i][2]));
      const x = padL + i * step + step / 2;
      const y = diffTop + ((maxDb - db) / (maxDb - minDb)) * diffH;
      if (i === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y);
    }}
    ctx.stroke();
    ctx.lineWidth = 1;
  }}

  drawLine(b0, '#38bdf8');
  drawLine(b1, '#f59e0b');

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
  tooltip.innerHTML = `
    <b>Time: ${{fmtTime(d0[0])}}</b><br>
    Waveform Peak: ${{(20*Math.log10(Math.max(d0[1],1e-6))).toFixed(1)}} dBFS<br>
    <span style="color:#38bdf8">opt-risk-0</span>: ${{d0[2].toFixed(1)}} dBFS (max ${{d0[3].toFixed(1)}})<br>
    <span style="color:#f59e0b">opt-risk-0-1</span>: ${{d1[2].toFixed(1)}} dBFS (max ${{d1[3].toFixed(1)}})
  `;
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

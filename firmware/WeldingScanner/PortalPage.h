#pragma once

static const char PORTAL_HEADER[] PROGMEM = R"PORTAL(
<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Welder Scanner | Maintenance</title>
<style>
:root{color-scheme:light;--ink:#221c2d;--muted:#615e6c;--brand:#512464;--border:#e4e0e9}
*{box-sizing:border-box}
body{margin:0;background:#f5f4f7;color:var(--ink);font:15px/1.5 system-ui,-apple-system,Segoe UI,sans-serif}
.topbar{background:#fff;border-bottom:1px solid var(--border)}
.topbar-inner{max-width:1080px;margin:auto;padding:17px 24px;display:flex;align-items:center;justify-content:space-between;gap:16px}
.logo{display:block;width:220px;max-width:58vw;height:auto}
.tag{font-size:12px;letter-spacing:.08em;text-transform:uppercase;font-weight:700;color:var(--brand)}
main{max-width:1080px;margin:auto;padding:36px 24px 64px}
.eyebrow{color:var(--brand);font-weight:750;font-size:12px;letter-spacing:.12em;text-transform:uppercase}
h1{font-size:clamp(28px,5vw,40px);line-height:1.15;letter-spacing:-.03em;margin:8px 0}
.intro{margin:0;color:var(--muted);max-width:690px}
.notice{margin:24px 0;background:#fff9ed;border:1px solid #f1d8a3;border-left:4px solid #c17a15;border-radius:8px;padding:12px 16px;color:#604414}
.grid{display:grid;grid-template-columns:repeat(2,minmax(0,1fr));gap:18px}
.card{background:#fff;border:1px solid var(--border);border-radius:14px;padding:24px;box-shadow:0 6px 22px rgba(32,21,41,.04)}
.card-head{display:flex;align-items:center;gap:12px;margin-bottom:12px}
.number{background:#f1eaf4;color:var(--brand);border-radius:9px;width:34px;height:34px;display:grid;place-items:center;font-weight:800;flex:none}
h2{font-size:18px;line-height:1.3;margin:0}h3{font-size:15px;margin:24px 0 8px}
.description{color:var(--muted);margin:0 0 18px;font-size:14px}
label{display:block;font-weight:700;font-size:13px;margin:14px 0 6px}
input[type=file],input[type=text]{display:block;width:100%;border:1px solid #d6d1dc;border-radius:8px;background:#faf9fb;color:var(--ink);padding:9px;font:inherit}
input[type=file]::file-selector-button{border:0;border-radius:5px;background:#ebe6ee;color:var(--ink);padding:7px 10px;margin-right:10px;font-weight:700;cursor:pointer}
button,.download{display:inline-flex;align-items:center;justify-content:center;min-height:42px;border-radius:8px;padding:9px 16px;font:inherit;font-weight:700;cursor:pointer;text-decoration:none}
button{margin-top:16px;background:var(--brand);color:#fff;border:1px solid var(--brand)}
button:hover{background:#3e184f}button:disabled{opacity:.6;cursor:wait}
.download{background:#fff;color:var(--brand);border:1px solid #cfc2d5}
.download:hover{background:#f7f2f9}
:focus-visible{outline:3px solid #13a5df;outline-offset:3px}
.note{font-size:13px;color:var(--muted);margin:12px 0 0}
.import-result:not(:empty){border-radius:8px;padding:10px 12px;margin:16px 0 0;font-size:13px;overflow-wrap:anywhere}
.import-result[data-state=success]{background:#e8f5eb;color:#205c2c}
.import-result[data-state=error]{background:#fff0ee;color:#8b2c21}
.import-result[data-state=loading]{background:#f5f1f7;color:var(--ink)}
#badge-result:not(:empty){white-space:pre-wrap;overflow-wrap:anywhere;max-height:200px;overflow:auto;background:#f5f1f7;border-radius:8px;padding:12px;margin:16px 0 0;font:13px/1.5 system-ui,sans-serif}
.divider{border:0;border-top:1px solid var(--border);margin:22px 0}
footer{margin-top:28px;color:var(--muted);font-size:12px}
@media(max-width:680px){main{padding:26px 16px 48px}.topbar-inner{padding:14px 16px}.grid{grid-template-columns:1fr}.card{padding:20px}.tag{font-size:10px}}
</style>
</head>
<body>
<header class="topbar"><div class="topbar-inner">
<img class="logo" src="/technipfmc.webp" alt="TechnipFMC">
<span class="tag">Scanner maintenance</span>
</div></header>
<main>
<div class="eyebrow">Offline welder verification</div>
<h1>Scanner maintenance</h1>
<p class="intro">Keep your scanner up to date with qualification records and employee badge information.</p>
<div class="notice"><strong>Use a trusted device.</strong> This local connection is not end-to-end encrypted. Disconnect when maintenance is complete.</div>
<div class="grid">
<section class="card" aria-labelledby="csv-title">
<div class="card-head"><span class="number">01</span><h2 id="csv-title">Qualification records</h2></div>
<p class="description">Import the latest SP_WOQT export. The scanner displays the statuses from this snapshot, not live data.</p>
<form id="csv-form" method="post" enctype="multipart/form-data" action="/csv?token=)PORTAL";

static const char PORTAL_AFTER_CSV[] PROGMEM = R"PORTAL(">
<label for="csv-file">SP_WOQT CSV file</label>
<input id="csv-file" type="file" name="file" accept=".csv" required>
<button type="submit">Import CSV</button>
</form>
<p id="csv-result" class="import-result" role="status" aria-live="polite"></p>
</section>
<section class="card" aria-labelledby="badges-title">
<div class="card-head"><span class="number">02</span><h2 id="badges-title">Employee badges</h2></div>
<p class="description">Import the original Asiaflex Excel workbook. Only active, unambiguous records with a valid HEX badge are used.</p>
<form id="badge-form" action="/badges?token=)PORTAL";

static const char PORTAL_AFTER_BADGES[] PROGMEM = R"PORTAL(">
<label for="badge-file">Asiaflex workbook</label>
<input id="badge-file" type="file" name="file" accept=".xlsx" required>
<button type="submit">Import Excel</button>
</form>
<p class="note">This replaces spreadsheet mappings, preserves manual links, and rejects conflicts. Your browser processes the workbook.</p>
<pre id="badge-result" role="status" aria-live="polite"></pre>
</section>
<section class="card" aria-labelledby="backup-title">
<div class="card-head"><span class="number">03</span><h2 id="backup-title">Badge mapping backup</h2></div>
<p class="description">Download the mappings created from the workbook. Keep this file private and secure.</p>
<a class="download" href="/backup">Download badge mappings</a>
</section>
<section class="card" aria-labelledby="manual-title">
<div class="card-head"><span class="number">04</span><h2 id="manual-title">Manual mapping backup</h2></div>
<p class="description">Save a separate backup of cards registered on the scanner.</p>
<a class="download" href="/manual-backup">Download manual mappings</a>
<hr class="divider">
<h3>Restore manual mappings</h3>
<p class="description">Restoring replaces all manual links and rejects conflicts with spreadsheet mappings.</p>
<form method="post" enctype="multipart/form-data" action="/manual-restore?token=)PORTAL";

static const char PORTAL_FOOTER[] PROGMEM = R"PORTAL(">
<label for="restore-confirm">Type RESTORE to confirm</label>
<input id="restore-confirm" type="text" name="confirm" placeholder="RESTORE" pattern="RESTORE" required>
<label for="restore-file">Manual mappings JSON file</label>
<input id="restore-file" type="file" name="file" accept=".json" required>
<button type="submit">Restore manual mappings</button>
</form></section>
</div>
<footer>Offline snapshots can be outdated. QC must independently verify identity and qualifications.</footer>
</main>
<script>
(() => {
  const form = document.getElementById('csv-form');
  const result = document.getElementById('csv-result');
  form.addEventListener('submit', async event => {
    event.preventDefault();
    const button = form.querySelector('button');
    button.disabled = true;
    result.dataset.state = 'loading';
    result.textContent = 'Importing CSV...';
    try {
      const response = await fetch(form.action, {
        method: 'POST', body: new FormData(form), credentials: 'same-origin'
      });
      const message = await response.text();
      if (!response.ok) throw new Error(message || `HTTP ${response.status}`);
      result.dataset.state = 'success';
      result.textContent = 'CSV imported successfully.';
      form.reset();
    } catch (error) {
      result.dataset.state = 'error';
      result.textContent = 'Import failed: ' + error.message;
    } finally {
      button.disabled = false;
    }
  });
})();
</script>
<script src="/badge-import.js" defer></script>
</body></html>
)PORTAL";

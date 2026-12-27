const COOKIE_NAME = "r2_sess";
const SESS_TTL_SEC = 7 * 24 * 3600;

function timingSafeEqual(a, b) {
  if (typeof a !== "string" || typeof b !== "string" || a.length !== b.length) return false;
  let diff = 0;
  for (let i = 0; i < a.length; i++) diff |= a.charCodeAt(i) ^ b.charCodeAt(i);
  return diff === 0;
}

async function hmacHex(secret, msg) {
  const enc = new TextEncoder();
  const key = await crypto.subtle.importKey(
    "raw",
    enc.encode(secret),
    { name: "HMAC", hash: "SHA-256" },
    false,
    ["sign"]
  );
  const sig = await crypto.subtle.sign("HMAC", key, enc.encode(msg));
  return Array.from(new Uint8Array(sig))
    .map((b) => b.toString(16).padStart(2, "0"))
    .join("");
}

function getCookie(req, name) {
  const raw = req.headers.get("Cookie") || "";
  for (const part of raw.split(";")) {
    const idx = part.indexOf("=");
    if (idx < 0) continue;
    const k = part.slice(0, idx).trim();
    if (k === name) return part.slice(idx + 1).trim();
  }
  return "";
}

async function verifySession(req, secret) {
  const val = getCookie(req, COOKIE_NAME);
  const dot = val.indexOf(".");
  if (dot <= 0) return false;
  const expStr = val.slice(0, dot);
  const sig = val.slice(dot + 1);
  const exp = Number(expStr);
  if (!Number.isFinite(exp) || exp < Math.floor(Date.now() / 1000)) return false;
  const expected = await hmacHex(secret, expStr);
  return timingSafeEqual(sig, expected);
}

function jsonResp(data, status = 200, extraHeaders = {}) {
  return new Response(JSON.stringify(data), {
    status,
    headers: { "Content-Type": "application/json; charset=utf-8", "Cache-Control": "no-store", ...extraHeaders },
  });
}

function isValidKey(key) {
  return typeof key === "string" && key.length > 0 && key.length <= 512 && !key.startsWith("/") && !key.includes("..");
}

function guessContentType(key) {
  const lower = key.toLowerCase();
  if (lower.endsWith(".mp4")) return "video/mp4";
  if (lower.endsWith(".jpg") || lower.endsWith(".jpeg")) return "image/jpeg";
  if (lower.endsWith(".h264")) return "video/h264";
  if (lower.endsWith(".txt")) return "text/plain; charset=utf-8";
  return "application/octet-stream";
}

function parseRange(rangeHdr, size) {
  if (!rangeHdr || !rangeHdr.startsWith("bytes=") || !Number.isFinite(size) || size <= 0) return null;
  const spec = rangeHdr.slice(6).split(",")[0].trim();
  const dash = spec.indexOf("-");
  if (dash < 0) return null;
  const sStr = spec.slice(0, dash).trim();
  const eStr = spec.slice(dash + 1).trim();
  let start = 0, end = size - 1;
  if (sStr === "" && eStr !== "") {
    const suffix = parseInt(eStr, 10);
    if (!Number.isFinite(suffix) || suffix <= 0) return null;
    start = Math.max(0, size - suffix);
  } else if (sStr !== "") {
    start = parseInt(sStr, 10);
    if (!Number.isFinite(start) || start < 0 || start >= size) return null;
    if (eStr !== "") {
      end = Math.min(size - 1, parseInt(eStr, 10));
      if (!Number.isFinite(end) || end < start) return null;
    }
  } else {
    return null;
  }
  return { offset: start, length: end - start + 1, end };
}

function matchType(key, type) {
  const base = key.split("/").pop() || "";
  if (type === "mot") return base.startsWith("MOT_");
  if (type === "rec") return base.startsWith("REC_");
  if (type === "snap") return key.toLowerCase().endsWith(".jpg") || key.toLowerCase().endsWith(".jpeg");
  return true;
}

export default {
  async fetch(req, env) {
    const url = new URL(req.url);
    const path = url.pathname;

    if (!env.VIEWER_PIN) {
      return new Response("Worker not configured: run `npx wrangler secret put VIEWER_PIN`.", { status: 503 });
    }
    if (!env.BUCKET) {
      return new Response("R2 binding BUCKET missing in wrangler.toml.", { status: 503 });
    }

    if (path === "/api/login" && req.method === "POST") {
      let body;
      try { body = await req.json(); } catch { return jsonResp({ ok: false, error: "bad_json" }, 400); }
      const pin = String(body?.pin || "");
      if (!timingSafeEqual(pin, String(env.VIEWER_PIN))) {
        return jsonResp({ ok: false, error: "Nieprawidłowy PIN" }, 401);
      }
      const exp = String(Math.floor(Date.now() / 1000) + SESS_TTL_SEC);
      const sig = await hmacHex(String(env.VIEWER_PIN), exp);
      const cookie = `${COOKIE_NAME}=${exp}.${sig}; Path=/; HttpOnly; Secure; SameSite=Lax; Max-Age=${SESS_TTL_SEC}`;
      return jsonResp({ ok: true }, 200, { "Set-Cookie": cookie });
    }

    if (path === "/api/logout" && req.method === "POST") {
      return jsonResp({ ok: true }, 200, {
        "Set-Cookie": `${COOKIE_NAME}=; Path=/; HttpOnly; Secure; SameSite=Lax; Max-Age=0`,
      });
    }

    if (path.startsWith("/api/")) {
      const authed = await verifySession(req, String(env.VIEWER_PIN));
      if (!authed) return jsonResp({ ok: false, error: "unauthorized" }, 401);

      if (path === "/api/list" && req.method === "GET") {
        const prefix = url.searchParams.get("prefix") || "";
        const type = url.searchParams.get("type") || "all";
        const cursor = url.searchParams.get("cursor") || undefined;
        const listed = await env.BUCKET.list({ prefix, cursor, limit: 200 });
        const keySet = new Set(listed.objects.map((o) => o.key));
        const items = listed.objects
          .filter((o) => {
            if (/(^|\/)recordings\/.*\.(jpg|jpeg)$/i.test(o.key)) {
              const mp4Key = o.key.replace(/\.(jpg|jpeg)$/i, ".mp4");
              if (keySet.has(mp4Key)) return false;
            }
            return matchType(o.key, type);
          })
          .map((o) => {
            const thumbKey = /\.mp4$/i.test(o.key) ? o.key.replace(/\.mp4$/i, ".jpg") : "";
            return {
              key: o.key,
              size: o.size,
              uploaded: o.uploaded ? o.uploaded.toISOString() : "",
              thumb: thumbKey && keySet.has(thumbKey) ? thumbKey : null,
            };
          })
          .sort((a, b) => (b.uploaded > a.uploaded ? 1 : b.uploaded < a.uploaded ? -1 : 0));
        return jsonResp({
          ok: true,
          items,
          truncated: listed.truncated,
          cursor: listed.truncated ? listed.cursor : null,
        });
      }

      if (path === "/api/file" && (req.method === "GET" || req.method === "HEAD")) {
        const key = url.searchParams.get("key") || "";
        if (!isValidKey(key)) return jsonResp({ ok: false, error: "bad_key" }, 400);

        if (req.method === "HEAD") {
          const head = await env.BUCKET.head(key);
          if (!head) return jsonResp({ ok: false, error: "not_found" }, 404);
          return new Response(null, {
            status: 200,
            headers: {
              "Content-Type": guessContentType(key),
              "Accept-Ranges": "bytes",
              "Content-Length": String(head.size),
              "Cache-Control": "private, max-age=300",
            },
          });
        }

        const rangeHdr = req.headers.get("Range");
        if (rangeHdr) {
          const head = await env.BUCKET.head(key);
          if (!head) return jsonResp({ ok: false, error: "not_found" }, 404);
          const r = parseRange(rangeHdr, head.size);
          if (!r) {
            return new Response(null, {
              status: 416,
              headers: { "Content-Range": `bytes */${head.size}` },
            });
          }
          const obj = await env.BUCKET.get(key, { range: { offset: r.offset, length: r.length } });
          if (!obj) return jsonResp({ ok: false, error: "not_found" }, 404);
          const headers = new Headers();
          headers.set("Content-Type", guessContentType(key));
          headers.set("Accept-Ranges", "bytes");
          headers.set("Content-Range", `bytes ${r.offset}-${r.end}/${head.size}`);
          headers.set("Content-Length", String(r.length));
          headers.set("Cache-Control", "private, max-age=300");
          if (url.searchParams.get("dl") === "1") {
            const fname = key.split("/").pop() || "file";
            headers.set("Content-Disposition", `attachment; filename="${fname.replace(/"/g, "")}"`);
          }
          return new Response(obj.body, { status: 206, headers });
        }

        const obj = await env.BUCKET.get(key);
        if (!obj) return jsonResp({ ok: false, error: "not_found" }, 404);
        const headers = new Headers();
        headers.set("Content-Type", guessContentType(key));
        headers.set("Accept-Ranges", "bytes");
        headers.set("Content-Length", String(obj.size));
        headers.set("Cache-Control", "private, max-age=300");
        if (url.searchParams.get("dl") === "1") {
          const fname = key.split("/").pop() || "file";
          headers.set("Content-Disposition", `attachment; filename="${fname.replace(/"/g, "")}"`);
        }
        return new Response(obj.body, { status: 200, headers });
      }

      if (path === "/api/file" && req.method === "DELETE") {
        const key = url.searchParams.get("key") || "";
        if (!isValidKey(key)) return jsonResp({ ok: false, error: "bad_key" }, 400);
        await env.BUCKET.delete(key);
        if (/(^|\/)recordings\/.*\.mp4$/i.test(key)) {
          await env.BUCKET.delete(key.replace(/\.mp4$/i, ".jpg"));
        }
        return jsonResp({ ok: true });
      }

      return jsonResp({ ok: false, error: "not_found" }, 404);
    }

    if (path === "/" || path === "/index.html") {
      return new Response(HTML_UI, {
        status: 200,
        headers: { "Content-Type": "text/html; charset=utf-8", "Cache-Control": "no-store" },
      });
    }

    return new Response("Not Found", { status: 404 });
  },
};

const HTML_UI = `<!doctype html>
<html lang="pl">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width,initial-scale=1">
  <title>OpenFW — R2 Cloud Viewer</title>
  <style>
    :root {
      --bg: #0b0f17;
      --card: #131a26;
      --elev: #1b2434;
      --border: #263246;
      --text: #e6edf7;
      --muted: #8b9bb4;
      --accent: #38bdf8;
      --danger: #f87171;
      --ok: #34d399;
    }
    * { box-sizing: border-box; }
    body { margin: 0; font-family: system-ui, -apple-system, sans-serif; background: var(--bg); color: var(--text); }
    .topbar { position: sticky; top: 0; z-index: 20; display: flex; flex-wrap: wrap; align-items: center; gap: 10px; padding: 12px 16px; background: rgba(11,15,23,0.92); backdrop-filter: blur(8px); border-bottom: 1px solid var(--border); }
    .brand { font-weight: 700; font-size: 15px; margin-right: auto; }
    .brand span { color: var(--accent); }
    .btn { background: var(--elev); color: var(--text); border: 1px solid var(--border); border-radius: 8px; padding: 7px 12px; font-size: 13px; cursor: pointer; text-decoration: none; display: inline-flex; align-items: center; gap: 6px; }
    .btn:hover { border-color: var(--accent); }
    .btn.active { background: var(--accent); color: #07111a; border-color: var(--accent); font-weight: 600; }
    .btn-danger { color: var(--danger); }
    input { background: var(--elev); color: var(--text); border: 1px solid var(--border); border-radius: 8px; padding: 7px 10px; font-size: 13px; }
    .wrap { max-width: 1200px; margin: 0 auto; padding: 16px; }
    .toolbar { display: flex; flex-wrap: wrap; gap: 8px; margin-bottom: 14px; align-items: center; }
    .grid { display: grid; grid-template-columns: repeat(auto-fill, minmax(260px, 1fr)); gap: 12px; }
    .card { background: var(--card); border: 1px solid var(--border); border-radius: 10px; overflow: hidden; display: flex; flex-direction: column; }
    .thumb { width: 100%; aspect-ratio: 16/9; object-fit: cover; background: #05080d; cursor: pointer; display: block; }
    .vid-wrap { position: relative; width: 100%; aspect-ratio: 16/9; background: #05080d; cursor: pointer; overflow: hidden; }
    .vid-wrap img { width: 100%; height: 100%; object-fit: cover; display: block; }
    .vid-pill { position: absolute; left: 8px; bottom: 8px; background: rgba(11,15,23,0.82); color: var(--accent); border: 1px solid var(--border); border-radius: 6px; padding: 3px 8px; font-size: 12px; font-weight: 600; }
    .vid-badge { width: 100%; aspect-ratio: 16/9; background: linear-gradient(135deg, #111927, #1c283d); display: flex; flex-direction: column; align-items: center; justify-content: center; gap: 6px; cursor: pointer; color: var(--accent); font-weight: 600; font-size: 14px; }
    .meta { padding: 10px; display: flex; flex-direction: column; gap: 6px; }
    .name { font-family: ui-monospace, monospace; font-size: 12px; word-break: break-all; }
    .sub { font-size: 11.5px; color: var(--muted); display: flex; justify-content: space-between; }
    .actions { display: flex; gap: 6px; margin-top: 4px; flex-wrap: wrap; }
    .login-box { max-width: 340px; margin: 12vh auto; padding: 20px; background: var(--card); border: 1px solid var(--border); border-radius: 12px; display: grid; gap: 12px; }
    .modal { position: fixed; inset: 0; background: rgba(0,0,0,0.85); z-index: 50; display: none; align-items: center; justify-content: center; padding: 16px; }
    .modal.open { display: flex; }
    .modal-inner { max-width: 960px; width: 100%; background: var(--card); border: 1px solid var(--border); border-radius: 12px; padding: 12px; display: grid; gap: 10px; }
    .modal-inner video, .modal-inner img { width: 100%; max-height: 75vh; border-radius: 8px; background: #000; object-fit: contain; }
    .muted { color: var(--muted); font-size: 13px; }
  </style>
</head>
<body>
  <div class="topbar">
    <div class="brand">OpenFW <span>R2 Viewer</span></div>
    <button class="btn" id="btn-logout" style="display:none;">Wyloguj</button>
  </div>

  <div class="wrap" id="login-view" style="display:none;">
    <form class="login-box" id="login-form">
      <div style="font-weight:600;font-size:15px;">Dostęp do chmury R2</div>
      <input type="password" id="pin-input" placeholder="Wpisz PIN / hasło" autocomplete="current-password" required>
      <button type="submit" class="btn active" style="justify-content:center;">Zaloguj</button>
      <div class="muted" id="login-err" style="color:var(--danger);"></div>
    </form>
  </div>

  <div class="wrap" id="app-view" style="display:none;">
    <div class="toolbar">
      <button class="btn active" data-type="all">Wszystko</button>
      <button class="btn" data-type="mot">Ruch (MOT)</button>
      <button class="btn" data-type="rec">Ciągłe (REC)</button>
      <button class="btn" data-type="snap">Snapshoty (JPG)</button>
      <input type="text" id="prefix-inp" placeholder="Prefix (opcjonalny)" style="width:160px;">
      <button class="btn" id="btn-refresh">Odśwież</button>
      <span class="muted" id="count-lbl"></span>
    </div>
    <div class="grid" id="grid"></div>
    <div style="margin-top:16px;text-align:center;">
      <button class="btn" id="btn-more" style="display:none;">Załaduj starsze</button>
    </div>
  </div>

  <div class="modal" id="modal">
    <div class="modal-inner">
      <div style="display:flex;justify-content:space-between;align-items:center;gap:8px;">
        <span class="name" id="modal-title"></span>
        <button class="btn" id="modal-close">Zamknij</button>
      </div>
      <div id="modal-body"></div>
    </div>
  </div>

  <script>
    let curType = 'all', nextCursor = null;
    const loginView = document.getElementById('login-view');
    const appView = document.getElementById('app-view');
    const btnLogout = document.getElementById('btn-logout');
    const grid = document.getElementById('grid');
    const modal = document.getElementById('modal');
    const modalBody = document.getElementById('modal-body');
    const modalTitle = document.getElementById('modal-title');

    function fmtSize(b) {
      if (b < 1024) return b + ' B';
      if (b < 1048576) return (b / 1024).toFixed(1) + ' KB';
      return (b / 1048576).toFixed(2) + ' MB';
    }

    function fmtDate(iso) {
      if (!iso) return '';
      return new Date(iso).toLocaleString('pl-PL');
    }

    function openModal(item) {
      modalTitle.textContent = item.key;
      modalBody.innerHTML = '';
      const src = '/api/file?key=' + encodeURIComponent(item.key);
      if (/\\.(jpg|jpeg)$/i.test(item.key)) {
        const img = document.createElement('img');
        img.src = src;
        modalBody.appendChild(img);
      } else {
        const vid = document.createElement('video');
        vid.src = src;
        vid.controls = true;
        vid.autoplay = true;
        vid.playsInline = true;
        vid.onerror = () => {
          const err = document.createElement('div');
          err.className = 'muted';
          err.style.color = 'var(--danger)';
          err.textContent = 'Błąd odtwarzania wideo (kod ' + (vid.error ? vid.error.code : '?') + ') — użyj Pobierz.';
          modalBody.appendChild(err);
        };
        modalBody.appendChild(vid);
      }
      modal.classList.add('open');
    }

    document.getElementById('modal-close').onclick = () => {
      modal.classList.remove('open');
      modalBody.innerHTML = '';
    };
    modal.onclick = (e) => { if (e.target === modal) document.getElementById('modal-close').click(); };

    async function loadList(append) {
      const prefix = document.getElementById('prefix-inp').value.trim();
      const qs = new URLSearchParams({ type: curType, prefix });
      if (append && nextCursor) qs.set('cursor', nextCursor);
      const r = await fetch('/api/list?' + qs.toString());
      if (r.status === 401) {
        loginView.style.display = 'block';
        appView.style.display = 'none';
        btnLogout.style.display = 'none';
        return;
      }
      const j = await r.json();
      loginView.style.display = 'none';
      appView.style.display = 'block';
      btnLogout.style.display = 'inline-flex';
      if (!append) grid.innerHTML = '';
      nextCursor = j.cursor;
      document.getElementById('btn-more').style.display = j.truncated ? 'inline-flex' : 'none';
      (j.items || []).forEach((it) => {
        const card = document.createElement('div');
        card.className = 'card';
        const isImg = /\\.(jpg|jpeg)$/i.test(it.key);
        const isMp4 = /\\.mp4$/i.test(it.key);
        if (isImg) {
          const img = document.createElement('img');
          img.className = 'thumb';
          img.loading = 'lazy';
          img.src = '/api/file?key=' + encodeURIComponent(it.key);
          img.onclick = () => openModal(it);
          card.appendChild(img);
        } else if (isMp4 && it.thumb) {
          const vw = document.createElement('div');
          vw.className = 'vid-wrap';
          const img = document.createElement('img');
          img.loading = 'lazy';
          img.src = '/api/file?key=' + encodeURIComponent(it.thumb);
          const pill = document.createElement('span');
          pill.className = 'vid-pill';
          pill.textContent = '▶ Odtwórz MP4';
          vw.appendChild(img);
          vw.appendChild(pill);
          vw.onclick = () => openModal(it);
          card.appendChild(vw);
        } else {
          const vb = document.createElement('div');
          vb.className = 'vid-badge';
          vb.textContent = isMp4 ? '▶ Odtwórz MP4' : '⬇ Surowy strumień H.264';
          vb.onclick = () => isMp4 ? openModal(it) : window.open('/api/file?dl=1&key=' + encodeURIComponent(it.key));
          card.appendChild(vb);
        }
        const meta = document.createElement('div');
        meta.className = 'meta';
        const nm = document.createElement('div');
        nm.className = 'name';
        nm.textContent = it.key;
        const sub = document.createElement('div');
        sub.className = 'sub';
        sub.innerHTML = '<span>' + fmtSize(it.size) + '</span><span>' + fmtDate(it.uploaded) + '</span>';
        const acts = document.createElement('div');
        acts.className = 'actions';
        const dl = document.createElement('a');
        dl.className = 'btn';
        dl.href = '/api/file?dl=1&key=' + encodeURIComponent(it.key);
        dl.textContent = 'Pobierz';
        const del = document.createElement('button');
        del.className = 'btn btn-danger';
        del.textContent = 'Usuń';
        del.onclick = async () => {
          if (!confirm('Usunąć z R2: ' + it.key + '?')) return;
          await fetch('/api/file?key=' + encodeURIComponent(it.key), { method: 'DELETE' });
          card.remove();
        };
        acts.appendChild(dl);
        acts.appendChild(del);
        meta.appendChild(nm);
        meta.appendChild(sub);
        meta.appendChild(acts);
        card.appendChild(meta);
        grid.appendChild(card);
      });
      document.getElementById('count-lbl').textContent = 'Obiekty: ' + grid.children.length;
    }

    document.querySelectorAll('[data-type]').forEach((b) => {
      b.onclick = () => {
        document.querySelectorAll('[data-type]').forEach((x) => x.classList.remove('active'));
        b.classList.add('active');
        curType = b.getAttribute('data-type');
        loadList(false);
      };
    });
    document.getElementById('btn-refresh').onclick = () => loadList(false);
    document.getElementById('btn-more').onclick = () => loadList(true);
    document.getElementById('login-form').onsubmit = async (e) => {
      e.preventDefault();
      const pin = document.getElementById('pin-input').value;
      const r = await fetch('/api/login', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ pin }),
      });
      if (r.ok) {
        document.getElementById('login-err').textContent = '';
        loadList(false);
      } else {
        document.getElementById('login-err').textContent = 'Błędny PIN';
      }
    };
    btnLogout.onclick = async () => {
      await fetch('/api/logout', { method: 'POST' });
      loadList(false);
    };
    loadList(false);
  </script>
</body>
</html>`;

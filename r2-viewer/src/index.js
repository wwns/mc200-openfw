const COOKIE_NAME = "r2_sess";
const SESS_TTL_SEC = 7 * 24 * 3600;

function timingSafeEqual(a, b) {
  if (typeof a !== "string" || typeof b !== "string" || a.length !== b.length) return false;
  let diff = 0;
  for (let i = 0; i < a.length; i++) diff |= a.charCodeAt(i) ^ b.charCodeAt(i);
  return diff === 0;
}

function b64uEncode(buf) {
  const bytes = buf instanceof Uint8Array ? buf : new Uint8Array(buf);
  let bin = "";
  for (let i = 0; i < bytes.length; i++) bin += String.fromCharCode(bytes[i]);
  return btoa(bin).replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, "");
}

function b64uDecode(str) {
  const pad = "=".repeat((4 - (str.length % 4)) % 4);
  const b64 = (str + pad).replace(/-/g, "+").replace(/_/g, "/");
  const bin = atob(b64);
  const out = new Uint8Array(bin.length);
  for (let i = 0; i < bin.length; i++) out[i] = bin.charCodeAt(i);
  return out;
}

function concatBytes(...arrays) {
  let len = 0;
  for (const a of arrays) len += a.length;
  const out = new Uint8Array(len);
  let off = 0;
  for (const a of arrays) { out.set(a, off); off += a.length; }
  return out;
}

async function hkdfBits(ikmBytes, saltBytes, infoBytes, bitLen) {
  const key = await crypto.subtle.importKey("raw", ikmBytes, "HKDF", false, ["deriveBits"]);
  const bits = await crypto.subtle.deriveBits(
    { name: "HKDF", hash: "SHA-256", salt: saltBytes, info: infoBytes },
    key,
    bitLen
  );
  return new Uint8Array(bits);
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

export class CamBridge {
  constructor(state, env) {
    this.state = state;
    this.env = env;
    this.camWs = null;
    this.uiSet = new Set();
    this.lastPushMs = 0;
    this.state.storage.sql.exec(
      "CREATE TABLE IF NOT EXISTS kv (k TEXT PRIMARY KEY, v TEXT);" +
      "CREATE TABLE IF NOT EXISTS push_subs (endpoint TEXT PRIMARY KEY, p256dh TEXT, auth TEXT, created_at INTEGER);"
    );
  }

  async getVapid() {
    const rows = [...this.state.storage.sql.exec("SELECT v FROM kv WHERE k='vapid_jwk'")];
    let jwk;
    if (rows.length > 0) {
      jwk = JSON.parse(rows[0].v);
    } else {
      const kp = await crypto.subtle.generateKey({ name: "ECDSA", namedCurve: "P-256" }, true, ["sign", "verify"]);
      jwk = await crypto.subtle.exportKey("jwk", kp.privateKey);
      this.state.storage.sql.exec("INSERT OR REPLACE INTO kv (k, v) VALUES ('vapid_jwk', ?)", JSON.stringify(jwk));
    }
    const pubRaw = concatBytes(new Uint8Array([0x04]), b64uDecode(jwk.x), b64uDecode(jwk.y));
    const privKey = await crypto.subtle.importKey("jwk", jwk, { name: "ECDSA", namedCurve: "P-256" }, false, ["sign"]);
    return { pubB64u: b64uEncode(pubRaw), privKey };
  }

  async sendWebPush(sub, payloadObj) {
    const { pubB64u, privKey } = await this.getVapid();
    const enc = new TextEncoder();
    const aud = new URL(sub.endpoint).origin;
    const hdrB64 = b64uEncode(enc.encode(JSON.stringify({ typ: "JWT", alg: "ES256" })));
    const payB64 = b64uEncode(enc.encode(JSON.stringify({ aud, exp: Math.floor(Date.now() / 1000) + 43200, sub: "mailto:openfw@example.com" })));
    const unsigned = `${hdrB64}.${payB64}`;
    const sig = await crypto.subtle.sign({ name: "ECDSA", hash: "SHA-256" }, privKey, enc.encode(unsigned));
    const jwt = `${unsigned}.${b64uEncode(sig)}`;

    const uaPub = b64uDecode(sub.p256dh);
    const authSec = b64uDecode(sub.auth);
    const eph = await crypto.subtle.generateKey({ name: "ECDH", namedCurve: "P-256" }, true, ["deriveBits"]);
    const asPub = new Uint8Array(await crypto.subtle.exportKey("raw", eph.publicKey));
    const uaKey = await crypto.subtle.importKey("raw", uaPub, { name: "ECDH", namedCurve: "P-256" }, false, []);
    const shared = new Uint8Array(await crypto.subtle.deriveBits({ name: "ECDH", public: uaKey }, eph.privateKey, 256));

    const ikm = await hkdfBits(shared, authSec, concatBytes(enc.encode("WebPush: info\0"), uaPub, asPub), 256);
    const salt = crypto.getRandomValues(new Uint8Array(16));
    const cekBytes = await hkdfBits(ikm, salt, enc.encode("Content-Encoding: aes128gcm\0"), 128);
    const nonce = await hkdfBits(ikm, salt, enc.encode("Content-Encoding: nonce\0"), 96);
    const cek = await crypto.subtle.importKey("raw", cekBytes, "AES-GCM", false, ["encrypt"]);
    const plain = concatBytes(enc.encode(JSON.stringify(payloadObj)), new Uint8Array([0x02]));
    const cipher = new Uint8Array(await crypto.subtle.encrypt({ name: "AES-GCM", iv: nonce }, cek, plain));

    const rs = new Uint8Array([0x00, 0x00, 0x10, 0x00, 65]);
    const body = concatBytes(salt, rs, asPub, cipher);

    const resp = await fetch(sub.endpoint, {
      method: "POST",
      headers: {
        "Authorization": `vapid t=${jwt}, k=${pubB64u}`,
        "Content-Encoding": "aes128gcm",
        "Content-Type": "application/octet-stream",
        "TTL": "300",
        "Urgency": "high",
      },
      body,
    });
    if (resp.status === 404 || resp.status === 410) {
      this.state.storage.sql.exec("DELETE FROM push_subs WHERE endpoint = ?", sub.endpoint);
    }
    return resp.status;
  }

  async broadcastPush(payloadObj) {
    const subs = [...this.state.storage.sql.exec("SELECT endpoint, p256dh, auth FROM push_subs")];
    const results = [];
    for (const s of subs) {
      try {
        results.push(await this.sendWebPush(s, payloadObj));
      } catch {
        results.push(0);
      }
    }
    return results;
  }

  broadcastText(obj) {
    const msg = typeof obj === "string" ? obj : JSON.stringify(obj);
    for (const ws of this.uiSet) {
      try { ws.send(msg); } catch { this.uiSet.delete(ws); }
    }
  }

  async fetch(req) {
    const url = new URL(req.url);

    if (url.pathname === "/_push/key") {
      const { pubB64u } = await this.getVapid();
      return jsonResp({ ok: true, key: pubB64u });
    }
    if (url.pathname === "/_push/sub" && req.method === "POST") {
      const b = await req.json();
      const ep = String(b?.endpoint || "");
      const p256 = String(b?.keys?.p256dh || "");
      const auth = String(b?.keys?.auth || "");
      if (!ep.startsWith("https://") || !p256 || !auth) return jsonResp({ ok: false, error: "bad_sub" }, 400);
      this.state.storage.sql.exec(
        "INSERT OR REPLACE INTO push_subs (endpoint, p256dh, auth, created_at) VALUES (?, ?, ?, ?)",
        ep, p256, auth, Math.floor(Date.now() / 1000)
      );
      return jsonResp({ ok: true });
    }
    if (url.pathname === "/_push/unsub" && req.method === "POST") {
      const b = await req.json();
      const ep = String(b?.endpoint || "");
      if (ep) this.state.storage.sql.exec("DELETE FROM push_subs WHERE endpoint = ?", ep);
      return jsonResp({ ok: true });
    }
    if (url.pathname === "/_push/test" && req.method === "POST") {
      const res = await this.broadcastPush({
        title: "OpenFW MC200 — Test",
        body: "Powiadomienia push działają poprawnie!",
        url: "/?tab=live",
      });
      return jsonResp({ ok: true, sent: res.length, statuses: res });
    }

    if (req.headers.get("Upgrade") !== "websocket") {
      return new Response("Expected WebSocket", { status: 426 });
    }
    const pair = new WebSocketPair();
    const client = pair[0];
    const server = pair[1];
    server.accept();

    if (url.pathname === "/ws/cam") {
      if (this.camWs && this.camWs !== server) {
        try { this.camWs.close(1000, "replaced"); } catch {}
      }
      this.camWs = server;
      this.broadcastText({ type: "cam", online: true });
      if (this.uiSet.size > 0) {
        try {
          server.send(JSON.stringify({ cmd: "live", on: 1 }));
          server.send(JSON.stringify({ cmd: "status" }));
        } catch {}
      }
      server.addEventListener("message", async (ev) => {
        if (typeof ev.data === "string") {
          this.broadcastText(ev.data);
          try {
            const j = JSON.parse(ev.data);
            if (j.type === "alert" && j.motion) {
              const nowMs = Date.now();
              if (nowMs - this.lastPushMs >= 30000) {
                this.lastPushMs = nowMs;
                await this.broadcastPush({
                  title: "MC200: Wykryto ruch!",
                  body: "Kliknij, aby otworzyć podgląd na żywo",
                  url: "/?tab=live",
                });
              }
            }
          } catch {}
        } else {
          for (const ws of this.uiSet) {
            try { ws.send(ev.data); } catch { this.uiSet.delete(ws); }
          }
        }
      });
      server.addEventListener("close", () => {
        if (this.camWs === server) {
          this.camWs = null;
          this.broadcastText({ type: "cam", online: false });
        }
      });
      server.addEventListener("error", () => {
        if (this.camWs === server) {
          this.camWs = null;
          this.broadcastText({ type: "cam", online: false });
        }
      });
      return new Response(null, { status: 101, webSocket: client });
    }

    if (url.pathname === "/ws/ui") {
      this.uiSet.add(server);
      try { server.send(JSON.stringify({ type: "cam", online: !!this.camWs })); } catch {}
      if (this.camWs) {
        try {
          this.camWs.send(JSON.stringify({ cmd: "live", on: 1 }));
          this.camWs.send(JSON.stringify({ cmd: "status" }));
        } catch {}
      }
      server.addEventListener("message", (ev) => {
        if (typeof ev.data === "string" && this.camWs) {
          try { this.camWs.send(ev.data); } catch {}
        }
      });
      const onGone = () => {
        this.uiSet.delete(server);
        if (this.uiSet.size === 0 && this.camWs) {
          try { this.camWs.send(JSON.stringify({ cmd: "live", on: 0 })); } catch {}
        }
      };
      server.addEventListener("close", onGone);
      server.addEventListener("error", onGone);
      return new Response(null, { status: 101, webSocket: client });
    }

    return new Response("Not Found", { status: 404 });
  }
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

    if (path === "/manifest.webmanifest") {
      return new Response(JSON.stringify({
        name: "OpenFW MC200 — R2 & Live",
        short_name: "MC200 Live",
        start_url: "/?tab=live",
        display: "standalone",
        background_color: "#0b0f17",
        theme_color: "#0b0f17",
        icons: [{ src: "/icon.svg", sizes: "any", type: "image/svg+xml" }],
      }), {
        status: 200,
        headers: { "Content-Type": "application/manifest+json; charset=utf-8", "Cache-Control": "no-store" },
      });
    }

    if (path === "/icon.svg") {
      return new Response(
        '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 128 128"><rect width="128" height="128" rx="28" fill="#0b0f17"/><circle cx="64" cy="64" r="34" fill="#1b2434" stroke="#38bdf8" stroke-width="6"/><circle cx="64" cy="64" r="14" fill="#38bdf8"/></svg>',
        { status: 200, headers: { "Content-Type": "image/svg+xml", "Cache-Control": "public, max-age=86400" } }
      );
    }

    if (path === "/sw.js") {
      return new Response(SW_JS, {
        status: 200,
        headers: { "Content-Type": "application/javascript; charset=utf-8", "Cache-Control": "no-store" },
      });
    }

    if (path === "/ws/cam") {
      if (!env.CAM_BRIDGE) return new Response("CAM_BRIDGE binding missing.", { status: 503 });
      const auth = req.headers.get("Authorization") || "";
      const bearer = auth.startsWith("Bearer ") ? auth.slice(7).trim() : (url.searchParams.get("token") || "");
      const expected = String(env.CAM_TOKEN || env.VIEWER_PIN);
      if (!timingSafeEqual(bearer, expected)) {
        return new Response("Unauthorized", { status: 401 });
      }
      const id = env.CAM_BRIDGE.idFromName("default");
      return env.CAM_BRIDGE.get(id).fetch(req);
    }

    if (path === "/ws/ui") {
      if (!env.CAM_BRIDGE) return new Response("CAM_BRIDGE binding missing.", { status: 503 });
      const authed = await verifySession(req, String(env.VIEWER_PIN));
      if (!authed) return new Response("Unauthorized", { status: 401 });
      const id = env.CAM_BRIDGE.idFromName("default");
      return env.CAM_BRIDGE.get(id).fetch(req);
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

      if (path.startsWith("/api/push/")) {
        if (!env.CAM_BRIDGE) return jsonResp({ ok: false, error: "no_bridge" }, 503);
        const id = env.CAM_BRIDGE.idFromName("default");
        const stub = env.CAM_BRIDGE.get(id);
        const mapPath = path === "/api/push/key" ? "/_push/key"
          : path === "/api/push/subscribe" ? "/_push/sub"
          : path === "/api/push/unsubscribe" ? "/_push/unsub"
          : path === "/api/push/test" ? "/_push/test" : "";
        if (!mapPath) return jsonResp({ ok: false, error: "not_found" }, 404);
        const fwdUrl = new URL(req.url);
        fwdUrl.pathname = mapPath;
        return stub.fetch(new Request(fwdUrl.toString(), req));
      }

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

const SW_JS = `self.addEventListener("push", (ev) => {
  let d = { title: "OpenFW MC200", body: "Wykryto zdarzenie", url: "/?tab=live" };
  try { if (ev.data) d = Object.assign(d, ev.data.json()); } catch {}
  ev.waitUntil(self.registration.showNotification(d.title, {
    body: d.body,
    icon: "/icon.svg",
    badge: "/icon.svg",
    tag: "mc200-motion",
    renotify: true,
    data: { url: d.url || "/?tab=live" }
  }));
});
self.addEventListener("notificationclick", (ev) => {
  ev.notification.close();
  const target = (ev.notification.data && ev.notification.data.url) || "/?tab=live";
  ev.waitUntil(clients.matchAll({ type: "window", includeUncontrolled: true }).then((list) => {
    for (const c of list) {
      if ("focus" in c) return c.focus();
    }
    return clients.openWindow(target);
  }));
});`;

const HTML_UI = `<!doctype html>
<html lang="pl">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width,initial-scale=1">
  <meta name="theme-color" content="#0b0f17">
  <link rel="manifest" href="/manifest.webmanifest">
  <link rel="icon" href="/icon.svg">
  <title>OpenFW — R2 Cloud & Live</title>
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
    .topbar { position: sticky; top: 0; z-index: 20; display: flex; flex-wrap: wrap; align-items: center; gap: 8px; padding: 10px 16px; background: rgba(11,15,23,0.92); backdrop-filter: blur(8px); border-bottom: 1px solid var(--border); }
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
    .live-box { display: grid; gap: 12px; }
    .live-stage { width: 100%; aspect-ratio: 16/9; max-height: 70vh; background: #05080d; border: 1px solid var(--border); border-radius: 12px; overflow: hidden; display: flex; align-items: center; justify-content: center; position: relative; }
    .live-stage img { width: 100%; height: 100%; object-fit: contain; display: block; }
    .live-hud { position: absolute; top: 10px; left: 10px; background: rgba(11,15,23,0.78); border: 1px solid var(--border); border-radius: 8px; padding: 4px 10px; font-size: 12px; }
    .live-priv { display: none; text-align: center; color: var(--muted); font-size: 14px; padding: 20px; }
    .ptz-bar { display: flex; flex-wrap: wrap; gap: 8px; align-items: center; justify-content: center; background: var(--card); border: 1px solid var(--border); border-radius: 12px; padding: 12px; }
    .muted { color: var(--muted); font-size: 13px; }
  </style>
</head>
<body>
  <div class="topbar">
    <div class="brand">OpenFW <span>R2 & Live</span></div>
    <button class="btn active" id="nav-r2" style="display:none;">Nagrania R2</button>
    <button class="btn" id="nav-live" style="display:none;">Na żywo (WSS)</button>
    <button class="btn" id="btn-push" style="display:none;">Alerty: OFF</button>
    <button class="btn" id="btn-push-test" style="display:none;">Test Push</button>
    <button class="btn" id="btn-logout" style="display:none;">Wyloguj</button>
  </div>

  <div class="wrap" id="login-view" style="display:none;">
    <form class="login-box" id="login-form">
      <div style="font-weight:600;font-size:15px;">Dostęp do kamery i R2</div>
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

  <div class="wrap" id="live-view" style="display:none;">
    <div class="live-box">
      <div class="live-stage">
        <div class="live-hud" id="live-hud">Tunel: łączenie...</div>
        <div class="live-priv" id="live-priv">Tryb prywatny aktywny — kamera zaparkowana, podgląd wyłączony.</div>
        <img id="live-img" alt="Podgląd na żywo">
      </div>
      <div class="ptz-bar">
        <button class="btn" id="ptz-left">◀ Lewo</button>
        <button class="btn" id="ptz-up">▲ Góra</button>
        <button class="btn" id="ptz-center">⌖ Center</button>
        <button class="btn" id="ptz-down">▼ Dół</button>
        <button class="btn" id="ptz-right">▶ Prawo</button>
        <button class="btn btn-danger" id="btn-siren-toggle">Syrena</button>
        <button class="btn" id="btn-priv-toggle">Prywatność</button>
        <span class="muted" id="live-meta">--</span>
      </div>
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
    let curType = 'all', nextCursor = null, uiWs = null, liveKeepTimer = null, prevBlobUrl = null;
    let camOnline = false, sirenOn = false, privOn = false, frameCnt = 0, fpsVal = 0, swReg = null;
    const loginView = document.getElementById('login-view');
    const appView = document.getElementById('app-view');
    const liveView = document.getElementById('live-view');
    const navR2 = document.getElementById('nav-r2');
    const navLive = document.getElementById('nav-live');
    const btnPush = document.getElementById('btn-push');
    const btnPushTest = document.getElementById('btn-push-test');
    const btnLogout = document.getElementById('btn-logout');
    const grid = document.getElementById('grid');
    const modal = document.getElementById('modal');
    const modalBody = document.getElementById('modal-body');
    const modalTitle = document.getElementById('modal-title');
    const liveImg = document.getElementById('live-img');
    const livePriv = document.getElementById('live-priv');
    const liveHud = document.getElementById('live-hud');
    const liveMeta = document.getElementById('live-meta');

    function urlB64ToU8(s) {
      const p = '='.repeat((4 - (s.length % 4)) % 4);
      const b = atob((s + p).replace(/-/g, '+').replace(/_/g, '/'));
      const a = new Uint8Array(b.length);
      for (let i = 0; i < b.length; i++) a[i] = b.charCodeAt(i);
      return a;
    }

    async function initPushUi() {
      if (!('serviceWorker' in navigator) || !('PushManager' in window)) return;
      try {
        swReg = await navigator.serviceWorker.register('/sw.js');
        const sub = await swReg.pushManager.getSubscription();
        btnPush.textContent = sub ? 'Alerty: ON' : 'Alerty: OFF';
        btnPush.classList.toggle('active', !!sub);
        btnPushTest.style.display = sub ? 'inline-flex' : 'none';
      } catch {}
    }

    btnPush.onclick = async () => {
      if (!swReg) return;
      try {
        const cur = await swReg.pushManager.getSubscription();
        if (cur) {
          await fetch('/api/push/unsubscribe', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ endpoint: cur.endpoint }),
          });
          await cur.unsubscribe();
          btnPush.textContent = 'Alerty: OFF';
          btnPush.classList.remove('active');
          btnPushTest.style.display = 'none';
          return;
        }
        const perm = await Notification.requestPermission();
        if (perm !== 'granted') { alert('Zezwól na powiadomienia w przeglądarce.'); return; }
        const kr = await fetch('/api/push/key').then(r => r.json());
        const sub = await swReg.pushManager.subscribe({
          userVisibleOnly: true,
          applicationServerKey: urlB64ToU8(kr.key),
        });
        await fetch('/api/push/subscribe', {
          method: 'POST',
          headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify(sub.toJSON()),
        });
        btnPush.textContent = 'Alerty: ON';
        btnPush.classList.add('active');
        btnPushTest.style.display = 'inline-flex';
      } catch (e) {
        alert('Błąd subskrypcji Push: ' + (e && e.message ? e.message : e));
      }
    };

    btnPushTest.onclick = async () => {
      await fetch('/api/push/test', { method: 'POST' });
    };

    setInterval(() => { fpsVal = frameCnt; frameCnt = 0; updateHud(); }, 1000);
    function updateHud() {
      liveHud.textContent = (camOnline ? 'Kamera ONLINE' : 'Kamera OFFLINE') + ' • ' + fpsVal + ' fps';
      liveHud.style.color = camOnline ? 'var(--ok)' : 'var(--danger)';
    }

    function sendCamCmd(obj) {
      if (uiWs && uiWs.readyState === 1) uiWs.send(JSON.stringify(obj));
    }

    function connectLiveWs() {
      if (uiWs && (uiWs.readyState === 0 || uiWs.readyState === 1)) return;
      const proto = location.protocol === 'https:' ? 'wss://' : 'ws://';
      uiWs = new WebSocket(proto + location.host + '/ws/ui');
      uiWs.binaryType = 'blob';
      uiWs.onopen = () => {
        sendCamCmd({ cmd: 'live', on: 1 });
        sendCamCmd({ cmd: 'status' });
        if (liveKeepTimer) clearInterval(liveKeepTimer);
        liveKeepTimer = setInterval(() => sendCamCmd({ cmd: 'live', on: 1 }), 15000);
      };
      uiWs.onmessage = (ev) => {
        if (typeof ev.data === 'string') {
          try {
            const j = JSON.parse(ev.data);
            if (j.type === 'cam') { camOnline = !!j.online; updateHud(); }
            if (j.pan !== undefined) {
              sirenOn = !!j.siren; privOn = !!j.privacy;
              document.getElementById('btn-siren-toggle').textContent = sirenOn ? 'Syrena: ON' : 'Syrena: OFF';
              document.getElementById('btn-priv-toggle').textContent = privOn ? 'Prywatność: ON' : 'Prywatność: OFF';
              liveMeta.textContent = 'Pan ' + j.pan + '° • Tilt ' + j.tilt + '° • EV ' + j.ev;
              if (privOn) {
                liveImg.style.display = 'none';
                liveImg.removeAttribute('src');
                if (prevBlobUrl) { URL.revokeObjectURL(prevBlobUrl); prevBlobUrl = null; }
                livePriv.style.display = 'block';
              } else {
                livePriv.style.display = 'none';
                liveImg.style.display = 'block';
              }
            }
          } catch {}
          return;
        }
        if (privOn) return;
        frameCnt++;
        const u = URL.createObjectURL(ev.data);
        liveImg.src = u;
        if (prevBlobUrl) URL.revokeObjectURL(prevBlobUrl);
        prevBlobUrl = u;
      };
      uiWs.onclose = () => {
        camOnline = false; updateHud();
        if (liveKeepTimer) { clearInterval(liveKeepTimer); liveKeepTimer = null; }
        uiWs = null;
        if (liveView.style.display === 'block') {
          setTimeout(() => { if (liveView.style.display === 'block') connectLiveWs(); }, 3000);
        }
      };
    }

    function disconnectLiveWs() {
      if (liveKeepTimer) { clearInterval(liveKeepTimer); liveKeepTimer = null; }
      if (uiWs) {
        sendCamCmd({ cmd: 'live', on: 0 });
        try { uiWs.close(); } catch {}
        uiWs = null;
      }
    }

    navR2.onclick = () => {
      navR2.classList.add('active'); navLive.classList.remove('active');
      appView.style.display = 'block'; liveView.style.display = 'none';
      disconnectLiveWs();
    };
    navLive.onclick = () => {
      navLive.classList.add('active'); navR2.classList.remove('active');
      appView.style.display = 'none'; liveView.style.display = 'block';
      connectLiveWs();
    };

    document.getElementById('ptz-left').onclick = () => sendCamCmd({ cmd: 'ptz', motor: 0, dir: -1 });
    document.getElementById('ptz-right').onclick = () => sendCamCmd({ cmd: 'ptz', motor: 0, dir: 1 });
    document.getElementById('ptz-up').onclick = () => sendCamCmd({ cmd: 'ptz', motor: 1, dir: 1 });
    document.getElementById('ptz-down').onclick = () => sendCamCmd({ cmd: 'ptz', motor: 1, dir: -1 });
    document.getElementById('ptz-center').onclick = () => sendCamCmd({ cmd: 'center' });
    document.getElementById('btn-siren-toggle').onclick = () => sendCamCmd({ cmd: 'siren', on: sirenOn ? 0 : 1 });
    document.getElementById('btn-priv-toggle').onclick = () => sendCamCmd({ cmd: 'privacy', on: privOn ? 0 : 1 });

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
        liveView.style.display = 'none';
        navR2.style.display = 'none';
        navLive.style.display = 'none';
        btnPush.style.display = 'none';
        btnPushTest.style.display = 'none';
        btnLogout.style.display = 'none';
        disconnectLiveWs();
        return;
      }
      const j = await r.json();
      loginView.style.display = 'none';
      navR2.style.display = 'inline-flex';
      navLive.style.display = 'inline-flex';
      if ('PushManager' in window) btnPush.style.display = 'inline-flex';
      btnLogout.style.display = 'inline-flex';
      initPushUi();
      if (new URLSearchParams(location.search).get('tab') === 'live') {
        navLive.click();
      } else {
        appView.style.display = 'block';
      }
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
      disconnectLiveWs();
      await fetch('/api/logout', { method: 'POST' });
      loadList(false);
    };
    loadList(false);
  </script>
</body>
</html>`;

// FrontLink's report server: a Cloudflare Worker that keeps the problem reports games send ([report] upload_url) in an
// R2 bucket, for the developer to download. Players' games only ever POST; listing and downloading need ADMIN_KEY.
//
//   POST /report                 a report zip (at most 10 MB) -> its id
//   GET  /reports?key=ADMIN_KEY  the newest reports (HTML), with download links
//   GET  /report/<id>?key=...    one report's zip
//
// Bindings (wrangler.toml): REPORTS (R2 bucket); secret ADMIN_KEY (`wrangler secret put ADMIN_KEY`).

const MAX_BYTES = 10 * 1024 * 1024;

export default {
  async fetch(request, env) {
    const url = new URL(request.url);
    if (request.method === "POST" && url.pathname === "/report") return receive(request, env);
    if (request.method === "GET" && (url.pathname === "/reports" || url.pathname.startsWith("/report/"))) {
      if (!env.ADMIN_KEY || url.searchParams.get("key") !== env.ADMIN_KEY) return new Response("not allowed\n", { status: 403 });
      if (url.pathname === "/reports") return list(env, url);
      return download(env, decodeURIComponent(url.pathname.slice("/report/".length)));
    }
    return new Response("FrontLink report server\n", { status: 404 });
  },
};

async function receive(request, env) {
  const length = Number(request.headers.get("content-length") || 0);
  if (!length || length > MAX_BYTES) return new Response("too large\n", { status: 413 });
  const body = await request.arrayBuffer();
  const b = new Uint8Array(body);
  // a zip, nothing else: "PK\3\4"
  if (body.byteLength > MAX_BYTES || b.length < 4 || b[0] !== 0x50 || b[1] !== 0x4b || b[2] !== 3 || b[3] !== 4)
    return new Response("not a report\n", { status: 400 });
  const day = new Date().toISOString().slice(0, 10);
  const id = `${day}_${Date.now().toString(36)}${crypto.getRandomValues(new Uint32Array(1))[0].toString(36)}`;
  const version = (request.headers.get("x-frontlink-version") || "?").replace(/[^0-9A-Za-z.\-]/g, "").slice(0, 16);
  await env.REPORTS.put(`reports/${id}.zip`, body, {
    httpMetadata: { contentType: "application/zip" },
    customMetadata: { version, country: (request.cf && request.cf.country) || "?" },
  });
  return new Response(id + "\n", { status: 201 });
}

async function list(env, url) {
  const listed = await env.REPORTS.list({ prefix: "reports/", include: ["customMetadata"], limit: 1000 });
  const items = listed.objects.sort((a, b) => b.uploaded - a.uploaded).slice(0, 200);
  const key = encodeURIComponent(url.searchParams.get("key"));
  const rows = items.map(o => {
    const id = o.key.slice("reports/".length, -4);
    const m = o.customMetadata || {};
    return `<tr><td>${o.uploaded.toISOString().replace("T", " ").slice(0, 19)}</td><td>${m.version || "?"}</td><td>${m.country || "?"}</td>` +
           `<td>${Math.round(o.size / 1024)} KB</td><td><a href="/report/${encodeURIComponent(id)}?key=${key}">${id}.zip</a></td></tr>`;
  }).join("");
  return new Response(`<!DOCTYPE html><meta charset="utf-8"><title>FrontLink reports</title>
<style>body{font:14px Segoe UI,sans-serif;background:#1d1f1a;color:#e4e4dc}a{color:#b9bf6c}td,th{padding:3px 12px;text-align:left}</style>
<h2>FrontLink reports (${items.length})</h2><p>Open a downloaded zip in tools/report_view.html.</p>
<table><tr><th>received (UTC)</th><th>FrontLink</th><th>country</th><th>size</th><th>report</th></tr>${rows}</table>`,
    { headers: { "content-type": "text/html; charset=utf-8" } });
}

async function download(env, id) {
  if (!/^[0-9A-Za-z_\-]+$/.test(id)) return new Response("no such report\n", { status: 404 });
  const o = await env.REPORTS.get(`reports/${id}.zip`);
  if (!o) return new Response("no such report\n", { status: 404 });
  return new Response(o.body, { headers: { "content-type": "application/zip", "content-disposition": `attachment; filename="${id}.zip"` } });
}
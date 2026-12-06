const DEFAULT_UPSTREAM =
  "https://YOUR_WORKER_URL";

const HOP_BY_HOP = new Set([
  "connection",
  "keep-alive",
  "proxy-authenticate",
  "proxy-authorization",
  "te",
  "trailers",
  "transfer-encoding",
  "upgrade",
]);

export function upstreamBase() {
  const raw = process.env.UPSTREAM_BASE ?? DEFAULT_UPSTREAM;
  return raw.replace(/\/$/, "");
}

function upstreamTimeoutMs() {
  const raw = process.env.UPSTREAM_TIMEOUT_MS;
  if (raw) {
    const parsed = Number.parseInt(raw, 10);
    if (Number.isFinite(parsed) && parsed > 0) return parsed;
  }
  return 25_000;
}

function healthUpstreamTimeoutMs() {
  const raw = process.env.HEALTH_UPSTREAM_TIMEOUT_MS;
  if (raw) {
    const parsed = Number.parseInt(raw, 10);
    if (Number.isFinite(parsed) && parsed > 0) return parsed;
  }
  return 5_000;
}

function stripHopByHop(headers) {
  const out = new Headers();
  for (const [name, value] of headers.entries()) {
    if (HOP_BY_HOP.has(name.toLowerCase())) continue;
    if (name.toLowerCase() === "host") continue;
    out.append(name, value);
  }
  return out;
}

async function healthResponse() {
  const started = performance.now();
  const target = `${upstreamBase()}/v1/health`;
  let upstreamReachable = false;
  let upstreamStatus = null;
  try {
    const response = await fetch(target, {
      method: "GET",
      redirect: "manual",
      signal: AbortSignal.timeout(healthUpstreamTimeoutMs()),
    });
    upstreamReachable = true;
    upstreamStatus = response.status;
    await response.body?.cancel();
  } catch {
    upstreamReachable = false;
    upstreamStatus = null;
  }
  const ms = Math.round(performance.now() - started);
  return Response.json({
    ok: true,
    service: "pipbox-relay-proxy",
    host: "vercel",
    upstream_reachable: upstreamReachable,
    upstream_status: upstreamStatus,
    ms,
  });
}

async function proxyToUpstream(request, url) {
  const upstreamUrl = `${upstreamBase()}${url.pathname}${url.search}`;
  const headers = stripHopByHop(request.headers);
  headers.delete("accept-encoding");
  headers.set("accept-encoding", "identity");
  const init = {
    method: request.method,
    headers,
    redirect: "manual",
    signal: AbortSignal.timeout(upstreamTimeoutMs()),
  };
  if (request.method !== "GET" && request.method !== "HEAD") {
    init.body = request.body;
    init.duplex = "half";
  }
  try {
    const upstream = await fetch(upstreamUrl, init);
    const buf = await upstream.arrayBuffer();
    const responseHeaders = stripHopByHop(upstream.headers);
    responseHeaders.delete("content-encoding");
    responseHeaders.delete("content-length");
    responseHeaders.delete("transfer-encoding");
    const noBody =
      request.method === "HEAD" ||
      upstream.status === 204 ||
      upstream.status === 304;
    if (!noBody) {
      responseHeaders.set("content-length", String(buf.byteLength));
    }
    return new Response(noBody ? null : buf, {
      status: upstream.status,
      statusText: upstream.statusText,
      headers: responseHeaders,
    });
  } catch (error) {
    if (error instanceof DOMException && error.name === "TimeoutError") {
      return Response.json({ error: "upstream_timeout" }, { status: 504 });
    }
    if (error instanceof Error && error.name === "AbortError") {
      return Response.json({ error: "upstream_timeout" }, { status: 504 });
    }
    return Response.json({ error: "upstream_unreachable" }, { status: 502 });
  }
}

/** @param {Request} request */
export async function handler(request) {
  const url = new URL(request.url);
  if (url.pathname === "/health" && request.method === "GET") {
    return await healthResponse();
  }
  if (url.pathname.startsWith("/v1/")) {
    return await proxyToUpstream(request, url);
  }
  return Response.json({ error: "not_found" }, { status: 404 });
}

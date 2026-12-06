import assert from "node:assert/strict";
import http from "node:http";
import zlib from "node:zlib";
import { test } from "node:test";
import { handler } from "../lib/handler.mjs";

/**
 * @param {(request: import('node:http').IncomingMessage, response: import('node:http').ServerResponse) => void | Promise<void>} respond
 */
function startMockUpstream(respond) {
  return new Promise((resolve, reject) => {
    const server = http.createServer((req, res) => {
      Promise.resolve(respond(req, res)).catch(reject);
    });
    server.listen(0, "127.0.0.1", () => {
      const { port } = server.address();
      resolve({
        base: `http://127.0.0.1:${port}`,
        close: () =>
          new Promise((done, err) => server.close((e) => (e ? err(e) : done()))),
      });
    });
  });
}

async function readBody(req) {
  if (req.method === "GET" || req.method === "HEAD") return null;
  const chunks = [];
  for await (const chunk of req) {
    chunks.push(chunk);
  }
  return Buffer.concat(chunks);
}

test("GET /health returns 200 and probes upstream", async () => {
  const mock = await startMockUpstream((_req, res) => {
    res.writeHead(401, { "Content-Type": "application/json" });
    res.end("{}");
  });
  const previous = process.env.UPSTREAM_BASE;
  process.env.UPSTREAM_BASE = mock.base;
  try {
    const response = await handler(new Request("http://proxy.test/health"));
    assert.equal(response.status, 200);
    const body = await response.json();
    assert.equal(body.ok, true);
    assert.equal(body.service, "pipbox-relay-proxy");
    assert.equal(body.host, "vercel");
    assert.equal(body.upstream_reachable, true);
    assert.equal(body.upstream_status, 401);
    assert.equal(typeof body.ms, "number");
  } finally {
    if (previous === undefined) delete process.env.UPSTREAM_BASE;
    else process.env.UPSTREAM_BASE = previous;
    await mock.close();
  }
});

test("forwards /v1 requests with method, path, query, and headers", async () => {
  /** @type {{ value: { method: string, url: string, headers: Record<string, string | string[] | undefined>, body: Buffer | null } | null }} */
  const captured = { value: null };
  const mock = await startMockUpstream(async (req, res) => {
    captured.value = {
      method: req.method ?? "GET",
      url: `http://127.0.0.1${req.url}`,
      headers: req.headers,
      body: await readBody(req),
    };
    res.writeHead(200, { "Content-Type": "application/json", "X-Test": "1" });
    res.end('{"ok":true}');
  });
  const previous = process.env.UPSTREAM_BASE;
  process.env.UPSTREAM_BASE = mock.base;
  try {
    const payload = new Uint8Array([1, 2, 3, 4]);
    const response = await handler(
      new Request("http://proxy.test/v1/messages?x=1", {
        method: "POST",
        headers: {
          Authorization: "Bearer test-token",
          "Content-Type": "audio/ogg",
          "Content-Length": String(payload.length),
          Host: "proxy.test",
          Connection: "close",
          "X-Message-Id": "abcd",
          "X-Destination": "telegram",
        },
        body: payload,
      }),
    );
    assert.equal(response.status, 200);
    assert.deepEqual(await response.json(), { ok: true });
    assert.ok(captured.value);
    const snap = captured.value;
    assert.equal(snap.method, "POST");
    assert.equal(new URL(snap.url).pathname, "/v1/messages");
    assert.equal(new URL(snap.url).search, "?x=1");
    assert.equal(snap.headers.authorization, "Bearer test-token");
    assert.equal(snap.headers["accept-encoding"], "identity");
    assert.equal(snap.headers["content-type"], "audio/ogg");
    assert.equal(snap.headers["x-message-id"], "abcd");
    assert.equal(snap.headers["x-destination"], "telegram");
    assert.equal(String(snap.headers.host ?? "").includes("proxy.test"), false);
    assert.deepEqual(new Uint8Array(snap.body), payload);
  } finally {
    if (previous === undefined) delete process.env.UPSTREAM_BASE;
    else process.env.UPSTREAM_BASE = previous;
    await mock.close();
  }
});

test("streams binary audio response headers and body", async () => {
  const audio = new Uint8Array([0x4f, 0x67, 0x67, 0x53]);
  const mock = await startMockUpstream((_req, res) => {
    res.writeHead(200, {
      "Content-Type": "audio/ogg",
      "Content-Length": String(audio.length),
      "Accept-Ranges": "bytes",
    });
    res.end(Buffer.from(audio));
  });
  const previous = process.env.UPSTREAM_BASE;
  process.env.UPSTREAM_BASE = mock.base;
  try {
    const response = await handler(
      new Request(
        "http://proxy.test/v1/messages/0123456789abcdef0123456789abcdef/audio",
        {
          method: "GET",
          headers: { Authorization: "Bearer test-token", Range: "bytes=0-" },
        },
      ),
    );
    assert.equal(response.status, 200);
    assert.equal(response.headers.get("Content-Type"), "audio/ogg");
    assert.equal(response.headers.get("Accept-Ranges"), "bytes");
    assert.equal(response.headers.get("Transfer-Encoding"), null);
    const body = new Uint8Array(await response.arrayBuffer());
    assert.deepEqual(body, audio);
    assert.equal(response.headers.get("Content-Length"), String(audio.length));
    assert.equal(response.headers.get("Content-Encoding"), null);
  } finally {
    if (previous === undefined) delete process.env.UPSTREAM_BASE;
    else process.env.UPSTREAM_BASE = previous;
    await mock.close();
  }
});

test("GET /v1/inbox-lines decodes gzip upstream for client identity and gzip", async () => {
  const plaintext = "line1\nline2\nline3\n";
  const gzipped = zlib.gzipSync(Buffer.from(plaintext, "utf8"));
  /** @type {string | undefined} */
  let upstreamAcceptEncoding;
  const mock = await startMockUpstream((req, res) => {
    upstreamAcceptEncoding = req.headers["accept-encoding"];
    res.writeHead(200, {
      "Content-Type": "text/plain; charset=utf-8",
      "Content-Encoding": "gzip",
      "Content-Length": String(gzipped.length),
    });
    res.end(gzipped);
  });
  const previous = process.env.UPSTREAM_BASE;
  process.env.UPSTREAM_BASE = mock.base;
  try {
    for (const clientAe of ["identity", "gzip"]) {
      const response = await handler(
        new Request("http://proxy.test/v1/inbox-lines", {
          method: "GET",
          headers: {
            Authorization: "Bearer test-token",
            "Accept-Encoding": clientAe,
          },
        }),
      );
      assert.equal(response.status, 200);
      assert.equal(response.headers.get("Content-Encoding"), null);
      assert.equal(
        response.headers.get("Content-Length"),
        String(Buffer.byteLength(plaintext, "utf8")),
      );
      assert.equal(await response.text(), plaintext);
    }
    assert.equal(upstreamAcceptEncoding, "identity");
  } finally {
    if (previous === undefined) delete process.env.UPSTREAM_BASE;
    else process.env.UPSTREAM_BASE = previous;
    await mock.close();
  }
});

test("GET /v1/inbox-lines returns plain text with correct content-length", async () => {
  const plaintext = "line1\nline2\nline3\n";
  const mock = await startMockUpstream((_req, res) => {
    res.writeHead(200, {
      "Content-Type": "text/plain; charset=utf-8",
      "Content-Length": String(Buffer.byteLength(plaintext, "utf8")),
    });
    res.end(plaintext);
  });
  const previous = process.env.UPSTREAM_BASE;
  process.env.UPSTREAM_BASE = mock.base;
  try {
    for (const clientAe of ["identity", "gzip"]) {
      const response = await handler(
        new Request("http://proxy.test/v1/inbox-lines", {
          method: "GET",
          headers: {
            Authorization: "Bearer test-token",
            "Accept-Encoding": clientAe,
          },
        }),
      );
      assert.equal(response.status, 200);
      assert.equal(response.headers.get("Content-Encoding"), null);
      assert.equal(
        response.headers.get("Content-Length"),
        String(Buffer.byteLength(plaintext, "utf8")),
      );
      assert.equal(await response.text(), plaintext);
    }
  } finally {
    if (previous === undefined) delete process.env.UPSTREAM_BASE;
    else process.env.UPSTREAM_BASE = previous;
    await mock.close();
  }
});

test("non-/v1 paths return 404", async () => {
  const response = await handler(new Request("http://proxy.test/telegram/webhook"));
  assert.equal(response.status, 404);
});

test("upstream timeout returns 504 JSON", async () => {
  const mock = await startMockUpstream(async (_req, res) => {
    await new Promise((resolve) => setTimeout(resolve, 500));
    res.writeHead(200);
    res.end("late");
  });
  const previousBase = process.env.UPSTREAM_BASE;
  const previousTimeout = process.env.UPSTREAM_TIMEOUT_MS;
  process.env.UPSTREAM_BASE = mock.base;
  process.env.UPSTREAM_TIMEOUT_MS = "100";
  try {
    const response = await handler(
      new Request("http://proxy.test/v1/inbox-lines", {
        method: "GET",
        headers: { Authorization: "Bearer test-token" },
      }),
    );
    assert.equal(response.status, 504);
    assert.deepEqual(await response.json(), { error: "upstream_timeout" });
  } finally {
    if (previousBase === undefined) delete process.env.UPSTREAM_BASE;
    else process.env.UPSTREAM_BASE = previousBase;
    if (previousTimeout === undefined) delete process.env.UPSTREAM_TIMEOUT_MS;
    else process.env.UPSTREAM_TIMEOUT_MS = previousTimeout;
    await mock.close();
  }
});

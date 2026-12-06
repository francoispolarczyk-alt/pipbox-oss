import { assertEquals, assertExists } from "jsr:@std/assert";
import { handler } from "./main.ts";

type Captured = {
  method: string;
  url: string;
  headers: Record<string, string>;
  body: Uint8Array | null;
};

function startMockUpstream(
  respond: (request: Request) => Response | Promise<Response>,
): Promise<{ base: string; close: () => void }> {
  return new Promise((resolve) => {
    let port = 0;
    const controller = new AbortController();
    const server = Deno.serve(
      {
        hostname: "127.0.0.1",
        port: 0,
        signal: controller.signal,
        onListen({ port: assigned }) {
          port = assigned;
          resolve({
            base: `http://127.0.0.1:${port}`,
            close: () => controller.abort(),
          });
        },
      },
      respond,
    );
    void server.finished.catch(() => undefined);
  });
}

async function readBody(request: Request): Promise<Uint8Array | null> {
  if (request.method === "GET" || request.method === "HEAD") return null;
  const buffer = await request.arrayBuffer();
  return new Uint8Array(buffer);
}

Deno.test("GET /health returns 200 and probes upstream", async () => {
  const mock = await startMockUpstream(() =>
    new Response("{}", { status: 401, headers: { "Content-Type": "application/json" } }),
  );
  const previous = Deno.env.get("UPSTREAM_BASE");
  Deno.env.set("UPSTREAM_BASE", mock.base);
  try {
    const response = await handler(new Request("http://proxy.test/health"));
    assertEquals(response.status, 200);
    const body = await response.json();
    assertEquals(body.ok, true);
    assertEquals(body.service, "pipbox-relay-proxy");
    assertEquals(body.upstream_reachable, true);
    assertEquals(body.upstream_status, 401);
    assertEquals(typeof body.ms, "number");
  } finally {
    if (previous === undefined) Deno.env.delete("UPSTREAM_BASE");
    else Deno.env.set("UPSTREAM_BASE", previous);
    mock.close();
  }
});

Deno.test("forwards /v1 requests with method, path, query, and headers", async () => {
  const captured: { value: Captured | null } = { value: null };
  const mock = await startMockUpstream(async (request) => {
    captured.value = {
      method: request.method,
      url: request.url,
      headers: Object.fromEntries(request.headers.entries()),
      body: await readBody(request),
    };
    return new Response('{"ok":true}', {
      status: 200,
      headers: { "Content-Type": "application/json", "X-Test": "1" },
    });
  });
  const previous = Deno.env.get("UPSTREAM_BASE");
  Deno.env.set("UPSTREAM_BASE", mock.base);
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
        },
        body: payload,
      }),
    );
    assertEquals(response.status, 200);
    assertEquals(await response.json(), { ok: true });
    assertExists(captured.value);
    const snap = captured.value!;
    assertEquals(snap.method, "POST");
    assertEquals(new URL(snap.url).pathname, "/v1/messages");
    assertEquals(new URL(snap.url).search, "?x=1");
    assertEquals(snap.headers.authorization, "Bearer test-token");
    assertEquals(snap.headers["content-type"], "audio/ogg");
    assertEquals(snap.headers["x-message-id"], "abcd");
    assertEquals(snap.headers.host?.includes("proxy.test"), false);
    assertEquals(snap.body, payload);
  } finally {
    if (previous === undefined) Deno.env.delete("UPSTREAM_BASE");
    else Deno.env.set("UPSTREAM_BASE", previous);
    mock.close();
  }
});

Deno.test("streams binary audio response headers and body", async () => {
  const audio = new Uint8Array([0x4f, 0x67, 0x67, 0x53]);
  const mock = await startMockUpstream(() =>
    new Response(audio, {
      status: 200,
      headers: {
        "Content-Type": "audio/ogg",
        "Content-Length": String(audio.length),
        "Accept-Ranges": "bytes",
      },
    }),
  );
  const previous = Deno.env.get("UPSTREAM_BASE");
  Deno.env.set("UPSTREAM_BASE", mock.base);
  try {
    const response = await handler(
      new Request("http://proxy.test/v1/messages/0123456789abcdef0123456789abcdef/audio", {
        method: "GET",
        headers: { Authorization: "Bearer test-token", Range: "bytes=0-" },
      }),
    );
    assertEquals(response.status, 200);
    assertEquals(response.headers.get("Content-Type"), "audio/ogg");
    assertEquals(response.headers.get("Accept-Ranges"), "bytes");
    assertEquals(response.headers.get("Transfer-Encoding"), null);
    const body = new Uint8Array(await response.arrayBuffer());
    assertEquals(body, audio);
    const contentLength = response.headers.get("Content-Length");
    assertEquals(contentLength === null || contentLength === String(audio.length), true);
  } finally {
    if (previous === undefined) Deno.env.delete("UPSTREAM_BASE");
    else Deno.env.set("UPSTREAM_BASE", previous);
    mock.close();
  }
});

Deno.test("non-/v1 paths return 404", async () => {
  const response = await handler(new Request("http://proxy.test/telegram/webhook"));
  assertEquals(response.status, 404);
});

Deno.test("upstream timeout returns 504 JSON", async () => {
  const mock = await startMockUpstream(async () => {
    await new Promise((resolve) => setTimeout(resolve, 500));
    return new Response("late", { status: 200 });
  });
  const previousBase = Deno.env.get("UPSTREAM_BASE");
  const previousTimeout = Deno.env.get("UPSTREAM_TIMEOUT_MS");
  Deno.env.set("UPSTREAM_BASE", mock.base);
  Deno.env.set("UPSTREAM_TIMEOUT_MS", "100");
  try {
    const response = await handler(
      new Request("http://proxy.test/v1/inbox-lines", {
        method: "GET",
        headers: { Authorization: "Bearer test-token" },
      }),
    );
    assertEquals(response.status, 504);
    assertEquals(await response.json(), { error: "upstream_timeout" });
  } finally {
    if (previousBase === undefined) Deno.env.delete("UPSTREAM_BASE");
    else Deno.env.set("UPSTREAM_BASE", previousBase);
    if (previousTimeout === undefined) Deno.env.delete("UPSTREAM_TIMEOUT_MS");
    else Deno.env.set("UPSTREAM_TIMEOUT_MS", previousTimeout);
    mock.close();
  }
});

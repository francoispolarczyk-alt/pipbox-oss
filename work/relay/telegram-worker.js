import { pairGroup, telegramDestination } from "./telegram-groups.js";
// Zero-fee Telegram relay: Ogg/Opus passes through unchanged; the ESP32 converts audio.
// Keep all credentials in Worker secrets, never in source.
const MAX_AUDIO_BYTES = 2_000_000;
const MAX_TELEGRAM_VOICE_SECONDS = 30;
const ID_PATTERN = /^[0-9a-f]{32}$/;

function json(data, status = 200) {
  return Response.json(data, {
    status,
    headers: { "cache-control": "no-store" },
  });
}

function secretEquals(left, right) {
  if (typeof left !== "string" || typeof right !== "string") return false;
  const a = new TextEncoder().encode(left);
  const b = new TextEncoder().encode(right);
  if (a.length !== b.length) return false;
  let difference = 0;
  for (let i = 0; i < a.length; i += 1) difference |= a[i] ^ b[i];
  return difference === 0;
}

async function readBoundedBody(stream, maxBytes) {
  if (!stream) return { bytes: null, tooLarge: false };
  const reader = stream.getReader();
  const chunks = [];
  let size = 0;
  while (true) {
    const { done, value } = await reader.read();
    if (done) break;
    size += value.byteLength;
    if (size > maxBytes) {
      await reader.cancel();
      return { bytes: null, tooLarge: true };
    }
    chunks.push(value);
  }
  const bytes = new Uint8Array(size);
  let offset = 0;
  for (const chunk of chunks) {
    bytes.set(chunk, offset);
    offset += chunk.byteLength;
  }
  return { bytes: bytes.buffer, tooLarge: false };
}

function lengthExceeds(headers, maximum) {
  const declared = headers.get("content-length");
  return declared !== null && Number(declared) > maximum;
}

function caller(request, env) {
  const authorization = request.headers.get("authorization") || "";
  if (!authorization.startsWith("Bearer ")) return null;
  const token = authorization.slice(7);
  if (env.BOX_A_TOKEN && secretEquals(token, env.BOX_A_TOKEN)) return "box-a";
  if (env.BOX_B_TOKEN && secretEquals(token, env.BOX_B_TOKEN)) return "box-b";
  return null;
}

function otherBox(box) {
  return box === "box-a" ? "box-b" : "box-a";
}

function isWav(bytes) {
  if (bytes.byteLength < 44) return false;
  const head = new Uint8Array(bytes, 0, 12);
  const text = (start, length) =>
    String.fromCharCode(...head.subarray(start, start + length));
  return text(0, 4) === "RIFF" && text(8, 4) === "WAVE";
}

function isOpus(bytes) {
  if (bytes.byteLength < 47) return false;
  const p = new Uint8Array(bytes);
  const offset = 27 + p[26];
  return p[0] === 79 && p[1] === 103 && p[2] === 103 && p[3] === 83 &&
    p[4] === 0 && (p[5] & 2) !== 0 && p[26] > 0 && offset + 19 <= p.length &&
    new TextDecoder().decode(p.subarray(offset, offset + 8)) === "OpusHead" &&
    p[offset + 8] === 1 && (p[offset + 9] === 1 || p[offset + 9] === 2) && p[offset + 18] === 0;
}

function telegramApi(env, method) {
  if (!env.TELEGRAM_BOT_TOKEN) throw new Error("telegram_not_configured");
  return `https://api.telegram.org/bot${env.TELEGRAM_BOT_TOKEN}/${method}`;
}

async function sendTelegramText(env, chatId, text) {
  const response = await fetch(telegramApi(env, "sendMessage"), {
    method: "POST",
    headers: { "content-type": "application/json" },
    body: JSON.stringify({ chat_id: chatId, text }),
  });
  if (!response.ok) throw new Error("telegram_send_failed");
  const result = await response.json();
  if (!result.ok) throw new Error("telegram_send_failed");
}

function randomCode() {
  const bytes = crypto.getRandomValues(new Uint8Array(18));
  return Array.from(bytes, (byte) => byte.toString(16).padStart(2, "0")).join("");
}

async function sha256Hex(value) {
  const digest = await crypto.subtle.digest("SHA-256", new TextEncoder().encode(value));
  return Array.from(new Uint8Array(digest), (byte) => byte.toString(16).padStart(2, "0")).join("");
}

async function telegramUpdateId(updateId) {
  return (await sha256Hex(`pipbox-telegram:${updateId}`)).slice(0, 32);
}

async function createTelegramInvite(env, boxId, role = "member") {
  const code = randomCode();
  const codeHash = await sha256Hex(code);
  const now = Date.now();
  await env.DB.prepare(
    "INSERT INTO telegram_invites (code_hash, box_id, role, created_at, expires_at) VALUES (?, ?, ?, ?, ?)"
  ).bind(codeHash, boxId, role, now, now + 15 * 60 * 1000).run();
  return `https://t.me/${env.TELEGRAM_BOT_USERNAME}?start=${code}`;
}

async function createOwnerInvite(request, env) {
  if (request.method !== "POST") return json({ error: "method_not_allowed" }, 405);
  const authorization = request.headers.get("authorization") || "";
  if (!env.TELEGRAM_ADMIN_SECRET || !secretEquals(authorization, `Bearer ${env.TELEGRAM_ADMIN_SECRET}`)) {
    return json({ error: "unauthorized" }, 401);
  }
  let body;
  try {
    if (lengthExceeds(request.headers, 512)) return json({ error: "request_too_large" }, 413);
    const bounded = await readBoundedBody(request.body, 512);
    if (bounded.tooLarge) return json({ error: "request_too_large" }, 413);
    if (!bounded.bytes) return json({ error: "invalid_request" }, 400);
    body = JSON.parse(new TextDecoder().decode(bounded.bytes));
  } catch (_error) {
    return json({ error: "invalid_request" }, 400);
  }
  if (!body || (body.box !== "box-a" && body.box !== "box-b")) {
    return json({ error: "invalid_box" }, 400);
  }
  if (!env.TELEGRAM_BOT_TOKEN || !env.TELEGRAM_BOT_USERNAME) {
    return json({ error: "telegram_not_configured" }, 503);
  }
  const owner = await env.DB.prepare(
    "SELECT chat_id FROM telegram_chats WHERE box_id = ? AND role = 'owner'"
  ).bind(body.box).first();
  if (owner) return json({ error: "owner_already_paired" }, 409);
  const inviteUrl = await createTelegramInvite(env, body.box, "owner");
  return json({ inviteUrl, expiresInSeconds: 900 });
}

async function pairTelegramChat(env, chatId, firstName, boxId, role) {
  const existing = await env.DB.prepare(
    "SELECT box_id, role FROM telegram_chats WHERE chat_id = ?"
  ).bind(chatId).first();
  if (existing) {
    if (existing.box_id === boxId) return "already_paired";
    return "paired_elsewhere";
  }
  await env.DB.prepare(
    "INSERT INTO telegram_chats (chat_id, box_id, first_name, role, created_at) VALUES (?, ?, ?, ?, ?)"
  ).bind(chatId, boxId, firstName || "", role, Date.now()).run();
  return "paired";
}

async function redeemTelegramInvite(env, chatId, firstName, code) {
  const codeHash = await sha256Hex(code);
  const now = Date.now();
  const candidate = await env.DB.prepare(
    "SELECT box_id, role FROM telegram_invites WHERE code_hash = ? AND used_at IS NULL AND expires_at > ?"
  ).bind(codeHash, now).first();
  if (!candidate) {
    const existing = await env.DB.prepare(
      "SELECT box_id FROM telegram_chats WHERE chat_id = ?"
    ).bind(chatId).first();
    return existing ? "already_paired" : "invalid_invite";
  }
  if (candidate.role === "owner") {
    const owner = await env.DB.prepare(
      "SELECT chat_id FROM telegram_chats WHERE box_id = ? AND role = 'owner'"
    ).bind(candidate.box_id).first();
    if (owner && owner.chat_id !== chatId) return "owner_already_claimed";
  }
  const invite = await env.DB.prepare(
    "UPDATE telegram_invites SET used_at = ?, used_by_chat_id = ? " +
      "WHERE code_hash = ? AND used_at IS NULL AND expires_at > ? RETURNING box_id, role"
  ).bind(now, chatId, codeHash, now).first();
  if (!invite) return "invalid_invite";
  return pairTelegramChat(env, chatId, firstName, invite.box_id, invite.role);
}

async function handleTelegramCommand(env, message, text) {
  const chatId = String(message.chat.id);
  const firstName = message.from?.first_name || "";
  const command = text.trim().split(/\s+/, 2);
  const [commandName, addressedBot] = command[0].split("@");
  if (addressedBot && addressedBot.toLowerCase() !== env.TELEGRAM_BOT_USERNAME?.toLowerCase()) return;
  const name = commandName.toLowerCase();
  const argument = command[1] || "";

  if (message.chat.type !== "private") {
    if (name === "/pair") await pairGroup(env, message, argument);
    return;
  }

  if (name === "/start") {
    if (argument) {
      const result = await redeemTelegramInvite(env, chatId, firstName, argument);
      const reply = result === "paired" || result === "already_paired"
        ? "You’re connected to Pipbox. Send a voice note to leave a message."
        : result === "owner_already_claimed"
          ? "This box already has an owner account. Ask that owner for an invite link."
        : result === "paired_elsewhere"
          ? "This Telegram account is already paired to another box. Ask the box owner for help."
          : "That invite has expired or was already used. Ask the box owner for a new one.";
      await sendTelegramText(env, chatId, reply);
      return;
    }
    await sendTelegramText(env, chatId, "Hi! Ask the Pipbox owner for a private invite link to connect this account.");
    return;
  }

  const pairing = await env.DB.prepare(
    "SELECT box_id, role FROM telegram_chats WHERE chat_id = ?"
  ).bind(chatId).first();
  if (pairing?.role === "owner" && name === "/group") {
    const code = randomCode();
    await env.DB.prepare("INSERT INTO telegram_group_codes (code_hash, box_id, owner_user_id, expires_at) VALUES (?, ?, ?, ?)")
      .bind(await sha256Hex(code), pairing.box_id, chatId, Date.now()+900000).run();
    await sendTelegramText(env, chatId, `Add @${env.TELEGRAM_BOT_USERNAME} as an admin in your family group. Then send this command there yourself within 15 minutes:\n/pair@${env.TELEGRAM_BOT_USERNAME} ${code}\nThis selects the group for box replies. Everyone in that group can send voice notes to the box.`);
    return;
  }
  if (pairing?.role === "owner" && name === "/useprivate") {
    await env.DB.batch([
      env.DB.prepare("INSERT INTO telegram_routes (box_id, chat_id) VALUES (?, ?) ON CONFLICT(box_id) DO UPDATE SET chat_id = excluded.chat_id").bind(pairing.box_id, chatId),
      env.DB.prepare("DELETE FROM telegram_chats WHERE box_id = ? AND chat_id LIKE '-%'").bind(pairing.box_id),
      env.DB.prepare("UPDATE telegram_group_codes SET expires_at = ? WHERE box_id = ? AND used_at IS NULL").bind(Date.now(), pairing.box_id),
    ]);
    await sendTelegramText(env, chatId, "Private mode selected. Box replies come here; previously paired groups are disconnected. Already queued notes remain until played.");
    return;
  }
  if (name === "/help") {
    await sendTelegramText(env, chatId, pairing
      ? "Send a voice note (up to 30 seconds) to your Pipbox. Owners: /group links a family group; /useprivate returns to private chat."
      : "Ask a Pipbox owner for an invite link, then open it and press Start.");
    return;
  }
  if (name === "/invite" && pairing?.role === "owner") {
    const link = await createTelegramInvite(env, pairing.box_id);
    await sendTelegramText(env, chatId, `Share this one-time invite link. It expires in 15 minutes: ${link}`);
    return;
  }
  if (!pairing) {
    if (message.chat.type !== "private") return json({ ok: true });
    await sendTelegramText(env, chatId, "This account is not paired yet. Ask the Pipbox owner for an invite link.");
    return;
  }
  await sendTelegramText(env, chatId, "I can receive voice notes here. Use /help for instructions.");
}

async function telegramVoiceToBox(env, message, updateId, pairing) {
  const voice = message.voice;
  const chatId = String(message.chat.id);
  if (!voice?.file_id || !Number.isFinite(voice.duration)) {
    await sendTelegramText(env, chatId, "I couldn’t read that voice note. Please try sending it again.");
    return true;
  }
  if (voice.duration > MAX_TELEGRAM_VOICE_SECONDS) {
    await sendTelegramText(env, chatId, "That voice note is longer than 30 seconds. Please send a shorter one.");
    return true;
  }
  const id = await telegramUpdateId(updateId);
  const existing = await env.DB.prepare(
    "SELECT id, stored_at FROM telegram_messages WHERE id = ?"
  ).bind(id).first();
  if (existing?.stored_at != null) {
    await sendTelegramText(env, chatId, "Your voice note is already in the box’s message queue.");
    return true;
  }

  const fileInfoResponse = await fetch(telegramApi(env, "getFile"), {
    method: "POST",
    headers: { "content-type": "application/json" },
    body: JSON.stringify({ file_id: voice.file_id }),
  });
  if (!fileInfoResponse.ok) throw new Error("telegram_file_lookup_failed");
  const fileInfo = await fileInfoResponse.json();
  const filePath = fileInfo.result?.file_path;
  if (!fileInfo.ok || !filePath) throw new Error("telegram_file_lookup_failed");
  const sourceResponse = await fetch(
    `https://api.telegram.org/file/bot${env.TELEGRAM_BOT_TOKEN}/${filePath}`
  );
  if (!sourceResponse.ok) throw new Error("telegram_file_download_failed");
  if (lengthExceeds(sourceResponse.headers, MAX_AUDIO_BYTES)) throw new Error("telegram_audio_too_large");
  const source = await readBoundedBody(sourceResponse.body, MAX_AUDIO_BYTES);
  if (source.tooLarge || !source.bytes || !isOpus(source.bytes)) {
    throw new Error("invalid_telegram_audio");
  }

  const ogg = source.bytes;

  const key = `audio/${id}`;
  try {
    await env.DB.prepare(
      "INSERT INTO telegram_messages (id, chat_id, recipient, created_at, stored_at, bytes) VALUES (?, ?, ?, MAX(?, COALESCE((SELECT MAX(created_at)+1 FROM telegram_messages WHERE recipient = ?), 0)), NULL, ?) ON CONFLICT(id) DO NOTHING"
    ).bind(
      id,
      chatId,
      pairing.box_id,
      Date.now(),
      pairing.box_id,
      ogg.byteLength,
    ).run();
  } catch (error) {
    const concurrent = await env.DB.prepare(
      "SELECT id, stored_at FROM telegram_messages WHERE id = ?"
    ).bind(id).first();
    if (concurrent?.stored_at === null) return false;
    if (!concurrent) throw error;
    await sendTelegramText(env, chatId, "Your voice note is already in the box’s message queue.");
    return true;
  }
  try {
    await env.AUDIO.put(key, ogg);
    await env.DB.prepare(
      "UPDATE telegram_messages SET stored_at = ? WHERE id = ? AND stored_at IS NULL"
    ).bind(Date.now(), id).run();
  } catch (error) {
    // Leave a pending reservation for Telegram's retry to finish. Deleting
    // here could remove a concurrent retry's successfully stored message.
    throw error;
  }
  await sendTelegramText(env, chatId, "Voice note sent to the box.");
  return true;
}

async function telegramWebhook(request, env) {
  if (request.method !== "POST") return json({ error: "method_not_allowed" }, 405);
  const contentLength = Number(request.headers.get("content-length"));
  if (contentLength > 64_000) return json({ error: "request_too_large" }, 413);
  const supplied = request.headers.get("x-telegram-bot-api-secret-token") || "";
  if (!env.TELEGRAM_WEBHOOK_SECRET || !secretEquals(supplied, env.TELEGRAM_WEBHOOK_SECRET)) {
    return json({ error: "unauthorized" }, 401);
  }
  if (!env.TELEGRAM_BOT_TOKEN) return json({ error: "telegram_not_configured" }, 503);
  let update;
  try {
    const bounded = await readBoundedBody(request.body, 64_000);
    if (bounded.tooLarge) return json({ error: "request_too_large" }, 413);
    if (!bounded.bytes) return json({ error: "invalid_request" }, 400);
    update = JSON.parse(new TextDecoder().decode(bounded.bytes));
  } catch (_error) {
    return json({ error: "invalid_request" }, 400);
  }
  const message = update.message;
  if (!message || message.from?.is_bot || message.sender_chat ||
      !["private", "group", "supergroup"].includes(message.chat?.type) ||
      !Number.isSafeInteger(update.update_id)) return json({ ok: true });
  const chatId = String(message.chat?.id || "");
  if (!chatId) return json({ ok: true });

  if (typeof message.text === "string" && message.text.startsWith("/")) {
    await handleTelegramCommand(env, message, message.text);
    return json({ ok: true });
  }
  const pairing = await env.DB.prepare(
    "SELECT box_id FROM telegram_chats WHERE chat_id = ?"
  ).bind(chatId).first();
  if (!pairing) {
    if (message.chat.type !== "private") return json({ ok: true });
    await sendTelegramText(env, chatId, "This account is not paired yet. Ask the Pipbox owner for an invite link.");
    return json({ ok: true });
  }
  if (message.voice) {
    const stored = await telegramVoiceToBox(env, message, update.update_id, pairing);
    if (!stored) return json({ error: "message_storage_pending" }, 503);
    return json({ ok: true });
  }
  if (message.chat.type === "private") await sendTelegramText(env, chatId, "Please send a voice note.");
  return json({ ok: true });
}

async function uploadToTelegram(request, env, box) {
  const id = request.headers.get("x-message-id") || "";
  if (!ID_PATTERN.test(id)) return json({ error: "invalid_message_id" }, 400);
  if (request.headers.get("content-type")?.split(";")[0] !== "audio/ogg") {
    return json({ error: "audio_ogg_required" }, 415);
  }
  if (!env.TELEGRAM_BOT_TOKEN) {
    return json({ error: "telegram_delivery_not_configured" }, 503);
  }
  if (lengthExceeds(request.headers, MAX_AUDIO_BYTES)) return json({ error: "audio_too_large" }, 413);
  const bounded = await readBoundedBody(request.body, MAX_AUDIO_BYTES);
  if (bounded.tooLarge) return json({ error: "audio_too_large" }, 413);
  const ogg = bounded.bytes;
  if (!ogg) return json({ error: "audio_ogg_required" }, 400);
  if (!isOpus(ogg)) return json({ error: "invalid_ogg_opus" }, 400);

  let delivery = await env.DB.prepare(
    "SELECT chat_id, sent_at FROM telegram_outbound_messages WHERE id = ? AND sender = ?"
  ).bind(id, box).first();
  if (delivery?.sent_at !== null && delivery?.sent_at !== undefined) {
    return json({ id, recipient: "telegram", duplicate: true });
  }
  if (!delivery) {
    const owner = await telegramDestination(env, box);
    if (!owner) return json({ error: "telegram_not_paired" }, 409);
    await env.DB.prepare(
      "INSERT INTO telegram_outbound_messages (id, sender, chat_id, created_at, bytes) " +
        "VALUES (?, ?, ?, ?, ?) ON CONFLICT(id, sender) DO NOTHING"
    ).bind(id, box, owner.chat_id, Date.now(), ogg.byteLength).run();
    delivery = await env.DB.prepare(
      "SELECT chat_id, sending_at, sent_at FROM telegram_outbound_messages WHERE id = ? AND sender = ?"
    ).bind(id, box).first();
  }
  if (!delivery) return json({ error: "delivery_not_recorded" }, 503);
  const stillPaired = await env.DB.prepare("SELECT chat_id FROM telegram_chats WHERE chat_id = ? AND box_id = ?").bind(delivery.chat_id, box).first();
  if (!stillPaired) return json({ error: "destination_disconnected" }, 409);

  const now = Date.now();
  const claimed = await env.DB.prepare(
    "UPDATE telegram_outbound_messages SET sending_at = ? " +
      "WHERE id = ? AND sender = ? AND sent_at IS NULL AND (sending_at IS NULL OR sending_at < ?) " +
      "RETURNING chat_id"
  ).bind(now, id, box, now - 120_000).first();
  if (!claimed) return json({ error: "delivery_in_progress" }, 503);

  const form = new FormData();
  form.set("chat_id", claimed.chat_id);
  form.set("voice", new Blob([ogg], { type: "audio/ogg" }), `${id}.ogg`);
  const telegramResponse = await fetch(telegramApi(env, "sendVoice"), {
    method: "POST",
    body: form,
  });
  if (!telegramResponse.ok) return json({ error: "telegram_delivery_failed" }, 503);
  const sent = await telegramResponse.json();
  if (!sent.ok || !sent.result?.message_id) return json({ error: "telegram_delivery_failed" }, 503);
  await env.DB.prepare(
    "UPDATE telegram_outbound_messages SET sent_at = ?, sending_at = NULL, telegram_message_id = ? WHERE id = ? AND sender = ?"
  ).bind(Date.now(), String(sent.result.message_id), id, box).run();
  return json({ id, recipient: "telegram", duplicate: false }, 201);
}

async function inbox(env, box) {
  const result = await env.DB.prepare(
      "SELECT id, sender, created_at, bytes FROM (" +
      "SELECT id, sender, created_at, bytes FROM messages WHERE recipient = ? AND played_at IS NULL AND stored_at IS NOT NULL " +
      "UNION ALL " +
      "SELECT id, 'telegram' AS sender, created_at, bytes FROM telegram_messages WHERE recipient = ? AND played_at IS NULL AND stored_at IS NOT NULL" +
      ") ORDER BY created_at, id LIMIT 30"
  ).bind(box, box).all();
  return json({ messages: result.results || [] });
}

async function telegramServiceReady(env, box) {
  if (!env.TELEGRAM_BOT_TOKEN || !env.TELEGRAM_WEBHOOK_SECRET) return false;
  const destination = await telegramDestination(env, box);
  return Boolean(destination);
}

async function inboxLines(env, box) {
  // Same gate as GET /v1/health with X-Destination: telegram, so the box can
  // stop calling health on its own timer. 503 leaves the text listing unused.
  if (!(await telegramServiceReady(env, box))) return json({ ready: false, box }, 503);
  const result = await env.DB.prepare(
    "SELECT id, created_at FROM (" +
      "SELECT id, created_at FROM messages WHERE recipient = ? AND played_at IS NULL AND stored_at IS NOT NULL " +
      "UNION ALL " +
      "SELECT id, created_at FROM telegram_messages WHERE recipient = ? AND played_at IS NULL AND stored_at IS NOT NULL" +
      ") ORDER BY created_at, id LIMIT 30"
  ).bind(box, box).all();
  const lines = (result.results || []).map(
    (row) => `${row.created_at} ${row.id}`
  );
  return new Response(lines.join("\n") + (lines.length ? "\n" : ""), {
    headers: {
      "content-type": "text/plain; charset=utf-8",
      "cache-control": "no-store",
      "x-pipbox-ready": "true",
    },
  });
}

async function audio(env, box, id) {
  const row = await env.DB.prepare(
    "SELECT recipient, bytes, played_at, stored_at FROM messages WHERE id = ?"
  ).bind(id).first();
  const telegramRow = row ? null : await env.DB.prepare(
    "SELECT recipient, bytes, played_at, stored_at FROM telegram_messages WHERE id = ?"
  ).bind(id).first();
  const message = row || telegramRow;
  if (!message || message.recipient !== box || message.played_at !== null) {
    return json({ error: "not_found" }, 404);
  }
  if (message.stored_at === null) return json({ error: "audio_not_ready" }, 503);
  const body = await env.AUDIO.get(`audio/${id}`, { type: "stream" });
  // KV can take time to propagate after a new upload. Let the box retry.
  if (!body) return json({ error: "audio_not_ready" }, 503);
  return new Response(body, {
    headers: {
      "content-type": telegramRow ? "audio/ogg" : "audio/wav",
      "content-length": String(message.bytes),
      "cache-control": "no-store",
    },
  });
}

async function played(env, box, id) {
  const row = await env.DB.prepare(
    "SELECT recipient, stored_at FROM messages WHERE id = ?"
  ).bind(id).first();
  const telegramRow = row ? null : await env.DB.prepare(
    "SELECT recipient, stored_at FROM telegram_messages WHERE id = ?"
  ).bind(id).first();
  const message = row || telegramRow;
  if (!message || message.recipient !== box) return json({ error: "not_found" }, 404);
  if (message.stored_at === null) return json({ error: "audio_not_ready" }, 503);
  if (row) {
    await env.DB.prepare(
      "UPDATE messages SET played_at = COALESCE(played_at, ?) " +
        "WHERE id = ? AND recipient = ?"
    ).bind(Date.now(), id, box).run();
  } else {
    await env.DB.prepare(
      "UPDATE telegram_messages SET played_at = COALESCE(played_at, ?) " +
        "WHERE id = ? AND recipient = ?"
    ).bind(Date.now(), id, box).run();
  }
  // A repeated acknowledgement is successful too: the box may have missed
  // the first response and must be able to clear its local unread copy.
  // Report a failed deletion so the box keeps its receipt and retries it.
  await env.AUDIO.delete(`audio/${id}`);
  return json({ id, played: true });
}

async function health(request, env, box) {
  const destination = request.headers.get("x-destination") || "box";
  if (destination === "telegram") {
    if (!(await telegramServiceReady(env, box))) return json({ ready: false, box }, 503);
    return json({ ready: true, box, destination });
  }
  if (destination !== "box") return json({ error: "invalid_destination" }, 400);
  return json({ ready: true, box, destination });
}

export default {
  async fetch(request, env) {
    try {
      const url = new URL(request.url);
      if (url.pathname === "/telegram/admin/owner-invite") {
        return await createOwnerInvite(request, env);
      }
      if (url.pathname === "/telegram/webhook") {
        return await telegramWebhook(request, env);
      }
      const box = caller(request, env);
      if (!box) return json({ error: "unauthorized" }, 401);
      if (request.method === "GET" && url.pathname === "/v1/health") {
        return await health(request, env, box);
      }
      if (request.method === "POST" && url.pathname === "/v1/messages") {
        const destination = request.headers.get("x-destination") || "box";
        if (destination === "telegram") return await uploadToTelegram(request, env, box);
        return json({ error: "telegram_destination_required" }, 400);
      }
      if (request.method === "GET" && url.pathname === "/v1/inbox") {
        return await inbox(env, box);
      }
      if (request.method === "GET" && url.pathname === "/v1/inbox-lines") {
        return await inboxLines(env, box);
      }
      const audioMatch = url.pathname.match(/^\/v1\/messages\/([0-9a-f]{32})\/audio$/);
      if (request.method === "GET" && audioMatch) {
        return await audio(env, box, audioMatch[1]);
      }
      const playedMatch = url.pathname.match(/^\/v1\/messages\/([0-9a-f]{32})\/played$/);
      if (request.method === "POST" && playedMatch) {
        return await played(env, box, playedMatch[1]);
      }
      return json({ error: "not_found" }, 404);
    } catch (_error) {
      const url = new URL(request.url);
      console.error(JSON.stringify({ event: "voicebox_worker_error", method: request.method, path: url.pathname }));
      return json({ error: "server_error" }, 500);
    }
  },
};

// Explicit owner-controlled group pairing for the two-box pilot.
async function api(env, method, body) {
  const response = await fetch(`https://api.telegram.org/bot${env.TELEGRAM_BOT_TOKEN}/${method}`, {
    method: "POST", headers: { "content-type": "application/json" }, body: JSON.stringify(body),
  });
  if (!response.ok) throw new Error("telegram_api_failed");
  const result = await response.json();
  if (!result.ok) throw new Error("telegram_api_failed");
  return result.result;
}
async function say(env, chatId, text) { await api(env, "sendMessage", { chat_id: chatId, text }); }
async function hash(code) {
  return Array.from(new Uint8Array(await crypto.subtle.digest("SHA-256", new TextEncoder().encode(code))),
    b => b.toString(16).padStart(2, "0")).join("");
}
export async function telegramDestination(env, box) {
  const route = await env.DB.prepare(
    "SELECT c.chat_id FROM telegram_routes r JOIN telegram_chats c ON c.chat_id = r.chat_id AND c.box_id = r.box_id WHERE r.box_id = ?"
  ).bind(box).first();
  if (route) return route;
  return env.DB.prepare("SELECT chat_id FROM telegram_chats WHERE box_id = ? AND role = 'owner'").bind(box).first();
}
export async function pairGroup(env, message, code) {
  const chat = message.chat;
  if (!["group", "supergroup"].includes(chat.type) || message.sender_chat ||
      message.from?.is_bot || !Number.isSafeInteger(message.from?.id) || !/^[0-9a-f]{36}$/.test(code)) return;
  const chatId = String(chat.id), userId = String(message.from.id), codeHash = await hash(code);
  const candidate = await env.DB.prepare(
    "SELECT box_id, owner_user_id, expires_at, used_at, chat_id FROM telegram_group_codes WHERE code_hash = ?"
  ).bind(codeHash).first();
  if (!candidate || candidate.expires_at <= Date.now() || candidate.owner_user_id !== userId ||
      (candidate.used_at !== null && candidate.chat_id !== chatId)) {
    await say(env, chatId, "This pairing code is invalid, expired or belongs to another owner."); return;
  }
  const owner = await env.DB.prepare("SELECT chat_id FROM telegram_chats WHERE box_id = ? AND role = 'owner'")
    .bind(candidate.box_id).first();
  if (owner?.chat_id !== userId) return;
  const previous = await env.DB.prepare("SELECT box_id FROM telegram_chats WHERE chat_id = ?").bind(chatId).first();
  if (previous && previous.box_id !== candidate.box_id) {
    await say(env, chatId, "This group is already linked to a different box."); return;
  }
  if (candidate.used_at !== null) {
    await say(env, chatId, "This pairing command was already completed. Use /group privately for a new code if needed."); return;
  }
  const me = await api(env, "getMe", {});
  const bot = await api(env, "getChatMember", { chat_id: chatId, user_id: me.id });
  const adult = await api(env, "getChatMember", { chat_id: chatId, user_id: message.from.id });
  if (bot.status !== "administrator" || !["administrator", "creator"].includes(adult.status)) {
    await say(env, chatId, "The box owner and Pipbox bot must both be group admins to pair this group."); return;
  }
  const now = Date.now(), box = candidate.box_id;
  // All three SQL statements run in one transaction. A concurrently redeemed
  // code cannot select another group or change the route on a retry.
  const valid = "EXISTS (SELECT 1 FROM telegram_group_codes WHERE code_hash = ? AND used_at IS NULL AND expires_at > ? AND owner_user_id = ?)";
  await env.DB.batch([
    env.DB.prepare("INSERT INTO telegram_chats (chat_id, box_id, first_name, role, created_at) " +
      `SELECT ?, ?, ?, 'member', ? WHERE ${valid} ON CONFLICT(chat_id) DO NOTHING`)
      .bind(chatId, box, chat.title || "Family group", now, codeHash, now, userId),
    env.DB.prepare("INSERT INTO telegram_routes (box_id, chat_id) " +
      `SELECT ?, ? WHERE ${valid} AND EXISTS (SELECT 1 FROM telegram_chats WHERE chat_id = ? AND box_id = ?) ` +
      "ON CONFLICT(box_id) DO UPDATE SET chat_id = excluded.chat_id")
      .bind(box, chatId, codeHash, now, userId, chatId, box),
    env.DB.prepare("UPDATE telegram_group_codes SET used_at = ?, chat_id = ? WHERE code_hash = ? " +
      "AND used_at IS NULL AND expires_at > ? AND owner_user_id = ? " +
      "AND EXISTS (SELECT 1 FROM telegram_chats WHERE chat_id = ? AND box_id = ?)")
      .bind(now, chatId, codeHash, now, userId, chatId, box),
  ]);
  const result = await env.DB.prepare("SELECT chat_id FROM telegram_group_codes WHERE code_hash = ?").bind(codeHash).first();
  if (result?.chat_id !== chatId) { await say(env, chatId, "Pairing was not completed. Ask the owner for a new code."); return; }
  await say(env, chatId, "Pipbox is connected. Everyone here can send voice notes up to 30 seconds to the box. Box recordings will appear here as voice notes.");
}

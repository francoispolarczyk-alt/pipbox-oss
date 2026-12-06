# Relay Worker

`telegram-worker.js` is a Cloudflare Worker (D1 for message state, KV for audio)
that connects a Telegram bot to the ESP32 box.

Endpoints used by the box (bearer token per box): `GET /v1/health`,
`GET /v1/inbox-lines`, `GET /v1/inbox`, `POST /v1/messages` and the audio
download route. Telegram calls `/telegram/webhook`; `/telegram/admin/owner-invite`
creates the pairing invite.

Audio is capped at 30 seconds / 2 MB. Incoming Ogg/Opus is queued unchanged; the
box decodes it. Notes are removed from the Worker after the box acknowledges
playback. Telegram sendVoice has no idempotency key, so a lost response can very
rarely duplicate a note.

Private bot chat is the default. The owner can send `/group` in a private chat,
make the bot and themselves admins in a group, then use the generated
`/pair@YOUR_BOT_USERNAME CODE` command there. `/useprivate` goes back to private.

This is a two-box prototype: identities are `BOX_A_TOKEN` / `BOX_B_TOKEN`
Worker secrets. It is not built for many households.

Setup: see [../../DEPLOY-YOUR-OWN.md](../../DEPLOY-YOUR-OWN.md).
Tests: `npm ci && npm test` (Node 22+, mocked Telegram and KV).

`worker.js` is an older box-to-box variant kept for reference.

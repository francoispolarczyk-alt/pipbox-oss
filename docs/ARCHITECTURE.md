# Architecture

```mermaid
flowchart LR
  F[Family member<br/>Telegram app] -->|voice note| T[Telegram Bot API]
  T -->|webhook| W[Cloudflare Worker<br/>D1 + KV]
  W -.->|optional| P[Vercel or Deno proxy]
  P --> B
  W -->|inbox-lines, audio| B[ESP32 voice box<br/>SD card, mic, amp]
  B -->|reply recording| W
  W -->|sendVoice| T
  C[Child] -->|tap: play / hold: record| B
```

- **Telegram to box:** the Worker queues each incoming Ogg/Opus note. The box
  polls `/v1/inbox-lines`, downloads the audio, decodes it on the ESP32 and
  saves a WAV on the SD card. A blue LED shows that a note is ready.
- **Box to Telegram:** holding the button records a WAV, the box encodes
  Ogg/Opus on-device and POSTs it to `/v1/messages`; the Worker sends it with
  `sendVoice`.
- **Proxy:** forwards only `/v1/*` and `/health` to the Worker, so the box can
  use a hostname that is not on Cloudflare.
- **Auth:** the box sends a per-box secret as a bearer token (`BOX_A_TOKEN`).
  The Telegram webhook is checked with `TELEGRAM_WEBHOOK_SECRET`.

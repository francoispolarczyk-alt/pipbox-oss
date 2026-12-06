# PipBox

An ESP32 voice-note box for kids. Family members send a Telegram voice note to a
bot. A small relay stores it. The box downloads it over Wi-Fi, and when the child
presses the big button, the box plays the note out loud. Holding the button
records a reply that goes back to Telegram.

## Read this first

This is a **personal hobby project**, not a product.

- It is **not CE-certified** (or certified by anyone else). It is a breadboard
  prototype powered over USB.
- It has no security audit, no support and no warranty (see [LICENSE](LICENSE)).
- The relay is a two-box prototype, not a multi-household service.
- Do not give one to a child without understanding the wiring and power
  yourself. You build and use it at your own risk.

It is shared as a showcase and in case parts of it are useful to you.

## What is in here

| Path | What it is |
|---|---|
| `work/firmware/voice_box_telegram_v1/` | ESP32 Arduino firmware (Wi-Fi, SD card, I2S mic and amp, on-device Ogg/Opus) |
| `work/relay/` | Cloudflare Worker (D1 + KV) that bridges Telegram and the box |
| `relay-proxy/vercel/`, `relay-proxy/deno/` | Thin HTTPS proxies in front of the Worker |
| `work/tests/` | Host-side C++ tests for the firmware logic |
| `work/tools/` | Build script and a USB serial console |
| `hardware/` | Breadboard wiring map |
| `docs/ARCHITECTURE.md` | Architecture diagram |
| [DEPLOY-YOUR-OWN.md](DEPLOY-YOUR-OWN.md) | Run your own relay on free tiers |
| [BUILD.md](BUILD.md) | Build and flash the firmware |
| [PARTS.md](PARTS.md) | Parts list |

## Why there is a Vercel proxy

Some Spanish ISPs block Cloudflare IP ranges during LaLiga football matches
(court-ordered blocks), which made the box lose its relay on match days. The
proxy is a tiny forwarder hosted elsewhere, so the box talks to a non-Cloudflare
hostname. If you do not live there you can skip it and point the box straight at
your Worker.

## Costs

Everything is designed to run on free tiers (Cloudflare Workers, D1, KV,
Vercel Hobby, a Telegram bot). The hardware is a few euros of common modules; see
[PARTS.md](PARTS.md).

## Status

The relay tests and host firmware tests run locally. The firmware was built for
one box on a desk; behaviour in other setups is untested. The source tree here is
a snapshot and its version string may be older than whatever the author's box
runs.

## License

MIT, see [LICENSE](LICENSE).

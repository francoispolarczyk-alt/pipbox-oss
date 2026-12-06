# Deploy your own relay (free tiers)

You need: a Cloudflare account (free), a Telegram account, Node.js 22+,
Python 3, and optionally a Vercel account (Hobby, free). Nothing here needs a paid plan.

Throughout, `YOUR_WORKER_URL` is the URL Cloudflare gives your Worker and
`YOUR_PROXY_URL` is your Vercel URL. Never commit tokens.

## 1. Create a Telegram bot

Talk to @BotFather, create a bot, and keep its token private. Note the bot
username (without the @).

## 2. Create the Cloudflare resources

```sh
cd work/relay
npm ci
npx wrangler login
npx wrangler d1 create pipbox-messages
npx wrangler kv namespace create AUDIO
cp wrangler.example.toml wrangler.toml
```

Edit `wrangler.toml`: set `TELEGRAM_BOT_USERNAME`, the KV `id` and the D1
`database_id` printed by the commands above. `wrangler.toml` is git-ignored.

Apply the schema and migrations:

```sh
npx wrangler d1 execute pipbox-messages --remote --file schema.sql
for f in migrations/0002_telegram.sql migrations/0003_message_storage_state.sql migrations/0004_telegram_groups.sql; do npx wrangler d1 execute pipbox-messages --remote --file "$f"; done
```

## 3. Secrets and deploy

Generate long random values yourself (for example `openssl rand -hex 32`):

```sh
npx wrangler secret put BOX_A_TOKEN
npx wrangler secret put BOX_B_TOKEN
npx wrangler secret put TELEGRAM_ADMIN_SECRET
npx wrangler secret put TELEGRAM_WEBHOOK_SECRET
npx wrangler deploy
```

Then connect the bot (paste the BotFather token at the hidden prompt):

```sh
export PIPBOX_BOT_USERNAME=your_bot_username
python3 telegram_setup.py connect --worker-url https://YOUR_WORKER_URL
```

It registers the webhook and prints a private owner invite. Open it in Telegram
to pair your chat with box A. The script prompts (hidden) for `TELEGRAM_ADMIN_SECRET` unless you put it in a
mode-0600 JSON file at `~/.config/pipbox/secrets.json`.

## 4. Optional: Vercel proxy

Only needed if your ISP blocks Cloudflare (see README).

```sh
cd relay-proxy/vercel
npx vercel deploy --prod
```

In the Vercel project settings set the environment variable
`UPSTREAM_BASE=https://YOUR_WORKER_URL`, then redeploy. Check
`https://YOUR_PROXY_URL/health`. A Deno Deploy version is in
`relay-proxy/deno/` with the same `UPSTREAM_BASE` variable.

## 5. Configure the box

With the firmware flashed (see [BUILD.md](BUILD.md)):

```sh
python3 -m pip install pyserial
python3 work/firmware/voice_box_telegram_v1/configure_box.py /dev/ttyUSB0 box-a \
  --relay-url https://YOUR_PROXY_URL
```

It prompts for your Wi-Fi name, Wi-Fi password and the box token (the same value
as `BOX_A_TOKEN`) and stores them in the ESP32's flash. Nothing is written to disk.

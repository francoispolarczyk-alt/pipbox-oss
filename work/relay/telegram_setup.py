#!/usr/bin/env python3
"""Set the Pipbox Telegram webhook or create a private owner invite."""

from __future__ import annotations

import argparse
import getpass
import os
import json
import re
import sys
import ssl
import subprocess
from pathlib import Path
from urllib.error import HTTPError, URLError
from urllib.parse import urlparse
from urllib.request import Request, urlopen

PRIVATE_SECRETS = (
    Path.home() / ".config" / "pipbox" / "secrets.json"
)


def saved_secret(name: str) -> str:
    if not PRIVATE_SECRETS.exists():
        return getpass.getpass(f"{name} (hidden): ").strip()
    if PRIVATE_SECRETS.stat().st_mode & 0o077:
        raise SystemExit("The private test secrets file permissions must be 0600.")
    try:
        value = json.loads(PRIVATE_SECRETS.read_text(encoding="utf-8"))[name]
    except (OSError, KeyError, json.JSONDecodeError, TypeError):
        raise SystemExit(f"{name} is missing from the private test secrets file.") from None
    if not isinstance(value, str) or not value:
        raise SystemExit(f"{name} is missing from the private test secrets file.")
    return value


def worker_base(value: str) -> str:
    parsed = urlparse(value.strip().rstrip("/"))
    if (parsed.scheme != "https" or not parsed.netloc or
            parsed.path not in ("", "/") or parsed.query or parsed.fragment):
        raise SystemExit("Enter the HTTPS base URL shown by Wrangler, with no path.")
    return f"https://{parsed.netloc}"


def post_json(url: str, payload: dict, headers: dict[str, str] | None = None) -> dict:
    # Cloudflare's edge security rejects urllib's default Python-urllib user
    # agent for this endpoint (1010). Use a stable application UA instead.
    request_headers = {
        "content-type": "application/json",
        "user-agent": "PipboxSetup/1.0",
    }
    if headers:
        request_headers.update(headers)
    request = Request(
        url,
        data=json.dumps(payload).encode("utf-8"),
        headers=request_headers,
        method="POST",
    )
    try:
        with urlopen(request, timeout=25, context=ssl.create_default_context(
            cafile="/etc/ssl/cert.pem" if Path("/etc/ssl/cert.pem").exists() else None
        )) as response:
            result = json.loads(response.read().decode("utf-8"))
    except HTTPError as exc:
        raise RuntimeError(f"Request failed with HTTP {exc.code}.") from None
    except (URLError, TimeoutError, OSError, json.JSONDecodeError):
        raise RuntimeError("Request failed. Check that the Worker is deployed and reachable.") from None
    if not isinstance(result, dict):
        raise RuntimeError("The service returned an unexpected response.")
    return result


def set_webhook(base: str, token: str | None = None) -> None:
    token = token or getpass.getpass("Telegram bot token (hidden): ").strip()
    secret = saved_secret("TELEGRAM_WEBHOOK_SECRET")
    if not token or not re.fullmatch(r"[A-Za-z0-9_-]{1,256}", secret):
        raise SystemExit("The bot token or webhook secret is missing/invalid.")
    result = post_json(
        f"https://api.telegram.org/bot{token}/setWebhook",
        {
            "url": f"{base}/telegram/webhook",
            "secret_token": secret,
            "allowed_updates": ["message"],
            "max_connections": 1,
            "drop_pending_updates": False,
        },
    )
    if result.get("ok") is not True:
        raise RuntimeError("Telegram did not accept the webhook settings.")
    print("Telegram webhook registered.")


def create_owner_invite(base: str, box: str) -> None:
    secret = saved_secret("TELEGRAM_ADMIN_SECRET")
    if len(secret) < 32:
        raise SystemExit("The admin secret must be at least 32 characters.")
    result = post_json(
        f"{base}/telegram/admin/owner-invite",
        {"box": box},
        {"authorization": f"Bearer {secret}"},
    )
    if result.get("error"):
        raise RuntimeError("The Worker rejected the invite request.")
    invite_url = result.get("inviteUrl")
    if not isinstance(invite_url, str) or not invite_url.startswith("https://t.me/"):
        raise RuntimeError("The Worker returned an invalid invite link.")
    print("Private one-time invite link (valid for 15 minutes):")
    print(invite_url)


BOT_USERNAME = os.environ.get("PIPBOX_BOT_USERNAME", "")


def connect(base: str, box: str) -> None:
    token = getpass.getpass(f"Paste the @{BOT_USERNAME} token (hidden): ").strip()
    if not re.fullmatch(r"[0-9]+:[A-Za-z0-9_-]+", token):
        raise RuntimeError("That does not look like a Telegram bot token.")
    identity = post_json(f"https://api.telegram.org/bot{token}/getMe", {})
    if not identity.get("ok") or identity.get("result", {}).get("username") != BOT_USERNAME:
        raise RuntimeError(f"This token does not belong to @{BOT_USERNAME}.")
    print("Bot verified. Saving its token directly to the test Worker's secret store...")
    result = subprocess.run(
        ["npx", "--yes", "wrangler@4.141.0", "secret", "put", "TELEGRAM_BOT_TOKEN",
         "--config", str(Path(__file__).with_name("wrangler.toml"))],
        input=token+"\n", text=True, capture_output=True,
    )
    if result.returncode:
        raise RuntimeError("Could not store the token. Check Wrangler login and try again.")
    set_webhook(base, token)
    create_owner_invite(base, box)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("connect", "set-webhook", "owner-invite"))
    parser.add_argument("--worker-url", help="HTTPS base URL shown by Wrangler")
    parser.add_argument("--box", choices=("box-a", "box-b"), default="box-a")
    args = parser.parse_args()
    base = worker_base(args.worker_url or input("Test Worker HTTPS URL: "))
    try:
        if args.action == "connect":
            connect(base, args.box)
        elif args.action == "set-webhook":
            set_webhook(base)
        else:
            create_owner_invite(base, args.box)
    except RuntimeError as exc:
        print(str(exc), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

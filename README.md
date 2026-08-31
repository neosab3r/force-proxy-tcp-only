# Force-Proxy (TCP-only fork)

Fork of [runetfreedom/force-proxy](https://github.com/runetfreedom/force-proxy) for **Discord Proxy Tray**.

Repo: https://github.com/neosab3r/force-proxy-tcp-only

## Goal

- **TCP** (chat, gateway, CDN HTTPS) → local **SOCKS5** (v2rayN / Happ, no TUN)
- **UDP** (voice / Go Live / WebRTC) → **not** proxied; leave for **winws / zapret** desync

Loaded via stock **discord-voice-proxy** `DWrite.dll` + this `force-proxy.dll` + `proxy.txt`.

## What works (verified)

Discord starts and stays online with:

1. **TCP-only `connect()` hook** — SOCKS5 CONNECT; UDP sockets pass through (no UDP ASSOCIATE / sendto / recvfrom hooks).
2. **Non-blocking completion** after SOCKS is ready:
   - clear `SO_ERROR`
   - **`SetEvent`** on the socket’s `WSAEventSelect` event
   - return **`WSAEWOULDBLOCK`** (stock contract)
3. Local DNS as usual — Discord resolves names; we proxy by **IP:port** on `connect()`.
4. Soft on/off: **`PROXY_ENABLED`** in `proxy.txt` (hot-reload ~500ms; only **new** connects).
5. Staged file log: `force-proxy.log` next to the process (`[boot]` `[hooks]` `[mode]` `[tcp]` `[ok]` `[fail]` `[direct]`).

Clean A/B (no system proxy; SOCKS only on `127.0.0.1:10808`): this build boots like stock force-proxy / drover.

### Non-block note (important)

| After SOCKS ready | Result |
|-------------------|--------|
| `WSAEWOULDBLOCK` only (stock-like, no event) | Discord **Update Failed** / retries |
| `SUCCESS` (0) | Update OK, then **black Starting** hang |
| **`WSAEWOULDBLOCK` + `SetEvent`** | **Works** |

Do not “simplify” this without re-testing a full cold start.

## What did **not** work

These were tried and **broke Discord** (Starting hang, Update Failed, or worse than stock). Do **not** reintroduce:

- Fake DNS / mapped ranges (`198.18.0.0/15`, etc.)
- Hooking `GetAddrInfo` / `GetAddrInfoEx` to force traffic through the DLL
- Blocking DoH or UDP/53 from Discord
- Extra `ConnectEx` detours “to catch everything”
- Returning bare `SUCCESS` on non-block `connect` after SOCKS
- Returning bare `WSAEWOULDBLOCK` without waking the `WSAEventSelect` event

Stock force-proxy and drover work with **local DNS + TCP connect hook**. That is enough when SOCKS is up.

## `proxy.txt` (via DWrite loader)

```
SOCKS5_PROXY_ADDRESS=127.0.0.1
SOCKS5_PROXY_PORT=10808
PROXY_ENABLED=1
PROXY_LOG=1
```

- `PROXY_ENABLED=0` → new TCP connects go **direct** (DLL stays loaded).
- `PROXY_LOG=0` → disable `force-proxy.log`.
- Optional env: same keys, plus `PROXY_LOG_PATH`, `SOCKS5_PROXY_*`.

## Build

VS 2026 / toolset **v145**, vcpkg Detours. **x64 Release** → `force-proxy.dll`.

## License

GPL-3.0 — see `LICENSE.txt`.

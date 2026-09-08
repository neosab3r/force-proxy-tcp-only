# Force-Proxy (dual build + logs)

Fork of [runetfreedom/force-proxy](https://github.com/runetfreedom/force-proxy) for **Discord Proxy Tray**.

Repo: https://github.com/neosab3r/force-proxy-with-logs

## Two builds (one tree)

| Config | Output DLL | Behavior |
|--------|------------|----------|
| **Release\|x64** | `force-proxy-tcp.dll` | TCP SOCKS only; UDP sockets pass through (for **Hybrid** + winws) |
| **ReleaseFull\|x64** (`FORCE_PROXY_FULL`) | `force-proxy-full.dll` | TCP + UDP SOCKS (UDP ASSOCIATE / sendto / recvfrom) — **Full** strategy |

Both builds support soft toggles **`PROXY_ENABLED`** / **`PROXY_LOG`** (env or `proxy.txt` hot-reload ~500 ms).

Tray copies the chosen build into Discord as **`force-proxy.dll`** next to stock **`DWrite.dll`**.

## Goal

- **TCP** (chat, gateway, CDN HTTPS) → local **SOCKS5** (v2rayN / Happ, no TUN)
- **TCP-only build:** **UDP** (voice / Go Live / WebRTC) → **not** proxied; leave for **winws / zapret** desync
- **Full build:** UDP also goes through SOCKS5 UDP ASSOCIATE

Loaded via stock **discord-voice-proxy** `DWrite.dll` + this DLL + `proxy.txt`.

## What works (verified — TCP path)

Discord starts and stays online with:

1. **TCP `connect()` hook** — SOCKS5 CONNECT; TCP-only build leaves UDP alone.
2. **Non-blocking completion** after SOCKS is ready:
   - clear `SO_ERROR`
   - **`SetEvent`** on the socket’s `WSAEventSelect` event
   - return **`WSAEWOULDBLOCK`** (stock contract)
3. Local DNS as usual — Discord resolves names; we proxy by **IP:port** on `connect()`.
4. Soft on/off: **`PROXY_ENABLED`** in `proxy.txt` (hot-reload; only **new** connects / binds).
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

Stock force-proxy and drover work with **local DNS + TCP connect hook**. That is enough when SOCKS is up (TCP-only path).

## `proxy.txt` (via DWrite loader)

```
SOCKS5_PROXY_ADDRESS=127.0.0.1
SOCKS5_PROXY_PORT=10808
PROXY_ENABLED=1
PROXY_LOG=1
```

- `PROXY_ENABLED=0` → new TCP connects (and Full UDP associate/bind) go **direct** (DLL stays loaded).
- `PROXY_LOG=0` → disable `force-proxy.log`.
- Optional env: same keys, plus `PROXY_LOG_PATH`, `SOCKS5_PROXY_*`.

## Build

VS 2026 / toolset **v145**, vcpkg Detours.

```
msbuild force-proxy.sln /p:Configuration=Release /p:Platform=x64
msbuild force-proxy.sln /p:Configuration=ReleaseFull /p:Platform=x64
```

Outputs:

- `x64\Release\force-proxy-tcp.dll`
- `x64\ReleaseFull\force-proxy-full.dll`

Copy both into Discord Proxy Tray `vendor/` (or `vendor/force-proxy/`).

## License

GPL-3.0 — see `LICENSE.txt`.

# NS2MCP

A file server and MCP (Model Context Protocol) host for the **Switch 2**, running
**kaiHEN** (Seedsow FS-KaiHEN). One NRO: start it on the console, then drive the
SD card, NAND and save data from an AI agent or a browser.

Built for moving files to and from a modded console without ssh, FTP clients or
reinstalling anything on the console itself.

## Pair an AI agent to the console

This is the point of the thing. Point an MCP-capable agent (Claude, Codex,
opencode, or anything else that speaks MCP over HTTP) at the console once, and
from then on you can just *ask* instead of tapping through menus or running an
FTP client.

With the token and URL in its config, an agent can:

- Copy builds, mods, ROMs or NSP-style dumps to and from the card, resuming big
  transfers instead of restarting them.
- Tidy the card: list a folder, move files into place, delete the junk.
- Browse and mount a title's save data, then inspect or back it up.
- List installed titles and launch one by id.
- Take a screenshot and actually look at what the console is showing, so it can
  tell you where a mod or a transfer went wrong.
- Read the console's own logs on the card and reason about them.

Example asks that work once paired:

- "List `/nx2-flow/games` and tell me the sizes."
- "Copy `nx2-flow.nro` from my Downloads to `/switch/nx2-flow/` and verify the
  SHA-256 matches."
- "Pull the save for that title to my PC and zip it."
- "Screenshot the console — is it sitting on an error?"

The agent has exactly the same reach as the tools below, so treat the token
like a password, and don't pair with `allow_sys_write=1` unless you mean it.

## How it runs: foreground only

**The NRO is foreground only. It must stay open the whole time you use it.**
The server lives in the applet process: when you press `+` (or leave to
another app), the server is gone.

There is a `ns2mcp_plugin.nso` build target in this repo for a headless
background plugin (a sysmodule-style `.nso` so the server could run with no app
open). **The background plugin does not work properly**, so it is not shipped
here. The NRO is the working thing: launch `ns2mcp.nro`, leave it on the screen,
and do your transfers while it is open.

What you get with the NRO:

- File tools on **SD** (`sdmc:`), **user NAND** (`nand:`) and **system NAND**
  (`sys:`), plus any save data you mount (`save0:` ... `save7:`).
- Save-data browser and mounter, installed-title list, app launch, and screen
  capture (console framebuffer to 24-bit BMP).
- System NAND is read-only unless `allow_sys_write=1`.
- Live console log of every HTTP request and every MCP tool call.
- Token-gated: a token is generated on the first run and written to the config.

## Install

1. Grab a release, or build `ns2mcp.nro` (see **Build**). A ready
   `ns2mcp.nro` is committed at the repo root.
2. Copy it to the SD card, e.g. `sdmc:/switch/ns2mcp.nro`.
3. Launch it from hbmenu under kaiHEN.
4. Read the on-screen banner. It shows the IP, port and token.

## Connect

- Browser UI: `http://<switch-ip>:9021/`
- Status: `http://<switch-ip>:9021/api/status`
- MCP endpoint: `POST http://<switch-ip>:9021/mcp`
- REST list: `GET /api/list?path=/switch`
- REST download: `GET /api/file?path=/switch/foo.txt` (`&offset=&length=` for ranges)
- REST upload: `PUT /api/file?path=/switch/foo.txt` (raw body; `&offset=N` or
  `Content-Range` to resume). `HEAD /api/file?path=...` returns the current size.
- Screenshot: `GET /api/screenshot` gives `image/bmp`

## Auth

Every request carries a token: `X-Api-Token: <token>`, `Authorization: Bearer
<token>`, or `?token=<token>` on browser/GET links. If `token=` in the config is
blank, auth is off and the banner warns you.

## MCP client config

Most MCP clients accept a URL for the Streamable HTTP transport:

```json
{
  "mcpServers": {
    "switch2": {
      "type": "http",
      "url": "http://192.168.1.50:9021/mcp",
      "headers": { "X-Api-Token": "<token>" }
    }
  }
}
```

Quick check with curl:

```bash
curl -s http://192.168.1.50:9021/mcp \
  -H 'content-type: application/json' \
  -H 'X-Api-Token: <token>' \
  -d '{"jsonrpc":"2.0","id":1,"method":"tools/list"}'
```

## MCP tools

| Tool | Args | Does |
|------|------|------|
| `fs_list` | `path` | list a directory |
| `fs_stat` | `path` | stat a file or directory |
| `fs_read` | `path`, `offset?`, `length?` | read a range, returns base64 |
| `fs_write` | `path`, `data` (base64), `append?`, `offset?` | write or append bytes |
| `fs_mkdir` | `path` | mkdir -p |
| `fs_remove` | `path`, `recursive?` | remove a file or directory |
| `fs_move` | `from`, `to` | rename or move |
| `sys_info` | - | name, IP, port, root, auth state, firmware, battery, free space |
| `screenshot` | - | screen as base64 BMP (framebuffer) |
| `save_list` | - | save-data entries (id, title id, type, size, user) |
| `save_mount` | `save_id?` (number) or `program_id?` (hex) | mount a save as `save0:` ... |
| `save_unmount` | `device` | unmount a `saveN:` device |
| `title_list` | - | installed titles with names and versions |
| `app_launch` | `id` (hex title id) | launch an installed app |

Paths are device-qualified: `sdmc:/switch/...`, `nand:/...`, `sys:/...`,
`save0:/...`. A bare `/switch` means SD. `..` is clamped at the mount root.
Writes to `sys:` need `allow_sys_write=1`.

Save-data flow: `save_list`, pick a `save_id`, `save_mount` it (returns e.g.
`save0`), then use any `fs_*` tool on `save0:/...`, then `save_unmount`.

## Config

`sdmc:/switch/ns2mcp/config.ini`, created on first run:

```ini
port=9021
token=0123456789abcdef01234567
root=sdmc:/
allow_sys_write=0
```

Blank `token` disables auth. Change `port` if it clashes. `allow_sys_write=1`
unlocks writes to system NAND (`sys:`) -- mind the brick risk.

## Build

Needs devkitPro with the Switch 2 toolchain (`libounce` + `switch2_rules`).

```powershell
powershell -ExecutionPolicy Bypass -File .\build.ps1
```

That builds `ns2mcp.nro` and, as a second step, `ns2mcp_plugin.nso`. For just
the working NRO:

```bash
export DEVKITPRO=/opt/devkitpro
export PATH=/opt/devkitpro/devkitA64/bin:/opt/devkitpro/tools/bin:$PATH
make -j4
```

## Stability notes

- Console output is drained on the main thread only; the worker thread writes
  through a mutex-guarded ring buffer. No framebuffer races.
- Single connection, sequential. Socket recv/send timeouts (5s) so a stalled
  client cannot hang the app.
- `+` stops the worker, closes the socket, then exits the socket and nifm
  services and the console. No abrupt teardown.
- Body sizes are capped (32 MB transport, 16 MB `fs_write` data, 4 MB `fs_read`
  chunk) to bound memory.
- `nand:` and `sys:` mounts are best-effort and logged at boot; `sys:` writes are
  blocked unless enabled.

## Not done

- Working background/sysmodule mode. The `ns2mcp_plugin.nso` target exists but
  the plugin never ran reliably, so the NRO stays foreground only.
- Input injection (buttons/sticks).
- Video capture/streaming.
- Parallel chunked uploads (resume is single-stream, offset based).

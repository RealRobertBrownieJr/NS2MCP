# NS2 MCP

File server + MCP (Model Context Protocol) agent host for **Switch 2** running
**kaiHEN** (Seedsow FS-KaiHEN). One NRO. Start it, connect an AI agent or a
browser, move files.

speaks MCP natively so an agent can call tools directly and make changes to the system.
## Status

- Foreground NRO. Server runs while the app is open and exits when you press `+`.
- Dark background with red accents: new logo, connection banner, and a live transfer line naming the file, a progress bar, percent and MB/s, flagged green as `TO CONSOLE` or `FROM CONSOLE`. The banner turns green with the client's address while someone is connected and lingers 30 s after the last request.
- **System NAND write on screen:** `X` toggles it, shows `ON`/`OFF` in the key line and the `sys` field of the banner, and saves it to the config at once. While it is on, a red line under the status warns that a bad sysNAND write can brick the console.
- **Keepalive:** auto-sleep is held off while the server runs, so a long transfer isn't cut by the console sleeping. `keepalive=0` turns it off.
- File tools on **SD**, **user NAND** (`nand:`), **system NAND** (`sys:`), and
  **mounted save data** (`save0:`, `save1:`, …).
- Save-data browser/mounter, installed-title list, app launch, and screen
  capture (console framebuffer → 24-bit BMP).
- System NAND is read-only unless `allow_sys_write=1`.
- Verbose console log shows every HTTP request and every MCP tool call live.
- Token-gated (token generated on first run and written to config).

## Controls

The whole app is driven from the console; there is nothing to configure first.

| Key | Does |
|-----|------|
| `+` | close the server and exit |
| `Y` | re-read the Wi-Fi address and redraw the banner |
| `X` | toggle writing to the **system NAND** on/off (saved to the config at once) |

The status line names the file being moved, shows a bar, percent and MB/s, and
is tagged `TO CONSOLE` (a write to the card) or `FROM CONSOLE` (a read off it).

## System NAND safety

`sys:` is the console's system partition. Writing to it is how you make real
changes to the system but also how you brick a console, please be careful with this option.

- Off by default. `X` turns it on, and so does `allow_sys_write=1`.
- Only `PUT`, `fs_write`, `fs_move`, `fs_remove` and `fs_mkdir` can touch `sys:`.
  Everything else is unaffected.
- While it is on, a red line under the status says so.
- Do not pull the power or close the app mid-write. Put files in place whole
  rather than replacing system files piecemeal, and keep a NAND backup.

## Install

1. Build `ns2mcp.nro` (see **Build**) or download from releases.
2. Copy it to the SD card, e.g. `sdmc:/switch/ns2mcp.nro`.
3. Launch it from hbmenu under kaiHEN.
4. Read the on-screen banner: it shows the IP, port, and token.

## Connect

- Browser UI: `http://<switch-ip>:9021/`
- Status: `http://<switch-ip>:9021/api/status`
- MCP endpoint: `POST http://<switch-ip>:9021/mcp`
- REST file list: `GET /api/list?path=/switch`
- REST download: `GET /api/file?path=/switch/foo.txt` (`&offset=&length=` for ranges)
- REST upload: `PUT /api/file?path=/switch/foo.txt` (raw body; `&offset=N` or
  `Content-Range` to resume). `HEAD /api/file?path=...` returns the current size.
- Screenshot: `GET /api/screenshot` → `image/bmp`

Auth: send `X-Api-Token: <token>` or `Authorization: Bearer <token>`, or add
`?token=<token>` for browser/GET links. If `token=` is empty in the config,
auth is disabled (prints a warning).

## MCP client config

Most MCP clients take a URL for the Streamable HTTP transport:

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

Test with curl:

```bash
curl -s http://192.168.1.50:9021/mcp \
  -H 'content-type: application/json' \
  -H 'X-Api-Token: <token>' \
  -d '{"jsonrpc":"2.0","id":1,"method":"tools/list"}'
```

## MCP tools

| Tool        | Args                                                        | Does                          |
|-------------|-------------------------------------------------------------|-------------------------------|
| `fs_list`   | `path`                                                      | list directory                |
| `fs_stat`   | `path`                                                      | stat file/dir                 |
| `fs_read`   | `path`, `offset?`, `length?`                                | read range, returns base64    |
| `fs_write`  | `path`, `data` (base64), `append?`, `offset?`               | write/append bytes            |
| `fs_mkdir`  | `path`                                                      | mkdir -p                      |
| `fs_remove` | `path`, `recursive?`                                        | remove file/dir               |
| `fs_move`   | `from`, `to`                                                | rename/move                   |
| `sys_info`  | –                                                           | name/ip/port/root/auth, firmware, battery, device free space |
| `screenshot`| -                                                           | capture screen as base64 BMP (framebuffer) |
| `save_list` | –                                                           | all save-data entries (id, title id, type, size, user) |
| `save_mount`| `save_id?` (number) or `program_id?` (hex)                  | mount a save as `save0:`… `save7:` |
| `save_unmount` | `device`                                                 | unmount a `saveN:` device     |
| `title_list`| –                                                           | installed titles with names/versions |
| `app_launch`| `id` (hex title id)                                         | launch an installed app       |

Paths are device-qualified: `sdmc:/switch/...` (SD), `nand:/...` (user NAND),
`sys:/...` (system NAND), `save0:/...` (mounted save). A bare `/switch` or
`sdmc:/switch` means SD. `..` is clamped at the mount root. Writes to `sys:` need
`allow_sys_write=1`.

Save data flow: call `save_list`, pick a `save_id`, `save_mount` it (returns e.g.
`save0`), then use any `fs_*` tool on `save0:/...`. Unmount with `save_unmount`.

## Config

`sdmc:/switch/ns2mcp/config.ini` (auto-created):

```ini
port=9021
token=0123456789abcdef01234567
root=sdmc:/
allow_sys_write=0
keepalive=1
```

Blank `token` disables auth. Change `port` if it clashes. `allow_sys_write=1`
unlocks writes to the system NAND (`sys:`) — read the brick-risk warning.
`keepalive=0` lets the console sleep again (it then dies mid-transfer).

## Build

Requires devkitPro with the Switch 2 toolchain (`libounce` + `switch2_rules`).

```powershell
powershell -ExecutionPolicy Bypass -File .\build.ps1
```

Output: `ns2mcp.nro`. Manual build:

```bash
export DEVKITPRO=/opt/devkitpro
export PATH=/opt/devkitpro/devkitA64/bin:/opt/devkitpro/tools/bin:$PATH
make -j4
```

## Stability notes

- Console output is drained on the main thread only; worker thread writes to a
  mutex-guarded ring buffer. No framebuffer races.
- Server is single-connection, sequential. Socket recv/send timeouts (5s) so a
  stalled client cannot hang the app forever.
- `+` cleanly stops the worker, closes the socket, calls `socketExit`/`nifmExit`,
  then `consoleExit`. No abrupt teardown.
- Body sizes are capped (32 MB transport, 16 MB `fs_write` data, 4 MB `fs_read`
  chunk) to bound memory.
- SD is always available; `nand:`/`sys:` mounts are best-effort (logged at boot).
  `sys:` writes are blocked unless explicitly enabled.
- JSON lookups walk tokens by byte offset, not jsmn `size`, so key order in
  `params` does not matter.

## Not yet

- Working background/sysmodule mode: the `ns2mcp_plugin.nso` target is here but the plugin never ran reliably, so the NRO stays foreground only and must stay open.
- Input injection (button/stick injection).
- Screen capture video / streaming.
- Upload queue with parallel chunks (current resume is offset-based, single stream).

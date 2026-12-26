# OpenTextProjector

OpenTextProjector shows **text and video on a screen, controlled remotely**. It starts a small server and a full-screen output window. Logged-in clients send JSON commands over a WebSocket, and the program draws the result on the output display: text boxes that shrink their font to fit, and videos that are scaled to fit their box without being stretched.

Typical uses are a second screen or projector for church services, events, presentations or signage, where the content is changed from a phone or laptop.

## Features

- Remote control with JSON commands over a WebSocket (see [Commands](#commands))
- Any number of **text boxes** with font, size, color, alignment (left, center, right), line spacing and word wrap
- Text shrinks automatically until it fits its box
- Any number of **videos**, looped or played once, pausable, always shown in their original proportions (no stretching)
- One shared **z-index** for text and video, so you decide what is drawn on top
- **Monitor switching**: list the connected monitors and move the output to another one. Everything on screen keeps its relative place (see [Monitor](#monitor))
- **Live updates for every client**: when anything changes (text, video, monitor, uploaded or deleted files, a monitor plugged in or out), all other connected clients get an event, so several people can work at the same time (see [Events](#events-live-updates))
- A `state` command returns everything that is on screen, for clients that have just connected
- **Ping/pong** to keep a quiet WebSocket connection open (see [Keeping the connection open](#keeping-the-connection-open))
- Every command gets a **reply**: the id of a new item, or a list of what was wrong
- **File upload and download over HTTP** for fonts and videos, with a progress bar, a free-disk check before any data is sent, and a check of the file content (see [Uploading files](#uploading-files))
- User accounts (bcrypt password hashes) and JWT login. Registration can be switched off
- Optional HTTPS
- A help window with the server address and a QR code, shown on a second monitor when there is one

## How it works

```
 client ──WebSocket──▶ server ──▶ command queue ──▶ CommandProcessor ──▶ TextManager  ─┐
   ▲   (JWT login)                                   (worker thread)  └─▶ VideoManager ─┤
   └────────────────────── reply (JSON) ◀─────────────┘                                 ▼
                                      output window ◀── RenderingManager (draws all in z-order)
```

Commands are processed on a worker thread, and the result is sent back to the client that sent the command. When the active monitor changes, the `RenderingManager` rescales every item to the new resolution, so items keep their relative place. The `RenderingManager` runs on the main OpenGL thread and draws all text boxes and videos in one pass, sorted by z-index. Text boxes and videos share one id counter, so an id is never used twice.

## Building

Requirements: a C++17 compiler, CMake 3.21 or newer, [vcpkg](https://vcpkg.io) with `VCPKG_ROOT` set, and OpenSSL. The first configure needs internet access: vcpkg installs `glfw3`, `glm`, `glad` and `ffmpeg` (listed in `vcpkg.json`), and CMake downloads Poco, FreeType, libdatachannel and Bcrypt.cpp.

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

(If `VCPKG_ROOT` is not set, add `-DCMAKE_TOOLCHAIN_FILE=<path to vcpkg>/scripts/buildsystems/vcpkg.cmake`.)

Platform notes:

- **Linux (Debian/Ubuntu):** `sudo apt install build-essential cmake pkg-config libssl-dev libgl-dev libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev`
- **macOS (Homebrew):** `brew install cmake pkg-config openssl@3`, and add `-DOPENSSL_ROOT_DIR=$(brew --prefix openssl@3)` to the configure command.
- **Windows:** Visual Studio 2022 with the C++ workload. Use `cmake --build build --config Release`.

The build copies `OpenTextProjector.properties` and the `resources/` folder next to the executable. `cpack` creates an installer (NSIS on Windows, DMG on macOS, DEB and RPM on Linux).

## Configuration

Settings are in `OpenTextProjector.properties`:

| Key | Default | Meaning |
|---|---|---|
| `server.use_https` | `false` | `true` serves HTTPS/WSS using the certificate below |
| `server.port` | `8080` | Port for HTTP |
| `server.https_port` | `8443` | Port for HTTPS |
| `ssl.certificate_file` | | Certificate file (`.pem`), needed for HTTPS |
| `ssl.private_key_file` | | Private key file (`.pem`), needed for HTTPS |
| `db.connection_string` | | SQLite file for user accounts, for example `users.db` |
| `jwt.secret` | | Secret that signs login tokens. **Change it and keep it private.** |
| `jwt.expiration_hours` | | How long a login token is valid. Expired tokens are refused |
| `auth.registration_enabled` | `true` | `false` turns off `POST /api/register` (it answers `403`). Existing accounts keep working |
| `websocket.idle_timeout_seconds` | `90` | A WebSocket connection that sends nothing for this long is closed. `0` = never. Clients should send a [ping](#keeping-the-connection-open) well within this time |
| `upload.min_free_mb` | `100` | Free disk space that must stay free after an upload (MB) |
| `upload.max_font_mb` | `20` | Largest font file (MB) |
| `upload.max_video_mb` | `2048` | Largest video file (MB) |
| `app.hostname` | auto | Address shown in the help window. If empty, the first active IPv4 address plus the server port is used. A value you set is shown exactly as written, so include the port if needed |
| `app.showhelp` | `true` | Show the help window at start. "Never show again" in that window sets it to `false` |

## Resources

```
resources/
├── fonts/    Fonts (.ttf or .otf). Included: Raleway (default) and Roboto
└── videos/   Video files that clients can play
```

Clients can add files here with the [upload API](#uploading-files). Fonts are chosen by file name without `.ttf` or `.otf`. Videos are chosen by file name. Any container and codec that FFmpeg can decode works (MP4/H.264, WebM, MKV, and others). Videos play without audio.

## Connecting a client

**1. Create an account** (once):

```
POST /api/register
{"username": "alice", "password": "secret"}
```

| Status | Body |
|---|---|
| `201` | `{"status":"success"}` |
| `409` | `{"error":"Username already exists"}` |
| `400` | `{"error":"Invalid Request"}` |

**2. Log in:**

```
POST /api/login
{"username": "alice", "password": "secret"}
```

| Status | Body |
|---|---|
| `200` | `{"token":"<jwt>"}` |
| `401` | `{"error":"Invalid credentials"}` |
| `400` | `{"error":"Invalid Request"}` |

**3. Open the WebSocket** with the token in the query string (`wss://` when HTTPS is on):

```
ws://<host>:<port>/api/ws?token=<jwt>
```

An invalid or expired token gets `401`. The token is checked when connecting, so an open connection keeps working after the token expires. Send one JSON object per message (text frame). Send a [ping](#keeping-the-connection-open) every 20 seconds or so, or the connection is closed after `websocket.idle_timeout_seconds` of silence.

Example in JavaScript:

```js
const ws = new WebSocket(`ws://${host}:8080/api/ws?token=${token}`);
ws.onmessage = (e) => console.log(JSON.parse(e.data));
ws.onopen = () => ws.send(JSON.stringify({
  request_id: "1",
  text: { text: btoa("Hello world"), box_position: [100, 100], box_size: [800, 200], alignment: "center" }
}));
```

(`btoa` only handles Latin-1. For other characters, encode the text as UTF-8 first.)

### Keeping the connection open

A connection that sends nothing is closed after `websocket.idle_timeout_seconds` (default 90). Proxies and browsers may also cut quiet connections earlier. To keep a connection open, the client sends a ping now and then, and the server answers with a pong. The server does not keep track of anything per client: it only answers. **Timing is the client's job:** send a ping every 20 seconds (any value well below the timeout works), and if no message of any kind comes back for, say, 2 or 3 intervals, treat the connection as dead and reconnect.

Browsers cannot send WebSocket ping frames from JavaScript, so the ping is a normal message:

```json
{ "ping": true, "request_id": "p1" }
```

```json
{ "pong": true, "request_id": "p1", "server_time": 1767000000000 }
```

- `request_id` is optional and is copied back. `server_time` is the server clock in milliseconds since 1970, which also lets you measure the round trip.
- Pings are answered immediately, even while the server is busy with other commands.
- Real ping frames (from non-browser clients) are answered with a pong frame too.
- Any message counts as activity, so a client that sends commands regularly does not need pings.

```js
let lastSeen = Date.now();
ws.onmessage = (e) => { lastSeen = Date.now(); /* ...handle e.data... */ };
setInterval(() => {
  if (ws.readyState !== WebSocket.OPEN) return;
  if (Date.now() - lastSeen > 60000) { ws.close(); return; }   // dead: reconnect from onclose
  ws.send(JSON.stringify({ ping: true }));
}, 20000);
```

## Commands

A command is a JSON object. It can contain a `"monitor"`, a `"text"` and/or a `"video"` object, and an optional `"request_id"`. (`{"state": true}` and `{"ping": true}` are described below.) They are handled in that order: monitor, then text, then video.

```json
{ "request_id": "1", "monitor": { ... }, "text": { ... }, "video": { ... } }
```

- **Create or change:** a `text` or `video` object **without** `id` creates a new item. One **with** `id` changes that item, and you only send the fields you want to change.
- **Creating needs:** `box_position` and `box_size` (and `file` for videos).
- **Boxes:** positions and sizes are in pixels on the output screen. The origin is the **top-left** corner, `x` grows to the right and `y` grows downward.
- **Ids:** text boxes and videos share one id counter. A `text` command only works on text ids and a `video` command only on video ids.
- **Invalid fields:** a field with a bad value is skipped and reported in the reply. The valid fields of the same command are still applied.

### Replies

Every command gets exactly one reply on the same WebSocket:

```json
{ "request_id": "1", "ok": true, "text": { "id": 3, "created": true } }
```

| Field | Meaning |
|---|---|
| `request_id` | Copied from your command (string or number), so you can match replies to commands. Left out if you did not send one |
| `ok` | `true` if everything was applied, `false` if anything was wrong |
| `monitor` | The monitor that is now active, after a switch (see [Monitor](#monitor)) |
| `monitors` | The list of all monitors, when you asked for it with `"list": true` |
| `state` | Everything on screen, when you sent `{"state": true}` (see [State](#state)) |
| `text` / `video` | `{"id": <id>, "created": true}` for a new item (**this is how you get the id**), `{"id": <id>, "created": false}` for a change, `{"id": <id>, "removed": true}` after a removal |
| `errors` | A list of readable messages, only present when `ok` is `false` |

A message that is not a JSON object gets a reply with `ok: false` too.

Example, a failed change with a valid part still applied:

```json
{ "request_id": 7, "ok": false, "text": { "id": 3, "created": false }, "errors": ["font_size must be a number greater than 0"] }
```

### Text

| Field | Type | Description |
|---|---|---|
| `id` | integer | Existing text box to change. Leave out to create a new one |
| `text` | string | The text, **UTF-8 encoded as Base64**. `\n` makes a new line |
| `box_position` | `[x, y]` | Top-left corner of the box (required when creating) |
| `box_size` | `[width, height]` | Size of the box, both greater than 0 (required when creating) |
| `font` | string | Font file name in `resources/fonts/` without `.ttf` or `.otf` (default `Raleway`). Unknown fonts are ignored |
| `font_size` | number | Wanted size in pixels, greater than 0 (default `32`). The text shrinks if it does not fit |
| `font_color` | `[r, g, b, a]` | Four numbers from `0.0` to `1.0` (default white) |
| `alignment` | string | `"left"` (default), `"center"` or `"right"` |
| `line_spacing` | number | Line height as a multiple of the font size, greater than 0 (default `1.2`) |
| `word_wrap` | boolean | Wrap long lines at the box width (default `true`) |
| `z_index` | integer | Drawing order, `0` or higher (default `0`). Higher values are drawn on top |
| `debug` | boolean | Draws a red outline around the box |
| `remove` | boolean | `true` deletes the text box. Needs `id`, other fields are ignored |

Create a centered white text box (the text is `Hello world`):

```json
{
  "request_id": "1",
  "text": {
    "text": "SGVsbG8gd29ybGQ=",
    "box_position": [100, 100],
    "box_size": [800, 200],
    "font_size": 64,
    "font_color": [1, 1, 1, 1],
    "alignment": "center",
    "z_index": 5
  }
}
```

Move it and right-align it, then delete it:

```json
{ "text": { "id": 1, "box_position": [200, 150], "alignment": "right" } }
{ "text": { "id": 1, "remove": true } }
```

### Video

| Field | Type | Description |
|---|---|---|
| `id` | integer | Existing video to change. Leave out to create a new one |
| `file` | string | File name inside `resources/videos/`, for example `"intro.mp4"` (required when creating). Only plain file names of existing files are accepted, no paths and no URLs |
| `box_position` | `[x, y]` | Top-left corner of the box (required when creating) |
| `box_size` | `[width, height]` | Size of the box, both greater than 0 (required when creating) |
| `z_index` | integer | Drawing order, `0` or higher (default `0`). Higher values are drawn on top |
| `loop` | boolean | Restart when the video ends (default `true`). With `false` the last frame stays on screen |
| `paused` | boolean | `true` pauses, `false` resumes |
| `remove` | boolean | `true` stops and deletes the video. Needs `id`, other fields are ignored |

The video always keeps its proportions. It is scaled as large as possible while still fitting completely inside the box, and centered in it. If the box has a different shape than the video, the unused space is transparent and shows what is behind it (for example text with a lower z-index).

Play a looping video in the left half of a 1920x1080 screen, then pause it:

```json
{ "video": { "file": "intro.mp4", "box_position": [0, 0], "box_size": [960, 1080], "z_index": 0 } }
{ "video": { "id": 2, "paused": true } }
```

### Monitor

The output goes to one monitor at a time (the primary monitor when the program starts). Use the `monitor` command to get the list of monitors, for example for a dropdown menu in your client, and to move the output to another one.

| Field | Type | Description |
|---|---|---|
| `list` | boolean | `true` returns all connected monitors in the reply, in `monitors` |
| `id` | integer | Switches the output to the monitor with this id. The reply contains the now active monitor in `monitor` |

You can send both in one command. The switch is done first, so the list already shows the new active monitor.

Get the monitors:

```json
{ "request_id": "1", "monitor": { "list": true } }
```

```json
{
  "request_id": "1",
  "ok": true,
  "monitors": [
    { "id": 0, "name": "DELL U2720Q", "width": 3840, "height": 2160, "refresh_rate": 60, "x": 0, "y": 0, "active": true },
    { "id": 1, "name": "EPSON Projector", "width": 1920, "height": 1080, "refresh_rate": 60, "x": 3840, "y": 0, "active": false }
  ]
}
```

| Field | Description |
|---|---|
| `id` | Use this in the `id` field to switch. Two identical monitors have the same name, but different ids |
| `name` | Name reported by the operating system |
| `width`, `height` | Resolution in pixels. This is also the coordinate space of text boxes and videos on that monitor |
| `refresh_rate` | In Hz. Left out if unknown |
| `x`, `y` | Position of the monitor in the desktop layout of the operating system |
| `active` | `true` for the monitor that currently shows the output |

Switch to monitor 1:

```json
{ "request_id": "2", "monitor": { "id": 1 } }
```

An id that does not exist is rejected and nothing changes (`ok: false` with an error). Switching to the monitor that is already active does nothing. The output window moves to the new monitor within a frame, and the reply is sent as soon as the switch is accepted.

**Ids** stay the same for as long as the monitor stays connected. A monitor that is plugged in later gets a new id, and ids are never reused, so list the monitors again after plugging or unplugging one.

**Items keep their relative place.** When the monitor changes, every text box and video is moved and resized by the ratio of the two resolutions, so its position and size stay the same *percentage* of the screen. A box that starts 10% from the left, 15% from the top and is 10% of the screen wide stays exactly there on the new monitor, whatever its resolution. Details:

- Text font sizes are scaled by the height ratio, so the text keeps its relative size. Text still shrinks automatically if it does not fit its box.
- If the monitors have different aspect ratios (for example 16:9 and 4:3), the boxes are stretched in proportion with the screen. Videos still keep their own proportions inside their box.
- The change is reversible. When you switch back, items return to their exact earlier positions, and changes you made while on the other monitor are carried back too. Nothing needs to be stored per monitor.
- **All coordinates you send are always in pixels of the currently active monitor.** After a switch, use the resolution of the new monitor (from the reply). In a command that contains both a `monitor` and a `text` or `video` object, the new items already use the new monitor's coordinates.
- If the active monitor is **unplugged**, the output falls back to the primary monitor and the items are rescaled in the same way.

### State

Returns everything that is on screen right now. Use it when a client has just connected, and after that keep the UI up to date with the [events](#events-live-updates).

```json
{ "request_id": "1", "state": true }
```

```json
{
  "request_id": "1", "ok": true,
  "state": {
    "monitor":  { "id": 0, "name": "DELL U2720Q", "width": 3840, "height": 2160, "refresh_rate": 60, "x": 0, "y": 0, "active": true },
    "monitors": [ { "id": 0, "name": "DELL U2720Q", "width": 3840, "height": 2160, "refresh_rate": 60, "x": 0, "y": 0, "active": true } ],
    "texts": [ { "id": 1, "text": "SGVsbG8=", "box_position": [100, 100], "box_size": [800, 200], "font": "Raleway", "font_size": 64,
                 "font_color": [1, 1, 1, 1], "alignment": "center", "line_spacing": 1.2, "word_wrap": true, "z_index": 0, "debug": false } ],
    "videos": [ { "id": 2, "file": "intro.mp4", "box_position": [0, 0], "box_size": [960, 540], "z_index": 0, "loop": true, "paused": false } ]
  }
}
```

Every item uses the same field names as the command that creates it, with all fields filled in. `text` is Base64 (UTF-8), as in the command. `font_size` is the wanted size, the text may be drawn smaller to fit its box.

### Z-index

Text boxes and videos share one drawing order. Items with a lower `z_index` are drawn first and items with a higher one are drawn over them. Items with the same `z_index` are drawn in the order they were created. For example, a title with `z_index: 10` stays visible on top of a video with `z_index: 0`.

## Events (live updates)

Several people can use the server at the same time. Whenever something changes, **every other connected client** gets an event on its WebSocket, so its UI can update without asking. You do not have to subscribe, every connection receives them.

Events have an `event` field (replies have `ok` instead), and `by`, the name of the user who did it. A client does **not** get an event for its own WebSocket commands, it already gets the reply. Changes made through HTTP (uploads, deletes) and by hardware are sent to everyone.

| Event | Sent when | Fields |
|---|---|---|
| `text_updated` | A text box was created or changed | `created` (true for a new one), `text`: the whole text box, as in [State](#state) |
| `text_removed` | A text box was deleted | `id` |
| `video_updated` | A video was created or changed (including pause and loop) | `created`, `video`: the whole video |
| `video_removed` | A video was deleted | `id` |
| `monitor_changed` | A client switched the output monitor | `monitor`, `monitors`, `texts`, `videos`. The items moved with the screen, so the whole state is sent |
| `monitors_changed` | A monitor was plugged in or unplugged (no `by`) | Same as `monitor_changed`. If the active monitor was unplugged, the output moved to another one and `monitor` shows it |
| `file_uploaded` | A file was uploaded | `type` (`fonts`, `videos`), `name`, `size` |
| `file_deleted` | A file was deleted | `type`, `name` |

```json
{ "event": "text_updated", "by": "alice", "created": false,
  "text": { "id": 1, "box_position": [10, 20], "alignment": "right", "z_index": 9, "...": "..." } }
```

```json
{ "event": "file_uploaded", "by": "alice", "type": "videos", "name": "intro.mp4", "size": 14733 }
```

The event always holds the values that are **really in effect** after the command, not what was requested. If a field was invalid, the event shows the old value.

Events are sent best-effort. If a client was disconnected for a while, it should send `{"state": true}` after reconnecting and refresh the file lists (`GET /api/<type>`).

## Uploading files

Logged-in clients can upload fonts and videos over HTTP. Files go to `resources/fonts/` and `resources/videos/`, and can then be used in `text` and `video` commands by their name.

All upload requests need the login token in a header: `Authorization: Bearer <token>` (the token from `POST /api/login`). A token in the URL is not accepted.

| Request | Meaning |
|---|---|
| `GET /api/storage` | **Preflight.** Free disk space and, per type, the size limit, the allowed extensions and how many bytes can be uploaded right now |
| `GET /api/<type>` | List the files of a type, for example `/api/videos` |
| `GET /api/<type>/<file name>` | **Download** a file (see [Downloading](#downloading)) |
| `PUT /api/<type>/<file name>` | Upload. The request body is the raw file |
| `DELETE /api/<type>/<file name>` | Delete a file |

`<type>` is `fonts` or `videos`.

`GET /api/storage` returns, for example:

```json
{
  "free_bytes": 64254136320,
  "min_free_bytes": 104857600,
  "usable_bytes": 64149278720,
  "types": [
    { "name": "videos", "path": "/api/videos", "max_bytes": 2147483648,
      "extensions": ["mp4", "m4v", "mov", "mkv", "webm", "avi"], "available_bytes": 2147483648 }
  ]
}
```

A successful upload answers `201` with `{"type":"videos","name":"intro.mp4","size":14733,"details":"Video: h264, 320x240"}`.

### What is checked, and when

1. **Before any byte of the file is read** (only the headers are looked at): the login token, the file name, the extension, the declared size (`Content-Length`) against the type limit, whether the file already exists, and whether the disk has enough free space. Free space that is needed by other uploads running at the same time is counted as taken. If you try to upload 200 MB with 100 MB free, you get `507` right away and nothing is written. The rest of the body is never read.
2. **While receiving:** the body is streamed to a hidden temporary file (`.upload-....part`) next to the final one, never into memory. If the connection breaks or the file is not accepted, the temporary file is deleted.
3. **After receiving, by looking inside the file** (done once):
   - **Fonts:** the first bytes must be a real TrueType/OpenType signature, then FreeType must load the font and a glyph from it.
   - **Videos:** FFmpeg must open it as MP4/MOV, Matroska/WebM or AVI, the container must match the extension (an MP4 renamed to `.mkv` is refused), it must contain a real video stream (audio-only files and cover-art-only files are refused), at most 8K, and the first frame must decode. FFmpeg only reads local files and gives up after 15 seconds.
4. Only then the temporary file is renamed to its final name.

### File names

Letters, digits, space, `_` and `-`, then exactly one dot and an allowed extension. At most 64 characters before the dot, 100 in total. Windows device names (`CON`, `NUL`, ...) are refused. The extension is stored in lower case. Existing files are never overwritten: delete first. `Raleway.ttf`, the default font, cannot be deleted.

### Status codes

| Code | Meaning |
|---|---|
| `200` | OK (list, delete, download) |
| `201` | Stored |
| `206` | Part of a file (download with `Range`) |
| `400` | Bad file name, extension not allowed, or empty file |
| `401` | Missing, invalid or expired token |
| `403` | Registration is disabled (`/api/register`), or the file is protected (delete) |
| `404` | No such URL, or no such file (delete) |
| `405` | Wrong method for that URL |
| `409` | The file already exists, or it is in use and cannot be deleted |
| `411` | `Content-Length` is missing (chunked uploads are not supported) |
| `413` | The file is bigger than the limit of its type |
| `415` | The content is not what the name says. The `error` field tells why |
| `416` | The `Range` of a download is outside the file |
| `507` | Not enough free disk space. `available_bytes` tells how much fits |

Every error body is JSON: `{"error": "..."}`.

> **Browser note:** when the server refuses an upload early (for example `507` or `413`), it stops reading the body. Some browsers then report a network error instead of showing the response. That is why you should call `GET /api/storage` first and compare with `file.size`, as the example below does. The server check stays in place as a second line of defence.

### Progress bar example (browser)

`fetch` cannot report upload progress, so use `XMLHttpRequest`. The percent reaches 100 when the last byte has been sent. After that the server still checks the file content, so show a "Checking file..." state until the response arrives. This stops users from thinking the page froze.

```html
<input type="file" id="file"> <progress id="bar" max="100" value="0"></progress>
<span id="status"></span>
<script>
async function upload(token, type, file) {
  const status = document.getElementById('status'), bar = document.getElementById('bar');
  const auth = { Authorization: 'Bearer ' + token };

  // 1. Preflight: nothing is uploaded yet
  const info = await (await fetch('/api/storage', { headers: auth })).json();
  const t = info.types.find(x => x.name === type);
  if (file.size > t.available_bytes) {
    status.textContent = file.size > t.max_bytes
      ? 'File is too big (limit ' + Math.round(t.max_bytes / 1048576) + ' MB)'
      : 'Not enough free disk space on the server';
    return;
  }

  // 2. Upload with progress
  const xhr = new XMLHttpRequest();
  xhr.open('PUT', '/api/' + type + '/' + encodeURIComponent(file.name));
  xhr.setRequestHeader('Authorization', 'Bearer ' + token);
  xhr.upload.onprogress = e => {
    if (!e.lengthComputable) return;
    const pct = Math.round(e.loaded / e.total * 100);
    bar.value = pct;
    status.textContent = pct < 100 ? 'Uploading ' + pct + '%' : 'Checking file...';
  };
  xhr.onload = () => {
    const body = JSON.parse(xhr.responseText || '{}');
    status.textContent = xhr.status === 201 ? 'Done: ' + body.name : 'Failed: ' + (body.error || xhr.status);
  };
  xhr.onerror = () => status.textContent = 'Network error';
  xhr.send(file);   // the browser sets Content-Length itself
}
document.getElementById('file').onchange = e => upload(localStorage.token, 'videos', e.target.files[0]);
</script>
```

With `curl`:

```bash
curl -X PUT -H "Authorization: Bearer $TOKEN" --data-binary @intro.mp4 http://localhost:8080/api/videos/intro.mp4
```

### Downloading

`GET /api/<type>/<file name>` sends the file. It needs the same `Authorization: Bearer <token>` header as everything else (the token is not accepted in the URL).

- `Content-Type` is set from the extension (for example `video/mp4`, `font/ttf`), and `Content-Length` is always sent, so you can show a download progress bar.
- **Resuming and seeking:** a single `Range` header is supported (`bytes=0-99`, `bytes=500-`, `bytes=-100`). The server answers `206` with `Content-Range`, or `416` if the range is outside the file. A multi-range or unreadable header is ignored and the whole file is sent.
- `?download=1` adds `Content-Disposition: attachment`, so a browser saves the file instead of showing it.
- Errors: `400` for a name that is not allowed, `401` without a valid token, `404` if there is no such file. Files that are still being uploaded are never visible.

A browser cannot put a header on `<a href>` or `<video src>`. Fetch the file with the header instead and save it:

```js
async function download(token, type, name) {
  const res = await fetch('/api/' + type + '/' + encodeURIComponent(name), { headers: { Authorization: 'Bearer ' + token } });
  if (!res.ok) throw new Error((await res.json()).error);
  const blob = await res.blob();
  const link = Object.assign(document.createElement('a'), { href: URL.createObjectURL(blob), download: name });
  link.click();
  URL.revokeObjectURL(link.href);
}
```

For a progress bar, read `res.body.getReader()` and compare the bytes received with the `Content-Length` header. With `curl`: `curl -H "Authorization: Bearer $TOKEN" -o intro.mp4 http://localhost:8080/api/videos/intro.mp4` (add `-C -` to resume a broken download).

### Adding another type (images, GIFs, ...)

Every type is one small object, an `UploadType` (`src/Upload/UploadType.h`), that holds its folder, size limit, allowed extensions, protected files, the download `Content-Type` per extension (`mimeTypes`) and a validation function. The routes (`/api/<type>`), the size and disk checks, the temporary file handling, listing, downloading, deleting and the events are shared and need no changes.

1. Create `src/Upload/ImageUploadType.cpp` with a function `UploadType makeImageUploadType(uint64_t maxBytes)`. Copy `FontUploadType.cpp` as a template. The `validate` function gets the path of the finished temporary file and returns `ValidationResult::success("details")` or `ValidationResult::failure("why")`. Look inside the file there (check the signature bytes, then parse it).
2. Declare it in `src/Upload/UploadTypes.h`.
3. Register it in `main.cpp`, next to the other two:
   ```cpp
   uploadRegistry->add(makeImageUploadType(10ull * 1024 * 1024));
   ```
4. Re-run CMake once (the source files are found with a glob).

The type name must not be `login`, `register`, `ws` or `storage`.

## Logs

Debug builds log to the console. Release builds log to `log.txt` (rotated at 5 MB).

## Security notes

- **Registration is open by default.** Anyone who can reach the server can create an account and control the display. Create your accounts, then set `auth.registration_enabled = false`. Or run on a trusted network, or restrict access with a firewall or reverse proxy.
- Every logged-in user can upload, download and delete fonts and videos, and every connected client sees what the others do (see [Events](#events-live-updates)). Uploads are limited by size, by free disk space (`upload.min_free_mb` always stays free) and by content checks, but they are still a way to fill the `resources` folder, so keep registration closed on untrusted networks.
- Uploaded files are checked by content, not by name. Font and video decoding still runs the FreeType and FFmpeg parsers on user data, so keep both libraries up to date.
- Change `jwt.secret` before using the server on a network, and keep it out of version control.
- Every WebSocket connection is cut after `websocket.idle_timeout_seconds` of silence, so abandoned connections do not pile up. Login tokens expire after `jwt.expiration_hours`; an already open WebSocket connection stays open as long as it is used.
- Without HTTPS, passwords and login tokens travel unencrypted, and the token is part of the WebSocket URL. Use `server.use_https` or a TLS reverse proxy outside a trusted network.
- Font and video commands only accept plain file names from `resources/fonts/` and `resources/videos/` (no folders, no `..`), and FFmpeg is limited to local files.

## License

See the [LICENSE](LICENSE) file.

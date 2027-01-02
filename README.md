<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/logo/open-download-accelerator-horizontal-reversed.svg">
    <img src="docs/logo/open-download-accelerator-horizontal-color.svg" width="480" alt="Open Download Accelerator logo">
  </picture>
</p>

<h1 align="center">Open Download Accelerator (ODA): free download manager for Windows and Linux</h1>

<p align="center">
  Fast downloads with up to 32 connections per file, resume, a browser extension for Chrome, Edge and Brave,<br>
  and a video downloader for YouTube and 1800+ other sites. Also FTP, HLS (<code>.m3u8</code>) and torrents.
</p>

<p align="center">
  <a href="#install-on-windows"><b>Windows</b></a> ·
  <a href="#install-on-linux-raspberry-pi-and-nas"><b>Linux, Raspberry Pi, NAS</b></a> ·
  <a href="#browser-extension-for-chrome-edge-and-brave"><b>Browser extension</b></a> ·
  <a href="#questions-and-answers"><b>Questions</b></a> ·
  <a href="https://bigmlab.com/oda"><b>Website</b></a>
</p>

---

## Features

- **Faster downloads:** up to 32 connections per file, with resume after a pause, crash or reboot
- **Browser extension:** takes over downloads from Chrome, Edge and Brave
- **Video downloader:** a button on videos in web pages, with the qualities the video has, or audio only;
  YouTube and 1800+ other sites through yt-dlp
- **More than web links:** HLS streams (`.m3u8`), FTP, magnet links and `.torrent` files
- Sorts files into folders by type: Video, Music, Documents, Compressed, Programs, Pictures
- One speed limit for all downloads, switched on and off from the toolbar
- Has the installed antivirus check every finished file
- Keeps itself and yt-dlp up to date (asks before updating itself)
- Window with dark and light theme, tray icon and command line
- **Small:** the window and the command line together are about 1 MB, nothing else to install; the portable
  version is a zip under 0.5 MB

## Install on Windows

Download **[Open-Download-Accelerator-Setup-1.5.2.exe](https://github.com/md-muqtadir-fuad/oda/releases/download/v1.5.2/Open-Download-Accelerator-Setup-1.5.2.exe)**
(54 MB) and run it. Older versions are on the [Releases](https://github.com/md-muqtadir-fuad/oda/releases) page.
It installs for your account only and can include yt-dlp, FFmpeg and Deno.

**Portable version:** [Open-Download-Accelerator-Tiny-1.5.2.zip](https://github.com/md-muqtadir-fuad/oda/releases/download/v1.5.2/Open-Download-Accelerator-Tiny-1.5.2.zip)
is under 0.5 MB (1 MB unpacked): unpack it anywhere, also on a USB stick, and start `oda-gui.exe`. It has the window,
the command line and the browser extension. Only video sites need yt-dlp; `oda --get-ytdlp` adds it.

Windows may say *"Windows protected your PC"* for a new program: choose
**More info → Run anyway**.

## Install on Linux, Raspberry Pi and NAS

The command line version is one file of about 0.5 MB that needs nothing else, so it also runs on small devices:
a Raspberry Pi, a NAS, a router. Get the archive for the processor:
**[oda-1.5.2-linux-x86_64.tar.gz](https://github.com/md-muqtadir-fuad/oda/releases/download/v1.5.2/oda-1.5.2-linux-x86_64.tar.gz)** for PCs, or
**[oda-1.5.2-linux-arm64.tar.gz](https://github.com/md-muqtadir-fuad/oda/releases/download/v1.5.2/oda-1.5.2-linux-arm64.tar.gz)**
for 64-bit ARM devices (`uname -m` says `aarch64`). Then:

```
tar xzf oda-*-linux-*.tar.gz
sudo install -m 755 oda-*/oda /usr/local/bin/oda
oda https://example.com/file.iso
```

Everything under [Command line](#command-line) works the same. Differences to Windows:

- There is no window. Downloads the browser extension hands over open in a terminal, or run in the background
  when there is none.
- `oda --install` connects Chrome, Edge, Brave and Chromium; the `extension` folder is in the archive.
- For video sites: `oda --get-ytdlp`, and `ffmpeg` from your distribution (`sudo apt install ffmpeg`): YouTube and
  others send picture and sound separately, and without it you get two files.
- https needs the `ca-certificates` package, or a `cacert.pem` next to `oda`.
- No antivirus check of finished files.

To build it yourself, see [Building from source](#building-from-source).

## Using Open Download Accelerator

### The window

| To | Do |
|---|---|
| Add a download | **Add link** (Ctrl+N), paste (Ctrl+V), drop a link or `.torrent` file, or copy a link anywhere |
| Pause / resume | Toolbar or right-click menu |
| Remove from the list | **Del** (finished files are kept; for an unfinished download it asks about the part loaded so far) |
| Remove and delete the file | **Shift+Del** (goes to the Recycle Bin) |
| Limit the speed | **Speed limiter** button; set the value in **Settings** |
| Quit | Right-click the tray icon → **Exit** (closing the window keeps downloads running) |

Settings and the download list are stored in `%APPDATA%\Open Download Accelerator`. Those of an
earlier version are copied there on the first start; close the earlier version first if it is running.

**Unfinished downloads** are kept in a hidden folder named `.oda-temp` inside the download folder, so only finished
files show up there. **Settings → Clean up** lists what downloads that are no longer in the list have left behind, and
deletes it if you agree.

**Updates.** Once a day Open Download Accelerator checks GitHub for a new version (one small
request to `api.github.com`). If there is one, it asks; on **Yes** it
downloads the setup, checks its SHA-256, and installs it in the background when
no download is running, then starts again. yt-dlp is kept up to date without asking. Turn this off in
**Settings**, or check now from the tray menu.

### Browser extension for Chrome, Edge and Brave

The installer connects the browsers. To add the extension:

1. Open `edge://extensions` or `chrome://extensions` and turn on **Developer mode**.
2. Click **Load unpacked** and choose the `extension` folder
   (in the window: **Settings → Open folder**).

Then:

- Hover a video and click the **ODA** button to download it, choosing a quality.
- Downloads of the file types listed in the popup go to Open Download Accelerator. If a site only
  allows the browser (for example, it answers *403 Forbidden*), the browser keeps
  the download.
- Right-click a link, video or page → **Download with Open Download Accelerator**.
- To keep a download in the browser, hold **Alt** while clicking it. The popup can
  also stop catching for 10 minutes or never catch from a site (`example.com`
  covers everything below it, too; `*` stands for any text).

If another download manager is installed, turn off its browser integration, or it takes the downloads first.

### Command line

```
oda [options] LINK...
```

| Option | Meaning |
|---|---|
| `-c N` | connections per file (1–32, default 8) |
| `-d DIR` | save into DIR |
| `-o NAME` | file name (single link) |
| `-i FILE` | download the links in a text file, one per line |
| `-l RATE` | speed limit, e.g. `500K`, `2M` |
| `-q H` | video quality: `1080`, `720`, ... or `audio` |
| `--categories` | sort into folders by type |
| `--cookies FILE` | use a `cookies.txt` export |
| `-x HOST:PORT` | proxy |
| `--get-ytdlp` | install or update yt-dlp |
| `--check-update` | is there a newer version? |
| `--clean` | delete what unfinished downloads left in the folder (asks first) |
| `--install` | connect the browsers (`--uninstall` to remove) |

`oda --help` lists every option. Ctrl+C pauses; run the same command again to resume.

```
oda -c 16 -d D:\Downloads https://example.com/file.iso
oda -q 720 https://www.youtube.com/watch?v=...
oda -i links.txt --categories
```

## Troubleshooting

| Problem | Fix |
|---|---|
| Video sites fail or show low qualities | yt-dlp updates itself daily; to force it: **Settings → Install / update yt-dlp**. Install Deno (`winget install DenoLand.Deno`) |
| Video and audio saved separately | Install FFmpeg (`winget install Gyan.FFmpeg`) |
| Browser downloads are not caught | The popup must say *connected* (run `oda --install`); check the file type list; turn off other download managers' browser integration |
| Windows asks before opening a downloaded program | Normal for files from the internet; if you trust it: right-click the file → **Properties → Unblock** |
| Files go into `Video\`, `Music\`, ... | Turn off **Sort into folders by type** in Settings |

Not supported: FTPS, DRM-protected video (Netflix, Spotify, ...), seeding torrents.

## Questions and answers

**Is Open Download Accelerator free?**
Yes, for everyone, at home and at work. There are no ads and no account. It is open source: the complete source code
is here, under the GNU GPL version 3. See [License](#license).

**Why are downloads faster with a download manager?**
Many servers limit the speed of each connection. Open Download Accelerator loads several parts of a file at the same time
and puts them together. It cannot be faster than your internet connection.

**Can it resume a broken download?**
Yes, after a pause, a lost connection or a restart of the computer, if the server allows it. Most do.

**How do I download a YouTube video?**
Point at the video and click the **ODA** button, or run `oda -q 720 LINK`. Only download what you are allowed to.

**How do I save an .m3u8 (HLS) stream as MP4?**
Add the link of the `.m3u8` file like any other link. With FFmpeg, which the setup can include, the result is one MP4 file.

**Does it run on a Raspberry Pi, a NAS or a router?**
Yes, if the processor and the system are 64-bit: `uname -m` must say `x86_64` or `aarch64`.

**Is there a portable version without a setup?**
Yes, for Windows the [tiny zip](#install-on-windows), and on Linux it is always one file.

## Building from source

Needs 64-bit MinGW-w64 gcc ([WinLibs](https://winlibs.com) or [MSYS2](https://www.msys2.org)).

```
build.bat
```

This builds `oda.exe` (command line and browser bridge) and `oda-gui.exe`
(the window). The installer is built with Inno Setup; see
[installer/README.md](installer/README.md).

**Linux:** `./build-linux.sh` makes `build/linux/here/oda` with the C compiler of the computer. The files of a
release (x86_64 and arm64, self-contained) need [zig](https://ziglang.org):
`ZIG=/path/to/zig ./build-linux.sh all`. The code is the same as on Windows; `src/posix/` has what differs.

## Tests

```
python -I tests\run_tests.py oda.exe
```

On Linux: `python3 -I tests/run_tests.py build/linux/here/oda`.

`tests\bench.py` measures download speed against a simulated distant server.
The `tests` folder also has unit, FTP, BitTorrent, window, browser and
hostile-server suites. They are isolated from an installed Open Download Accelerator; each
file's header explains how to run it.

## Project layout

| Path | Contents |
|---|---|
| `src/` | the program: engine, HTTP, FTP, HLS, BitTorrent, yt-dlp bridge, window, command line |
| `src/posix/` | what Linux needs in place of Windows: files, threads, HTTP connections, TLS |
| `extension/` | browser extension (Manifest V3) |
| `installer/` | Inno Setup script, the tiny and the Linux package |
| `docs/` | the website; the logo's drawings are in `docs/logo/` |
| `tests/` | test suites |

## License

Copyright (C) 2026-2027 [Big M Lab](https://bigmlab.com)

Open Download Accelerator is free and open-source software under the
[GNU General Public License, version 3](LICENSE) (GPLv3). You may use, study, share and change it; if you
share it, changed or not, you must pass on the source code under the same license. It comes without any warranty.

Versions 1.3.0 to 1.5.1 were released under the PolyForm Noncommercial License 1.0.0, earlier versions under MIT.
Bundled tools keep their own licenses: see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Screenshots

| Dark | Light |
|---|---|
| <img src="docs/img/look-dark.png" alt="Open Download Accelerator for Windows in the dark theme, with downloads running"> | <img src="docs/img/look-light.png" alt="Open Download Accelerator for Windows in the light theme, with downloads running"> |

<img src="docs/img/look-settings.png" width="420" alt="Settings of Open Download Accelerator: speed limit, folders, theme and updates">

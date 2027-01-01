<h1 align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/logo/open-download-manager-horizontal-reversed.svg">
    <img src="docs/logo/open-download-manager-horizontal-color.svg" width="440" alt="Open Download Manager">
  </picture>
</h1>

<p align="center">
  A multi-connection download manager for Windows, with a browser extension and video-site support.
</p>

<p align="center"><em>Called U-loader up to version 1.3.0.</em></p>

---

## Features

- Up to 32 connections per file, with resume after pause, crash or reboot
- Dark and light theme, or the same as Windows (**Settings → Theme**)
- Catches downloads from Chrome, Edge and Brave
- Video button on web pages: pick the quality (only the ones the video has) or audio only
- YouTube and 1800+ other sites through yt-dlp
- HLS streams (`.m3u8`), FTP, magnet links and `.torrent` files
- Sorts files into folders by type: Video, Music, Documents, Compressed, Programs, Pictures
- One speed limit for all downloads, switched on and off from the toolbar
- Has the installed antivirus check every finished file
- Keeps itself and yt-dlp up to date (asks before updating itself)
- Window, command line and tray icon; no runtime needed (about 500 KB)

## Install

Download **[Open-Download-Manager-Setup-1.4.0.exe](https://github.com/md-muqtadir-fuad/odm/releases/download/v1.4.0/Open-Download-Manager-Setup-1.4.0.exe)**
(54 MB) and run it. Older versions are on the [Releases](https://github.com/md-muqtadir-fuad/odm/releases) page.
It installs for your account only and can include yt-dlp, FFmpeg and Deno.

**Little space, or no setup wanted?** [Open-Download-Manager-Tiny-1.4.0.zip](https://github.com/md-muqtadir-fuad/odm/releases/download/v1.4.0/Open-Download-Manager-Tiny-1.4.0.zip)
is under 0.5 MB (1 MB unpacked): unpack it anywhere, also on a USB stick, and start `odm-gui.exe`. It has the window,
the command line and the browser extension. Only video sites need yt-dlp; `odm --get-ytdlp` adds it.

Windows may say *"Windows protected your PC"* for a new program: choose
**More info → Run anyway**.

To build it yourself, see [Building](#building).

## Using Open Download Manager

### Window

| To | Do |
|---|---|
| Add a download | **Add link** (Ctrl+N), paste (Ctrl+V), drop a link or `.torrent` file, or copy a link anywhere |
| Pause / resume | Toolbar or right-click menu |
| Remove from the list | **Del** (files are kept) |
| Remove and delete the file | **Shift+Del** (goes to the Recycle Bin) |
| Limit the speed | **Speed limiter** button; set the value in **Settings** |
| Quit | Right-click the tray icon → **Exit** (closing the window keeps downloads running) |

Settings and the download list are stored in `%APPDATA%\Open Download Manager`. Those of U-loader (the name up
to version 1.3.0) are copied there on the first start; a running U-loader must be closed first.

**Updates.** Once a day Open Download Manager checks GitHub for a new version (one small
request to `api.github.com`). If there is one, it asks; on **Yes** it
downloads the setup, checks its SHA-256, and installs it in the background when
no download is running, then starts again. yt-dlp is kept up to date without asking. Turn this off in
**Settings**, or check now from the tray menu.

### Browser extension

The installer connects the browsers. To add the extension:

1. Open `edge://extensions` or `chrome://extensions` and turn on **Developer mode**.
2. Click **Load unpacked** and choose the `extension` folder
   (in the window: **Settings → Open folder**).

Then:

- Hover a video and click the **ODM** button to download it, choosing a quality.
- Downloads of the file types listed in the popup go to Open Download Manager. If a site only
  allows the browser (for example, it answers *403 Forbidden*), the browser keeps
  the download.
- Right-click a link, video or page → **Download with Open Download Manager**.
- To keep a download in the browser, hold **Alt** while clicking it. The popup can
  also stop catching for 10 minutes or never catch from a site (`example.com`
  covers everything below it, too; `*` stands for any text).

If another download manager is installed, turn off its browser integration, or it takes the downloads first.

### Command line

```
odm [options] LINK...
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
| `--install` | connect the browsers (`--uninstall` to remove) |

`odm --help` lists every option. Ctrl+C pauses; run the same command again to resume.

```
odm -c 16 -d D:\Downloads https://example.com/file.iso
odm -q 720 https://www.youtube.com/watch?v=...
odm -i links.txt --categories
```

## Troubleshooting

| Problem | Fix |
|---|---|
| Video sites fail or show low qualities | yt-dlp updates itself daily; to force it: **Settings → Install / update yt-dlp**. Install Deno (`winget install DenoLand.Deno`) |
| Video and audio saved separately | Install FFmpeg (`winget install Gyan.FFmpeg`) |
| Browser downloads are not caught | The popup must say *connected* (run `odm --install`); check the file type list; turn off other download managers' browser integration |
| Windows asks before opening a downloaded program | Normal for files from the internet; if you trust it: right-click the file → **Properties → Unblock** |
| Files go into `Video\`, `Music\`, ... | Turn off **Sort into folders by type** in Settings |

Not supported: FTPS, DRM-protected video (Netflix, Spotify, ...), seeding torrents.

## Building

Needs 64-bit MinGW-w64 gcc ([WinLibs](https://winlibs.com) or [MSYS2](https://www.msys2.org)).

```
build.bat
```

This builds `odm.exe` (command line and browser bridge) and `odm-gui.exe`
(the window). The installer is built with Inno Setup; see
[installer/README.md](installer/README.md).

## Tests

```
python -I tests\run_tests.py odm.exe
```

`tests\bench.py` measures download speed against a simulated distant server.
The `tests` folder also has unit, FTP, BitTorrent, window, browser and
hostile-server suites. They are isolated from an installed Open Download Manager; each
file's header explains how to run it.

## Project layout

| Path | Contents |
|---|---|
| `src/` | the program: engine, HTTP, FTP, HLS, BitTorrent, yt-dlp bridge, window, command line |
| `extension/` | browser extension (Manifest V3) |
| `installer/` | Inno Setup script |
| `docs/` | the website; the logo's drawings are in `docs/logo/` |
| `tests/` | test suites |

## License

Free for non-commercial use under the
[PolyForm Noncommercial License 1.0.0](LICENSE).
Versions before 1.3.0 were released under MIT.
Bundled tools keep their own licenses: see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Screenshots

| Dark | Light |
|---|---|
| <img src="docs/img/look-dark.png" alt="The window in the dark theme, with downloads running"> | <img src="docs/img/look-light.png" alt="The window in the light theme, with downloads running"> |

<img src="docs/img/look-settings.png" width="420" alt="The Settings window in the dark theme">

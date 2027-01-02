# Changelog

## Unreleased

Fixes from an independent review of the whole program and from an overload test: what happens when two things collide,
when a server answers oddly, and when memory or disk run out.

### Fixed
- **Nothing that is already there is replaced.** A file that is saved under the same name while a download runs stays
  as it is, and the download gets another name, such as "report (1).pdf".
- **Two downloads with the same name keep apart**, also when both are paused and started again, in the window and on
  the command line. Starting the same link several times at once works.
- A paused HLS stream no longer goes on with the data of another stream whose link differs only after the "?". A
  stream with a new token in its link still goes on where it stopped.
- **An expired link keeps what is already there.** When the server answers with a sign-in page or an error message
  instead of the file, the download stops with an error and the part on the disk stays; before, the page was saved
  as the file.
- When a connection breaks off, the answer to the next try is checked: a web page or a file of another length is no
  longer built into the result.
- The browser keeps its own download when the server sends Open Download Accelerator something else than it sends the
  browser, for example because the file is the answer to a form.
- Torrents: pieces from an earlier run are read again before a torrent counts as complete, and damaged ones are
  downloaded again.
- *Clean up* on the command line (`oda --clean`) leaves paused downloads alone that are in the window's list.
- A damaged download list is kept as `downloads.txt.bad` and the copy from the last start is used; before, the window
  started with an empty list. Lists are written to the disk before they replace the old one.
- **Little memory:** the downloads use fewer connections instead of the program disappearing without a word. If even
  that does not help, it saves the list and says why it has to close.
- **Full disk:** the downloads that wait are paused with one notice, instead of failing one after the other. Room that
  running downloads still need is counted, so that the ones that were started can finish. The last 20 MB of the disk
  with the list are left free.
- Links that arrive one after the other are saved while they arrive. (They were lost when the program was ended by
  force before there was a break.)
- Many downloads with many connections from one server no longer fail with "The operation timed out".
- Deleting a large unfinished stream no longer freezes the window.
- When many downloads end together, one notice says how many.
- What was downloaded of a file that the server cannot continue is deleted when it fails or is paused: it was of no use.
- Video sites: `-o NAME` for a second video no longer answers "Already downloaded".
- Files that a server sends compressed without being asked to are unpacked.
- HLS streams with more than one initialization segment (`EXT-X-MAP`) are joined correctly.
- Finished files with a very long path (260 characters and more) are marked as coming from the internet and checked by
  the antivirus too.
- Very long cookies no longer push out the others, and a cookie for a whole ending such as ".com" is refused.
- Invisible characters that turn the direction of writing around are removed from file names: they can make a program
  look like a picture.

## 1.5.2 (2027-01-02)

### Changed
- **New license: Open Download Accelerator is now open source under the GNU General Public License, version 3
  (GPLv3)**, Copyright (C) Big M Lab. Everybody may use it, also at work, and study, share and change it; whoever
  shares it must pass on the source code under the same license. Versions 1.3.0 to 1.5.1 stay under the PolyForm
  Noncommercial License.
- The setup, the program's details in Windows and the website name Big M Lab as the publisher.

## 1.5.1 (2027-01-02)

### Changed
- New addresses: the project is at <https://github.com/md-muqtadir-fuad/oda>, the website at <https://bigmlab.com/oda>.
  The update check, the setup and the README files in the downloads use them. Version 1.5.0 finds this update by
  itself.

### Fixed
- HLS streams with the same file name that were started at the same moment could choose the same name; one of them
  then stopped with an error.

## 1.5.0 (2027-01-02)

### New name
- **Open Download Manager is now called Open Download Accelerator**, because another program already had that
  name. The window is `oda-gui.exe` and the command line is `oda` instead of `odm`. Settings and the download
  list are copied from `%APPDATA%\Open Download Manager` (or `U-loader`) on the first start, and the old folder is
  left as it is. Unfinished downloads resume and the browser extension stays connected. Versions up
  to 1.4.0 announce this version and open its page; run the setup from there.

### New
- **Linux** ([#24](https://github.com/md-muqtadir-fuad/oda/issues/24)): the command line version as one file of
  about 0.5 MB that needs nothing else, for PCs (x86_64) and 64-bit ARM devices such as a Raspberry Pi, a NAS or
  a router (arm64). Downloads, resuming, FTP, HLS streams, torrents, video sites with yt-dlp and the browser
  extension work as on Windows. There is no window yet.
- **Clean up**: *Settings > Clean up* (or a right-click on an empty part of the list, or `oda --clean`) finds what
  unfinished downloads that are no longer in the list have left on the disk, shows names and size, and deletes it if
  you agree. Running and listed downloads are never touched.

### Changed
- **Only finished files show up in the download folder.** Partial files, the segments of a stream, and picture and
  sound waiting to be joined are kept in a hidden folder (`.oda-temp`) next to them, on the same drive, and it
  disappears with the last of them. Downloads begun by an earlier version continue where they are. Torrents still
  write into the download folder directly.
- *Del* on an unfinished download asks whether the part loaded so far should go too.

### Fixed
- `-o NAME` was ignored for HLS streams.
- A site with a bad certificate is reported much sooner (it was asked four times first).
- The logo in the setup no longer sticks to the corner of the window, and the blue backgrounds are gone.
- Without FFmpeg, a video that comes as separate picture and sound is still saved as two files, but now the
  message says why and what to install.

## 1.4.0 (2027-01-01)

### New name
- **U-loader is now called Open Download Manager.** The window is `odm-gui.exe` and the command line is
  `odm` instead of `uloader`. Settings and the download list are copied from `%APPDATA%\U-loader` on the
  first start (the old folder is left as it is), unfinished downloads resume, and the browser extension
  stays connected. Version 1.3.0 tells you about this version and opens its download page; run the setup
  from there once, and later updates install by themselves again.
- **New logo** in the window, the browser extension, the setup and the website. The icon next to the clock
  has a version for dark and one for light taskbars and changes along with Windows.

### New
- **Dark theme** ([#20](https://github.com/md-muqtadir-fuad/oda/issues/20)): the window, all dialogs,
  messages and menus in dark. *Settings > Theme* offers Dark, Light and Same as Windows and changes the
  open window at once. New installations start dark; existing ones stay light until you change it. The
  button on videos follows the colors of the page.
- **Leave a download to the browser** ([#18](https://github.com/md-muqtadir-fuad/oda/issues/18)):
  hold *Alt* while clicking and the browser keeps that one download. The extension popup can also stop
  catching for 10 minutes, or never catch from the site you are on; the list of sites is in the popup's
  settings and accepts wildcards (`*.example.com`).
- **Antivirus check** ([#23](https://github.com/md-muqtadir-fuad/oda/issues/23)): every finished file
  goes through Windows' attachment check, so the installed antivirus scans it and it gets the "downloaded
  from the internet" mark, as files from a browser do. Windows may therefore ask before it opens a
  downloaded program. The address kept with the file has no password or query in it. While the antivirus
  is busy the window says *Checking for viruses*, and the next download in the queue already starts.
- **Tiny edition**: `Open-Download-Manager-Tiny-1.4.0.zip`, under 0.5 MB, for computers with little space or
  without a setup: unpack and start. Everything but the helper programs for video sites; `odm --get-ytdlp`
  adds yt-dlp when you want it.

### Changed
- **Faster downloads** ([#17](https://github.com/md-muqtadir-fuad/oda/issues/17)): a connection that has
  finished its part now helps the one that would finish last, by the speeds measured so far, instead of
  halving the largest part. In the project's benchmark (`tests/bench.py`, a simulated distant server) files
  arrive about 35% sooner when the connections have very different speeds, 30% sooner from a server that only
  allows four connections, and 12% sooner from a far-away one; with equal speeds nothing changes.
- A connection that goes silent no longer holds up the end of a download until the network timeout: after a
  few seconds the others take over its part.
- When a server refuses more connections (503 or 429), the refused ones stop asking for a while instead of
  trying again and again. When the server says how long to wait (up to 30 seconds), the program does.
- Sites that turn away programs which call themselves a browser (403 or 429) are asked once more under the
  program's own name.
- YouTube: when yt-dlp is too old for a change on YouTube's side (missing qualities, or a download refused with
  403), it is updated and the video is looked up again. The message no longer asks for Deno when Deno is there.
- **Safer updates** ([#23](https://github.com/md-muqtadir-fuad/oda/issues/23)): Open Download Manager runs a
  downloaded setup only if its SHA-256 is the one GitHub lists for the release. Without one it opens the
  download page instead.

### Fixed
- `odm -o NAME` with a video link and a name without an extension: the video could not be put together at the
  end. The name now gets the video's extension.

## 1.3.0 (2026-11-22)

### New
- **Categories** ([#1](https://github.com/md-muqtadir-fuad/oda/issues/1)): downloads are sorted into
  `Video`, `Music`, `Documents`, `Compressed`, `Programs` and `Pictures` folders by file type. On by
  default in the window (Settings), `--categories` on the command line. A folder you choose for one
  download is used as it is.
- **Speed limiter** ([#2](https://github.com/md-muqtadir-fuad/oda/issues/2)): one limit for all
  downloads together, switched on and off with the *Speed limiter* toolbar button or the tray menu.
  Running downloads follow a change at once.
- **Video quality per download** ([#3](https://github.com/md-muqtadir-fuad/oda/issues/3)): the
  video button's menu and the extension popup offer Best, 2160p, 1440p, 1080p, 720p, 480p, 360p and
  Audio only. Also in the Add dialog and as `-q audio` on the command line.
- **Updates** ([#10](https://github.com/md-muqtadir-fuad/oda/issues/10),
  [#11](https://github.com/md-muqtadir-fuad/oda/issues/11)): once a day U-loader checks GitHub
  for a new version and asks before updating; on Yes it downloads and installs silently when no
  download is running, then starts again. yt-dlp updates itself, and a video that suddenly cannot
  be found triggers a yt-dlp update and one more try. *Check for updates* in the tray menu,
  `--check-update` on the command line.
- **Only real qualities** ([#9](https://github.com/md-muqtadir-fuad/oda/issues/9)): the video
  button and the popup offer only the heights the video really has.
- **Add to browser** ([#13](https://github.com/md-muqtadir-fuad/oda/issues/13)): on first start
  U-loader shows how to add its browser extension (it copies the extensions page address and the
  folder) and notices when the extension connects.
- **Smaller setup** ([#12](https://github.com/md-muqtadir-fuad/oda/issues/12)): a 3 MB FFmpeg
  built for U-loader's stream copy instead of the 217 MB full build, now under the LGPL.
- The browser keeps a download that U-loader cannot get (for example when the site answers
  "403 Forbidden" to anything but the browser), and says why.

### Changed
- **License** ([#8](https://github.com/md-muqtadir-fuad/oda/issues/8)): U-loader is now under the
  PolyForm Noncommercial License 1.0.0 - free to use, study and change, but not for commercial
  purposes. Earlier versions were released under MIT.
- **Minimize** ([#7](https://github.com/md-muqtadir-fuad/oda/issues/7)) keeps the window on the
  taskbar. Only closing the window keeps U-loader running in the notification area.
- Downloaded files are dated with the time they were downloaded, not the server's date.
- The video button is a small "U-loader" chip (just the icon on small videos) and never wraps.
- One version number for the program and the extension.

### Fixed
- Streams (HLS): two downloads that got the same name (for example from a site that calls every
  video `1080p.av1.mp4.m3u8`) shared a folder and broke each other, ending in
  "could not write ... (disk full?)". Each download now owns its folder, and the error messages say
  what really happened. No more `name.mp4.mp4`.
- A file that changes on a server without a version tag (ETag) is no longer saved as a mix of the
  old and the new file; a different file of the same name and size is no longer taken for
  "already downloaded".
- Video titles with line breaks can no longer make yt-dlp's output point to the wrong link.
- Cookies and login headers stay with the site they belong to (redirects to another site,
  HTTPS-to-HTTP and port changes).
- The window no longer freezes when a download is paused and resumed quickly, and plain *Del* no
  longer deletes the partial data of a paused download.
- A handle leak of about one Windows handle per download, which mattered in a window left open for
  weeks.
- FTP: no more tight reconnect loops against servers that answer "421 too many connections".
- Torrents: many robustness fixes (bad peers, lying metadata, read-only files); the tracker is told
  "stopped" when you press Ctrl+C.
- About 75 smaller findings of a full code audit.

## 1.1.0 (2026-11-18)

First public version: multi-connection downloads with resume, the window, the command line, the
browser extension with download capture and the video button, video sites through yt-dlp, HLS
streams, FTP and BitTorrent.

Open Download Accelerator for Linux

One program file, "oda". It needs nothing else on the computer: not a desktop, not Python,
not a particular distribution. Runs on 64-bit PCs (x86_64) and 64-bit ARM devices (arm64:
Raspberry Pi with a 64-bit system, most NAS boxes and newer routers).

Try it here:

    ./oda https://example.com/file.iso

Install it for everybody on this computer:

    sudo install -m 755 oda /usr/local/bin/oda

Use it:

    oda LINK                 download into the current folder, 8 connections
    oda -d /data LINK        ... into /data
    oda -i links.txt         all links in a file, one per line
    oda                      ask for links
    oda --help               everything else

http, https, ftp, .m3u8 streams, magnet links and .torrent files work as they are. Ctrl+C
pauses; the same command again goes on where it stopped. Unfinished data is in a hidden
folder, .oda-temp, next to the files; "oda --clean" deletes what is no longer needed.

- https needs the system's list of trusted certificates (the package "ca-certificates"; every
  desktop has it). On a small device without one, put a cacert.pem next to oda
  (https://curl.se/docs/caextract.html).
- Videos from YouTube and other sites need yt-dlp: oda --get-ytdlp fetches it (about 41 MB).
  Install ffmpeg as well (sudo apt install ffmpeg): many sites, YouTube among them, send
  picture and sound separately, and without it you get two files. For all qualities of
  YouTube also get deno (https://deno.com).
- Chrome, Edge, Brave, Chromium: oda --install connects them. Then open chrome://extensions,
  turn on "Developer mode", click "Load unpacked" and choose the folder "extension". Keep oda
  and that folder where they are afterwards.
- A proxy is taken from $https_proxy / $http_proxy, or -x host:port.
- Settings are in ~/.config/open-download-accelerator. To remove the program: oda --uninstall,
  then delete oda and that folder.

There is no window on Linux yet; that is for Windows.

https://bigmlab.com/oda
Copyright (C) 2026-2027 Big M Lab. Free software under the GNU General Public License,
version 3, without any warranty: see LICENSE.txt. Included libraries: THIRD-PARTY.txt.
Source code: https://github.com/md-muqtadir-fuad/oda

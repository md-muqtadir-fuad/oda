# Building the setup program

`build-installer.bat` makes `installer\out\Open-Download-Manager-Setup-<version>.exe`:
an *I agree -> Next -> Install* setup that installs Open Download Manager for the
current Windows user (no administrator rights) into
`%LOCALAPPDATA%\Programs\Open Download Manager`.

## Once

```
winget install JRSoftware.InnoSetup     the setup compiler (Inno Setup 6)
winget install DenoLand.Deno            optional part: Deno
odm --get-ytdlp                     optional part: yt-dlp (next to odm.exe)
```

FFmpeg is built from source by `installer\build-ffmpeg.sh` (run it from Git
Bash; it needs MinGW-w64 gcc). It is a 3 MB build with just what Open Download Manager's
stream copy needs, under the LGPL; the full builds are over 200 MB.

## Each release

1. Set the version in `src\odm.h` (`UL_VERSION`), `src\gui.rc` (both
   `VERSIONINFO` numbers), `extension\manifest.json` and `odm.iss`
   (`AppVersion`), and add the release to `CHANGELOG.md`.
2. `sh installer/build-ffmpeg.sh` (Git Bash; once per FFmpeg version), then
   check it: `python -I tests\ffmpeg_e2e.py installer\bin\ffmpeg.exe`.
3. Run `installer\build-installer.bat`. It builds Open Download Manager, copies the
   helper programs it finds into `installer\bin\` (a missing one is simply
   left out of the setup) and compiles `odm.iss`. Then `python installer\build-tiny.py` packs the tiny
   edition (the programs and the extension, no helper programs) from the same build; it stops if the zip
   would reach 1 MB.
4. Try the setup on a clean account: install, download a file and a
   video, uninstall.
5. Publish a GitHub release named `v<version>` with the setup attached as
   `Open-Download-Manager-Setup-<version>.exe` - installed copies find it there and offer
   the update (see below). Version 1.3.0 (U-loader) sees the release too, but
   opens its page instead of installing it: it only trusts files at the
   repository's old address. Attach `Open-Download-Manager-Tiny-<version>.zip` too. Also attach the FFmpeg source tarball named in
   `build-ffmpeg.sh` (and its `.asc`) and link it in the release notes, as
   [THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md) promises (LGPL;
   FFmpeg asks for the source next to the binary).
6. Point the download links at the new setup: the button and version line in
   `docs/index.html` (and its `downloadUrl`; also the tiny edition's link), and the Install section of
   `README.md`.

## Updates

Once a day, installed copies of Open Download Manager ask the GitHub API for the latest
release. If it is newer, Open Download Manager asks the user; on *Yes* it downloads the
attached `Open-Download-Manager-Setup-<version>.exe` in the background, checks its size
against the one GitHub announces, and runs it silently
(`/VERYSILENT /RESTARTAPP`) once no download is running - the setup
replaces the program and starts it again. yt-dlp updates itself the same
day without asking. Users can turn both off in Settings.

`installer\bin\` and `installer\out\` are not committed (the helper programs
are large and have their own release cycles).

## What the setup does

- Licence page: Open Download Manager's licence followed by the third-party notices.
- Components: Open Download Manager (always), yt-dlp, FFmpeg, Deno.
- Options: connect the browsers (`odm --install`, on by default), a
  desktop icon, start with Windows in the notification area.
- Start-menu entry; at the end it can start Open Download Manager and show the
  extension folder for *Load unpacked* in Chrome or Edge.
- Uninstall: closes Open Download Manager, disconnects the browsers
  (`odm --uninstall`) and removes the program. Downloads and the
  settings in `%APPDATA%\Open Download Manager` are kept.

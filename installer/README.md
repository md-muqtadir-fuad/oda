# Building the setup program

`build-installer.bat` makes `installer\out\Open-Download-Accelerator-Setup-<version>.exe`:
an *I agree -> Next -> Install* setup that installs Open Download Accelerator for the
current Windows user (no administrator rights) into
`%LOCALAPPDATA%\Programs\Open Download Accelerator`.

## Once

```
winget install JRSoftware.InnoSetup     the setup compiler (Inno Setup 6)
winget install DenoLand.Deno            optional part: Deno
oda --get-ytdlp                     optional part: yt-dlp (next to oda.exe)
```

FFmpeg is built from source by `installer\build-ffmpeg.sh` (run it from Git
Bash; it needs MinGW-w64 gcc). It is a 3 MB build with just what Open Download Accelerator's
stream copy needs, under the LGPL; the full builds are over 200 MB.

The logo in the setup comes from `installer\pictures\`. When the logo changes, replace
`installer\logo-mark.png` and run `python installer\build-pictures.py` (needs Pillow).

## Each release

1. Set the version in `src\oda.h` (`UL_VERSION`), `src\gui.rc` (both
   `VERSIONINFO` numbers), `extension\manifest.json` and `oda.iss`
   (`AppVersion`), and add the release to `CHANGELOG.md`.
2. `sh installer/build-ffmpeg.sh` (Git Bash; once per FFmpeg version), then
   check it: `python -I tests\ffmpeg_e2e.py installer\bin\ffmpeg.exe`.
3. Run `installer\build-installer.bat`. It builds Open Download Accelerator, copies the
   helper programs it finds into `installer\bin\` (a missing one is simply
   left out of the setup) and compiles `oda.iss`. Then `python installer\build-tiny.py` packs the tiny
   edition (the programs and the extension, no helper programs) from the same build; it stops if the zip
   would reach 1 MB.
   For Linux, `ZIG=/path/to/zig ./build-linux.sh all` (on Linux or in WSL) makes
   `build/linux/oda-<version>-linux-x86_64.tar.gz` and `-arm64.tar.gz`; it also stops at 1 MB. Attach both:
   `oda --check-update` on Linux looks for these names.
4. Try the setup on a clean account: install, download a file and a
   video, uninstall.
5. Publish a GitHub release named `v<version>` with the setup attached as
   `Open-Download-Accelerator-Setup-<version>.exe` - installed copies find it there and offer
   the update (see below). For a while, attach the same file a second time as
   `Open-Download-Manager-Setup-<version>.exe`: version 1.4.0, which had that name, only
   looks for it. Version 1.3.0 (U-loader) sees the release too, but
   opens its page instead of installing it: it only trusts files at the
   repository's old address. Attach `Open-Download-Accelerator-Tiny-<version>.zip` too. Also attach the FFmpeg source tarball named in
   `build-ffmpeg.sh` (and its `.asc`) and link it in the release notes, as
   [THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md) promises (LGPL;
   FFmpeg asks for the source next to the binary).
6. Point the download links at the new setup: the button and version line in
   `docs/index.html` (and its `downloadUrl`; also the tiny edition's link), and the Install section of
   `README.md`.

## Updates

Once a day, installed copies of Open Download Accelerator ask the GitHub API for the latest
release. If it is newer, Open Download Accelerator asks the user; on *Yes* it downloads the
attached `Open-Download-Accelerator-Setup-<version>.exe` in the background, checks its size
against the one GitHub announces, and runs it silently
(`/VERYSILENT /RESTARTAPP`) once no download is running - the setup
replaces the program and starts it again. yt-dlp updates itself the same
day without asking. Users can turn both off in Settings.

`installer\bin\` and `installer\out\` are not committed (the helper programs
are large and have their own release cycles).

## What the setup does

- Licence page: Open Download Accelerator's licence followed by the third-party notices.
- Components: Open Download Accelerator (always), yt-dlp, FFmpeg, Deno.
- Options: connect the browsers (`oda --install`, on by default), a
  desktop icon, start with Windows in the notification area.
- Start-menu entry; at the end it can start Open Download Accelerator and show the
  extension folder for *Load unpacked* in Chrome or Edge.
- Uninstall: closes Open Download Accelerator, disconnects the browsers
  (`oda --uninstall`) and removes the program. Downloads and the
  settings in `%APPDATA%\Open Download Accelerator` are kept.

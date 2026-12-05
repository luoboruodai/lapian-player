<p align="center">English　｜　<a href="README.md">简体中文</a></p>

<h1 align="center">Lapian Player</h1>

<p align="center">Study a transition frame by frame, export the exact shot, and write an illustrated film analysis.</p>
<p align="center"><a href="#download"><b>Download 0.2.0</b></a>　 <a href="#quick-start">Quick start</a>　 <a href="https://github.com/luoboruodai/lapian-player/releases/tag/v0.2.0">Release notes</a></p>

![The review workspace showing an original motion study at frame 48 with in and out points on the timeline](docs/screenshots/workspace-0.2.webp)

## Download

| Platform | Installer | Installation |
| --- | --- | --- |
| Windows 10/11 x64 | [Windows setup EXE](https://github.com/luoboruodai/lapian-player/releases/download/v0.2.0/Lapian-0.2.0-setup.exe) | Install for the current user or extract the [portable ZIP](https://github.com/luoboruodai/lapian-player/releases/download/v0.2.0/Lapian-0.2.0-portable.zip). |
| macOS 26 or later, Apple Silicon | [Mac installer PKG](https://github.com/luoboruodai/lapian-player/releases/download/v0.2.0/Lapian-0.2.0-macos-arm64.pkg) | Run the installer or use the [drag-and-drop DMG](https://github.com/luoboruodai/lapian-player/releases/download/v0.2.0/Lapian-0.2.0-macos-arm64.dmg). |

[SHA-256 checksums](https://github.com/luoboruodai/lapian-player/releases/download/v0.2.0/SHA256SUMS.txt) cover all downloadable packages. The Windows installer is unsigned. The Mac app is ad-hoc signed and the package is not notarized.

## Quick start

1. **Open a film.** Drop a local video onto the window. For Bilibili, choose the online playback button and enter a BV number or URL.
2. **Find the cut.** Press Space to pause, then PgUp or PgDn to step through the shot. Use the waveform to align a movement with a beat.
3. **Export a clip.** Press I on the first frame and O on the last. Press L to loop the range, or click Export Clip between Mark and Snapshot to save an MP4. Both endpoints are included.
4. **Write the analysis.** Add marks, notes, or PNG snapshots. Open Report, edit the manuscript, and export a PDF with stills and timecodes alongside the relevant passages.

## Film reports

Compare the editing rhythm, luma waveform, RGB parade and chroma distribution with the shots that produced them. The editor keeps the film references and manuscript in view while you write about motion, colour, composition and typography.

![The report editor with the motion study, reference frames and manuscript](docs/screenshots/report-0.2.webp)

AI drafting is optional. Connect OpenAI, DeepSeek, Kimi, Google Gemini, Alibaba Cloud Model Studio or a compatible endpoint with your own API key, then select a model. Drafting sends the selected film evidence to that provider and uses its quota. Playback, clip export, manual writing and PDF export work offline. [Privacy and credential storage](packaging/PRIVACY.txt)

## Build

On macOS, install the Homebrew dependencies and run:

```sh
brew install cmake ninja qt sound-touch curl dav1d pkgconf python
./scripts/build-macos.sh
./scripts/package-macos.sh
```

Windows builds use Visual Studio 2022, Qt 6.8.3 and Inno Setup 6. The Windows workflow builds the media dependencies, runs CTest, creates the installer and exercises the installed payload. [Windows workflow](.github/workflows/build.yml)　[Dependencies](docs/deps.md)

## Credits and license

Based on [HappinessJo/lapian-player](https://github.com/HappinessJo/lapian-player), originally by **HappinessJo**. This independently maintained fork adds a native macOS version, a redesigned workspace, clip export and illustrated film reports. [Report an issue with this fork](https://github.com/luoboruodai/lapian-player/issues).

[MIT license](LICENSE) for the project. Qt, FFmpeg, SoundTouch and other dependencies retain their [individual licenses](licenses/THIRD-PARTY-NOTICES.md).

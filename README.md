# Harmonious

Harmonious is an offline-first Linux desktop music player written in C++20/C11 and Qt6. It plays local files through a 64-bit floating-point DSP pipeline with ALSA and PipeWire outputs, and supports optional modules for Soulseek and 4-stem remixing.

The core player is MIT-licensed and does not bundle any P2P code or ML model weights. Optional modules are distributed separately and installed from Settings.

## Screenshots

### Player (Obsidian Dark & Braun Ceramic)
Two-column listening stage with responsive artwork, clickable Signal Path format strip, compact actions (`Favorite`, `Bookmark`, `Tags`, `Mashup ▾`, `Fetch ▾`), and a switchable `Lyrics` / `Details & Up Next` panel.
![Player — Obsidian Dark](docs/screenshots/player-dark.png)
![Player — Braun Ceramic](docs/screenshots/player-light.png)

### DSP Rack
60-band parametric EQ, 10-band graphic EQ, unified 0 dB filter frame with dashed `PREAMP` reference line, undo/redo history, 65+ AutoEQ presets, per-device auto-switching profiles, and bit-perfect bypass.
![DSP Rack](docs/screenshots/dsp-rack.png)

### Signal Path Inspector & Mini-Player
Live non-modal signal chain telemetry (DAC model/chip, significant bits, mixer dB, latency, XRUNs) and compact floating mini-player (`Ctrl+M`).
![Signal Path Inspector](docs/screenshots/signal-path.png)
![Compact Mini-Player](docs/screenshots/mini-player.png)

### Remix Studio (Quick Mashup & 4-Stem Studio)
Switch between **Quick Mashup** (`Vocals × Instrumental` with separate per-deck search bars and album artwork pickers, individual default track speeds and pitch with `1× Reset`, opt-in `Sync Tempo`, `Drums`/`Bass`/`Other` element toggles, `Swap A ↔ B`, equal-power blend slider, and Camelot harmonic matches from your library) and the full **4-Stem Studio** (`Vocals`, `Drums`, `Bass`, `Other`) with BPM/key sync and FLAC/WAV export. Original tracks are never modified.
![Remix Studio — Quick Mashup](docs/screenshots/remix-studio.png)
![Remix Studio — 4-Stem Studio](docs/screenshots/remix-4stem.png)

### Sound Calibration
Analytical listening test with Studio (8-band, 3-step) and Quick (6-band, 2-step) modes, ITU-R BS.1770 K-weighted loudness matching, 5 target curves, L/R balance trim, 0–150% strength scaler, consistency score, and Equalizer APO `.txt` export.
![Sound Calibration — Blind A/B](docs/screenshots/calibration-test.png)
![Sound Calibration — Results](docs/screenshots/calibration.png)

### Settings & Optional Modules
Output backend and hardware DAC controls, optional module installer (`Vi-En/Harmonious`), and stem cache limits.
![Settings and Optional Modules](docs/screenshots/settings-modules.png)

## Features

- **Playback, Auto-Mix, and output**: Gapless decoding via FFmpeg (FLAC, WAV, ALAC, AIFF, MP3, OGG, Opus with `R128_*_GAIN` Q7.8 parsing, DSF/DFF, and more), equal-power overlapping crossfade, **Playlist Stem Auto-Mix** (4 styles: `Vocal→Inst`, `Bass Swap`, `Smooth Blend`, `Beat Fade`; fast tail/head segment separation when the Remix module is installed, with a pure-DSP 250 Hz Linkwitz-Riley bass-swap fallback and automatic Bit-Perfect bypass), bit-perfect ALSA (`hw:`) with D-Bus `org.freedesktop.ReserveDevice1` card reservation and PipeWire outputs, channel matrix upmix/ITU-R BS.775-3 downmix, `msbits`-aware dithering, and DSD/DoP guards to prevent sending raw DoP noise through software mixers.
- **USB DAC support**: 34 curated USB DAC profiles (including Fosi Audio DS1 / ES9038Q2M), hardware ALSA mixer volume control with double-attenuation guard, live Signal Path Inspector (DAC chip, mixer dB, latency, XRUNs), per-output-device auto-switching DSP presets, and hot-plug detection.
- **64-bit DSP rack & pro scopes**: Up to 60-band parametric EQ and 10-band graphic EQ with click-free ~8 ms coefficient slew, 64-step undo/redo/reset, L/R APO channel import/export, 65+ searchable AutoEQ headphone/IEM presets, FIR convolution with full-IR normalization, crossfeed, Ambiophonics, per-channel delay, `O(1)` sliding-window limiter/compressor, sample-rate-scaled AGC, SoXR resampling, DSD modulator, and RubberBand time/pitch shifting. The 5-mode Studio Inspector includes `SPEC` (`+3dB` RTA tilt toggle), triggered `SCOPE`, 300 ms smoothed `PHASE`, live EBU R128 `LUFS` / `LRA` / `dBTP`, and a scrolling thermal waterfall `GRAM`.
- **Sound calibration**: Studio Analytical (8-band, 3-step staircase) and Quick (6-band, 2-step) blind A/B/Neutral tests using exact ITU-R BS.1770 K-weighted loudness matching, 5 target curves (`Flat`, `Harman Over-Ear 2018`, `Harman In-Ear 2019`, `Diffuse Field`, `Warm Broadcast`), searchable AutoEQ baseline with double-Harman guard, 24-bit/48 kHz offline reference signals (music loop and `-18 dBFS` pink noise), L/R center balance trim, 0–150% calibration strength scaler, per-band breakdown table, consistency score, and Equalizer APO `.txt` export.
- **Library, drag-and-drop, and desktop integration**: SQLite library index with debounced `QFileSystemWatcher` auto-refresh (`F5` / `Ctrl+R`), unlimited SQLite queue persistence, quick filters (`All` / `Lossless` / `Hi-Res` / `DSD` / `Favorites`), drag-and-drop to Queue, Playlists (drop, reorder, remove), and Remix lanes, CUE sheets, synced `.lrc` lyrics, EBU R128 loudness and dynamic range scanning, file deletion, single and batch tag editing, optional online lookup (LRCLIB, Cover Art Archive, iTunes, MusicBrainz), keyboard `:focus` rings and `Ctrl+1..Ctrl+9` view shortcuts, Compact Mini-Player (`Ctrl+M`), optional system tray (`Close to system tray`), MPRIS2 (`mpris:artUrl`, `LoopStatus`, `Shuffle`, `Volume`, `Seeked`, `Raise`), and headless CLI flags (`--version`, `--help`, `--list-devices`, `--install-desktop`).
- **Optional modules (`Settings -> Optional Modules & Stem Cache`)**:
  - **Soulseek** (`harmonious-module-soulseek.tar.gz`, GPL-3.0-or-later): Separate download from GitHub Releases (uses headless `pynicotine`) providing search with 180 ms debounce and `Free Slots` filter, download/upload queues with `ETA`, `"Download Entire Folder"`, shared folders, wishlists, and user browsing inside the app.
  - **Remix Studio** (`harmonious-module-remix.tar.gz`, MIT): Separate turnkey CPU ONNX Runtime + MIT `HTDemucs` (`htdemucs_fp16weights.onnx`, ~145 MB compressed download) from GitHub Releases, plus `--cuda`, `--bundle-cuda-runtime` (self-contained local CUDA 12 / cuDNN 9 runtime wheels), and `--fp32` flags in `packaging/build-module-remix.sh` for building local GPU/FP32 packages. Includes **Quick Mashup** (`Vocals × Instrumental` with separate per-deck search bars, album art thumbnails, individual default speed/pitch + `1× Reset`, opt-in `Sync Tempo`, `Drums`/`Bass`/`Other` toggles, `Swap A ↔ B`, equal-power blend, and Camelot harmonic library suggestions) alongside the non-destructive 4-lane studio, sub-BPM and downbeat (`firstBeatSec`) auto-sync, lock-free live lane controls, per-lane peak meters, and optional **Discrete GPU (CUDA / ROCm)** fallback with explicit EP readiness diagnostics.

## Linux and Distro Support

Prebuilt x86_64 releases work on modern Linux distributions with X11 or Wayland and PipeWire or ALSA.

### Running prebuilt releases

1. **AppImage** (`Harmonious-x86_64.AppImage`):
   ```bash
   chmod +x Harmonious-x86_64.AppImage
   ./Harmonious-x86_64.AppImage
   ```
   On distros without FUSE 2 installed by default (such as Ubuntu 24.04+, recent Fedora, or minimal Arch), either install FUSE 2 or run without it:
   ```bash
   ./Harmonious-x86_64.AppImage --appimage-extract-and-run
   ```

2. **Portable tarball** (`Harmonious-x86_64.tar.gz`, no FUSE required):
   ```bash
   tar -xzf Harmonious-x86_64.tar.gz
   ./Harmonious-x86_64/run-harmonious.sh
   ```

3. **Optional Soulseek module**:
   Either click **Check Releases** and **Install** under `Settings -> Optional Modules & Stem Cache`, or download `harmonious-module-soulseek.tar.gz` from the Releases page and side-load it with **Install .tar.gz**. Modules install to `~/.local/share/harmonious/modules/`.

### Building from source

Install development dependencies for your distribution:

**Arch Linux / Manjaro / EndeavourOS**
```bash
sudo pacman -S --needed base-devel qt6-base qt6-svg ffmpeg libsoxr fftw \
    libebur128 rubberband libsamplerate alsa-lib pipewire taglib sqlite
```

**Debian / Ubuntu / Linux Mint / Pop!_OS**
```bash
sudo apt install build-essential pkg-config qt6-base-dev qt6-svg-dev \
    libavformat-dev libavcodec-dev libavutil-dev libswresample-dev \
    libsoxr-dev libfftw3-dev libebur128-dev librubberband-dev \
    libsamplerate0-dev libasound2-dev libpipewire-0.3-dev libtag1-dev libsqlite3-dev
```
*(On Debian 13+ / Ubuntu 25.04+, use `libtag-dev` if `libtag1-dev` has been replaced.)*

**Fedora**
```bash
sudo dnf install @development-tools pkgconf-pkg-config qt6-qtbase-devel qt6-qtsvg-devel \
    ffmpeg-free-devel soxr-devel fftw-devel libebur128-devel rubberband-devel \
    libsamplerate-devel alsa-lib-devel pipewire-devel taglib-devel sqlite-devel
```
*(Enable RPM Fusion if you want the full `ffmpeg-devel` package.)*

**openSUSE Tumbleweed / Leap**
```bash
sudo zypper install gcc-c++ make pkg-config qt6-base-devel qt6-svg-devel \
    libavformat-devel libavcodec-devel libavutil-devel libswresample-devel \
    soxr-devel fftw3-devel libebur128-devel rubberband-devel \
    libsamplerate-devel alsa-devel pipewire-devel libtag-devel sqlite3-devel
```

Then build, test, install (optional FHS target), or run:

```bash
make
make test
# Optional system/prefix install:
make install PREFIX=/usr/local
# Or run directly:
./app/harmonious
```

`GNUmakefile` auto-detects `qmake6`, `qmake-qt6`, `/usr/lib/qt6/bin/qmake`, and `/usr/lib64/qt6/bin/qmake`. You can also pass `QMAKE=/path/to/qmake6` explicitly.

### Packaging

```bash
# Core MIT-clean AppImage and portable tarball
./packaging/build-appimage.sh
./packaging/build-tarball.sh

# Optional modules and release manifest (SHA-256 checksums)
./packaging/build-module-soulseek.sh
./packaging/build-module-remix.sh --fetch           # Universal CPU (~145 MB, MIT)
# Or build a local CUDA GPU / FP32 package:
./packaging/build-module-remix.sh --fetch --cuda
./packaging/build-modules-manifest.sh Vi-En/Harmonious latest
```

Note: `build-appimage.sh` expects `appimagetool-x86_64.AppImage` in `packaging/tools/` (not checked into git).

## License

The core Harmonious repository and core release binaries are licensed under the [MIT License](LICENSE) (`Copyright (c) 2026 Roneil C. Babaran`).

The optional Soulseek module (`harmonious-module-soulseek.tar.gz`) bundles headless `pynicotine` from Nicotine+ and is distributed separately under `GPL-3.0-or-later`.

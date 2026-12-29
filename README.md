# Harmonious

Harmonious is an offline-first Linux desktop music player written in C++20/C11 and Qt6. It plays local files through a 64-bit floating-point DSP pipeline with ALSA and PipeWire outputs, and supports optional modules for Soulseek and 4-stem remixing.

The core player is MIT-licensed and does not bundle any P2P code or ML model weights. Optional modules are distributed separately and installed from Settings.

## Screenshots

### Player (Obsidian Dark & Braun Ceramic)
![Player — Obsidian Dark](docs/screenshots/player-dark.png)
![Player — Braun Ceramic](docs/screenshots/player-light.png)

### DSP Rack
60-band parametric EQ, 10-band graphic EQ, undo/redo history, AutoEQ import, and bit-perfect bypass.
![DSP Rack](docs/screenshots/dsp-rack.png)

### Remix Studio
Non-destructive 4-stem mixer (`Vocals`, `Drums`, `Bass`, `Other`) with BPM/key sync and FLAC/WAV export. Original tracks are never modified.
![Remix Studio](docs/screenshots/remix-studio.png)

### Sound Calibration
Analytical listening test with Studio (8-band, 3-step) and Quick (6-band, 2-step) modes, ITU-R BS.1770 K-weighted loudness matching, 5 target curves, L/R balance trim, 0–150% strength scaler, consistency score, and Equalizer APO `.txt` export.
![Sound Calibration — Blind A/B](docs/screenshots/calibration-test.png)
![Sound Calibration — Results](docs/screenshots/calibration.png)

### Settings & Optional Modules
Output backend and hardware DAC controls, optional module installer (`Vi-En/Harmonious`), and stem cache limits.
![Settings and Optional Modules](docs/screenshots/settings-modules.png)

## Features

- **Playback and output**: Gapless decoding via FFmpeg (FLAC, WAV, ALAC, AIFF, MP3, OGG, Opus, DSF/DFF, and more), bit-perfect ALSA (`hw:`) and PipeWire outputs, and DSD/DoP guards to prevent sending raw DoP noise through software mixers.
- **USB DAC support**: Hardware profile registry (including Fosi Audio DS1 / ES9038Q2M), hardware ALSA mixer volume control when in bit-perfect mode, and hot-plug detection.
- **64-bit DSP rack**: Up to 60-band parametric EQ and 10-band graphic EQ with 64-step undo/redo/reset, AutoEQ import and Equalizer APO export, FIR convolution, crossfeed, Ambiophonics, per-channel delay, compressor/limiter, SoXR resampling, DSD modulator, and RubberBand time/pitch shifting.
- **Sound calibration**: Studio Analytical (8-band, 3-step staircase) and Quick (6-band, 2-step) blind A/B/Neutral tests using exact ITU-R BS.1770 K-weighted loudness matching, 5 target curves (`Flat`, `Harman Over-Ear 2018`, `Harman In-Ear 2019`, `Diffuse Field`, `Warm Broadcast`), AutoEQ baseline selection, 24-bit/48 kHz offline reference signals (music loop and `-18 dBFS` pink noise), L/R center balance trim, 0–150% calibration strength scaler, per-band breakdown table, consistency score, and Equalizer APO `.txt` export.
- **Library and metadata**: SQLite library index with incremental refresh (`F5` / `Ctrl+R`), CUE sheets, synced `.lrc` lyrics, EBU R128 loudness and dynamic range scanning, file deletion, tag editing, and optional online lookup for lyrics, artwork, and metadata (LRCLIB, Cover Art Archive, iTunes, MusicBrainz).
- **Optional modules (`Settings -> Optional Modules & Stem Cache`)**:
  - **Soulseek** (`harmonious-module-soulseek.tar.gz`, GPL-3.0-or-later): Separate download from GitHub Releases (uses headless `pynicotine`) providing search, downloads/uploads, shared folders, wishlists, and user browsing inside the app.
  - **Remix Studio** (`harmonious-module-remix.tar.gz`, MIT): Supports non-destructive mixing of local files or already-cached stems out of the box, with `Fill 4 Lanes`, `Separate All`, and `Cancel` controls. Running stem separation (`htdemucs` / `htdemucs_6s` via `dlopen`'d ONNX Runtime) uses Demucs input normalization, reflection-padded power-triangular overlap-add, optional multi-shift averaging (`1×` / `2×` / `3×`), warm session caching, atomic FLAC cache writes, 6-stem fold-down, dual-input STFT support, and an optional **Discrete GPU (CUDA / ROCm)** toggle that falls back cleanly to CPU when GPU providers are absent. The ONNX bundle is not attached to GitHub Releases yet—you can build it with `packaging/build-module-remix.sh` once you supply `libonnxruntime.so` and `htdemucs.onnx`.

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

Then build, test, and run:

```bash
make
make test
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
./packaging/build-module-remix.sh /path/to/libonnxruntime.so /path/to/htdemucs.onnx
./packaging/build-modules-manifest.sh Vi-En/Harmonious latest
```

Note: `build-appimage.sh` expects `appimagetool-x86_64.AppImage` in `packaging/tools/` (not checked into git).

## License

The core Harmonious repository and core release binaries are licensed under the [MIT License](LICENSE) (`Copyright (c) 2026 Roneil C. Babaran`).

The optional Soulseek module (`harmonious-module-soulseek.tar.gz`) bundles headless `pynicotine` from Nicotine+ and is distributed separately under `GPL-3.0-or-later`.

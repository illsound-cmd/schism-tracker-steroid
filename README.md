# Schism Tracker Steroid

![Schism Tracker Steroid — F3 DSP Rack Breakdown](docs/schism_tracker_steroid_breakdown.jpeg)

> **Windows x64 Portable Build:** [Download `Schism_Tracker_Steroid_Win64.zip`](https://github.com/illsound-cmd/schism-tracker-steroid/raw/win64-release/Schism_Tracker_Steroid_Win64.zip) (ready-to-run `schism_tracker_steroid.exe`, `SDL2.dll`, and `demos/steroid_demo.it`).

A fork of [Schism Tracker](https://schismtracker.org/) featuring a hardware-inspired, per-sample **DSP Effects & Pitch/Time Rack** right inside the **Sample List (`F3`)** screen—combining a 3-band **EQ**, a Variable-Mu **DB** compressor, non-destructive **Rubber Band R3** **Pitch Shift**, **Old Functions**, and stereo **Echo & Reverb**—while keeping 100% of Impulse Tracker / Schism Tracker's classic keyboard workflow and `.it` module compatibility intact.

## Features

### Lower-Right DSP Rack (`F3` Sample List)
Every sample slot (`01`–`99`) has its own independent, non-destructive real-time DSP chain (`EQ -> DB -> Echo -> Reverb`) plus offline-rendered **Pitch Shift** (`Rubber Band R3` Finer engine):

- **EQ** (3-band biquad tone shaper):
  - `LOW` (120 Hz shelf, `±12 dB`), `MID` (1 kHz peaking, `±12 dB`), `HI` (6.5 kHz shelf, `±12 dB`).
- **DB** (MJUC jr.-style Variable-Mu tube compressor):
  - `COMP` (`0%`–`100%` progressive soft-knee compression with subtle 2nd-harmonic triode warmth).
  - `F/M/S` (3-position time-constant switch: `FAST` / `AUTO` dual-stage / `SLOW`).
  - `MAKE` (`-12` to `+24 dB` output makeup gain).
- **Pitch Shift** (relocated non-destructive **Rubber Band R3** processor):
  - `DURATION` `FROM` (read-only original duration) and `TO` (`0.02s`–`60.0s` target stretch duration).
  - `PITCH CHANGE` `CENTS` (`-100`..`+100`) and `SEMITONES` (`-24`..`+24`).
  - `KEEP FORMANT` (`RubberBandOptionFormantPreserved` vs `OptionFormantShifted`) and `WRAP` (seamless loop wraparound with 16-frame guard continuity).
  - Async background worker thread with job coalescing, LRU cache, and 2.5 ms cosine anti-click fades; synchronous rendering during `--diskwrite` / WAV export.
- **Old Functions** (classic sample parameters in a compact analog-style panel):
  - `DV` (Default Volume), `GV` (Global Volume), `DP` (Default Panning — click the `DP:` label to toggle panning On/Off).
  - `VW` (Vibrato Waveform buttons: Sine `~`, Ramp `/\`, Square `|_|`, Random `Rnd`).
  - `VS` (Vibrato Speed), `VD` (Vibrato Depth), `VR` (Vibrato Rate).
- **Echo & Reverb** (Valhalla-style stereo time/space processors):
  - **ECHO**: `MX` (Mix), `DEL` (`10`–`1500 ms`), `FBK` (`0%`–`95%`), `SPR` (stereo spread/ping-pong), `DRV` (saturation drive), `MOD` (LFO delay modulation), `DIF` (allpass diffusion), `EQ` (feedback tilt filter), plus multi-tap rhythm buttons **`A`** (`1.00×`), **`B`** (`0.75×`), **`C`** (`0.50×`), **`D`** (`0.25×`).
  - **REV**: 8-line Hadamard FDN stereo reverb with `MX` (Mix), `PRD` (`0`–`200 ms` predelay), `DEC` (`0.2`–`12.0s` RT60 decay), `DMP` (HF damping), `SHP` (room size/shape), `DIF` (4-stage input allpass diffusion), `MOD` (quadrature LFO tank modulation), `EQ` (post tilt filter).

### Controls & Interaction
- **Rotary Knobs & Sliders**:
  - **Vertical drag** (knobs) or **horizontal drag** (sliders) to adjust values with live floating tooltips and status bar readouts.
  - Hold **`Shift`** while dragging or scrolling for **4× fine precision**.
  - **Mouse wheel** steps any hovered knob, slider, or Pitch Shift numeric box.
  - **Double-click** or **right-click** any knob, slider, or Pitch Shift box to reset it to its neutral default.
- **Inline Numeric Typing**: Click `TO`, `CENTS`, or `SEMITONES` in `Pitch Shift` to type an exact value (`Return` to commit, `Esc` to cancel).
- **Manual & Auto Bypass**:
  - Click any module label (**`EQ`**, **`DB`**, **`Pitch Shift`**, **`ECHO`**, **`REV`**) to toggle manual bypass (dimmed/recessed state).
  - Neutral modules automatically bypass bit-exactly with zero CPU overhead, and Echo/Reverb tails automatically sleep after decaying (while draining cleanly during offline WAV/AIFF/FLAC export).
- **Classic Schism Keys Preserved**: `F1`–`F12`, `F5`–`F8` transport, `PgUp`/`PgDn`, `Z`/`Q`/`Space` sample preview, and all tracker editing shortcuts work normally without interception.

### `.it` `STFX` Persistence
- Per-sample Steroid settings are stored in a backward-compatible trailing **`STFX`** / **`XFTS`** chunk appended to standard `.it` files **only** when at least one sample has non-default Steroid FX settings (modules with default settings remain 100% vanilla `.it`).
- Standard trackers safely ignore the trailing chunk, and corrupt or partial trailing data is safely ignored on load.

## Quick Start

### Windows Portable Package
Extract `Schism_Tracker_Steroid_Win64.zip` and double-click **`Start_Demo.bat`** (or run `schism_tracker_steroid.exe demos\steroid_demo.it`).

### Linux / macOS / Source Build
```bash
./schismtracker demos/steroid_demo.it
```

1. Press **`F5`** to play the demo (or **`F8`** to stop).
2. Press **`F3`** to open the Sample List and inspect the 4 demo samples:
   - **`01 Warm Rhodes Pad.WAV`**: `EQ` sculpt, `DB` (`COMP 45%`, `F/M/S AUTO`, `MAKE +3dB`), `Pitch Shift` (`-3` st, `KEEP FORMANT`), `ECHO` (`MX 28%`, `DEL 280ms`, `FBK 42%`, `TAP A+B`), and `REV` (`MX 32%`, `DEC 3.2s`).
   - **`02 Punchy Bass.WAV`**: `EQ` + fast `DB` punch.
   - **`03 Crisp Snare.WAV`**: Stereo `REV` ambience.
   - **`04 Sub Kick.WAV`**: Neutral / auto-bypassed reference.
3. To regenerate the included demo module (`demos/steroid_demo.it`):
   ```bash
   python3 demos/generate_demo.py
   ```

## Building

### Linux (Ubuntu / Debian)
```bash
sudo apt-get update
sudo apt-get install -y build-essential autoconf automake autoconf-archive \
  libtool pkg-config perl libsdl2-dev librubberband-dev libutf8proc-dev \
  libasound2-dev libflac-dev

autoreconf -i
./configure --enable-tests
make -j$(nproc)
./schismtrackertest
```

### macOS (Homebrew)
```bash
brew install autoconf automake libtool pkg-config perl sdl2 rubberband utf8proc flac

autoreconf -i
./configure --enable-tests
make -j$(nproc)
./schismtrackertest
```

### Windows

#### Option A: MSYS2 / MinGW-w64
Launch the **MSYS2 MINGW64** shell (`msys2_shell.cmd -mingw64`):

```bash
pacman -Syu
pacman -S mingw-w64-x86_64-toolchain libtool autoconf automake make perl \
  mingw-w64-x86_64-pkgconf mingw-w64-x86_64-SDL2 \
  mingw-w64-x86_64-rubberband mingw-w64-x86_64-libutf8proc \
  mingw-w64-x86_64-flac

autoreconf -i
mkdir -p build && cd build
../configure --enable-tests
make -j$(nproc)
./schismtrackertest.exe
```

#### Option B: Linux Cross-Compile to Win64 (`x86_64-w64-mingw32`)
With `x86_64-w64-mingw32` sysroot dependencies (`SDL2`, `librubberband.a`, `libutf8proc.a`) in `/path/to/win64-deps`:

```bash
PKG_CONFIG_LIBDIR=/path/to/win64-deps/lib/pkgconfig \
PKG_CONFIG_PATH="" \
LDFLAGS="-static-libgcc -static-libstdc++" \
../configure --host=x86_64-w64-mingw32 --enable-tests \
  --without-flac --without-jack --without-gstreamer --without-avformat \
  --without-zlib --without-bzip2 --without-lzma --without-zstd
make -j$(nproc)
```

## License

Schism Tracker is licensed under the GNU General Public License v2.0 or later. See [COPYING](COPYING) for details.

# EuroFriend Lem

EuroFriend Lem is a VST3 singing instrument that sings typed lyrics on MIDI
notes: one note per syllable, the current word is highlighted, and editing is
locked while the transport is playing. The `voxcore` engine is written in C++17:
text goes through G2P (CMUdict), syllables are mapped to notes, units are
selected from the Lem the Shapeshifter (Phascogale) singing corpus and rendered
with the WORLD vocoder. The plug-in is built on the VST3 SDK and VSTGUI, is a
single stereo-output instrument (mono vocal in both channels) and has no
external runtime dependencies.

<table>
  <tr>
    <td align="center"><img src="assets/readme/text_playback.gif" alt="Text tab during playback"></td>
    <td align="center"><img src="assets/readme/synth_tab.png" alt="Synth tab"></td>
    <td align="center"><img src="assets/readme/presets_load.png" alt="Load dialog with presets"></td>
  </tr>
</table>

- **Left:** text tab during playback — current word highlighted, editing locked.
- **Middle:** synth tab — voice knobs and switches.
- **Right:** load dialog — factory presets plus user presets (`airy`,
  `midnight` in the screenshot); user presets have `ren`/`del` buttons,
  factory presets are protected.

## Installation

Prebuilt packages are published in [Releases](https://github.com/nyannel/EuroFriendLem/releases):

- **Windows x64:** `EuroFriendLem-Setup-1.0.0-x64.exe` — installer with a
  choice of per-machine or per-user installation, or
  `EuroFriendLem-1.0.0-win64-portable.zip` for manual installation.
- **Linux x64:** `EuroFriendLem-1.0.0-linux-x64.zip` — unpack and copy
  `EuroFriendLem.vst3` to `~/.vst3/` (or `/usr/lib/vst3/`).
- Every zip contains `README.txt` with install paths, cache and user preset
  locations.

After installing, rescan plug-ins in your VST3 host / DAW. For a manual
Windows install, put the `EuroFriendLem.vst3` folder into
`C:\Program Files\Common Files\VST3\` (all users) or
`%LOCALAPPDATA%\Programs\Common\VST3\` (current user).

## Building from source

Core requirements: CMake ≥ 3.16 and a C++17 compiler. The tests do not need Lem
assets: they use a synthetic bank and `data/cmudict.dict`.

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

### VST3 plug-in

```bash
git clone --recursive https://github.com/nyannel/EuroFriendLem.git
cd EuroFriendLem
cmake -S plugin -B build_vst3 -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build_vst3 --target EuroFriendLem -j
```

Requirements: CMake ≥ 3.25, C++17, X11/XCB and VSTGUI dependencies (freetype,
cairo, xcb-util, xcb-cursor, xcb-keysyms, xcb-xkb, xkbcommon). On Linux, when
`gtkmm-3.0`/`atkmm-1.6` development files are missing, configuration supplies
stub pkg-config files for the unused standalone target. The target produces
`build_vst3/VST3/Release/EuroFriendLem.vst3` and runs the VST3 SDK validator
(47/47).

### Lem assets

On the first configure, `plugin/cmake/FetchLemAssets.cmake` downloads
`lem-phascogale-assets-1.0.0.zip` from GitHub Releases, verifies its SHA-256
and extracts it to `~/.cache/eurofriend/lem` (or
`$XDG_CACHE_HOME/eurofriend/lem`). Later builds reuse the cache. The archive
contains `units_phascogale.vxb`, `phascogale_wavs/`, `LICENSE` and `README.md`.

CMake options:

| Variable | Purpose |
|---|---|
| `EUROFRIEND_ASSETS_DIR=/path/to/lem` | local folder with the bank and WAV takes |
| `VOXCORE_ASSETS=/path/to/assets` (env) | same, if it contains `lem/` |
| `EUROFRIEND_ASSETS_CACHE_DIR` | where to extract the downloaded archive |
| `EUROFRIEND_ASSETS_URL` | archive mirror (for example `file:///...zip`) |
| `EUROFRIEND_ASSETS_SHA256` | override the pinned SHA-256 |
| `EUROFRIEND_RELEASE_REPOSITORY` | `owner/repo` used for the default URL |
| `EUROFRIEND_BUNDLE_TAKES=OFF` | do not copy WAV takes into the bundle (small dev build) |

## Release builds

```bash
# Linux: self-contained bundle + zip with README.txt
packaging/linux/build_linux.sh

# Windows x64: NSIS installer (requires mingw-w64, nsis, wine)
packaging/windows/build_windows.sh
PORTABLE_ZIP=1 packaging/windows/build_windows.sh   # also build a portable zip

# Lem assets archive for FetchLemAssets.cmake
packaging/release/make_assets_zip.sh
```

Outputs go to `dist/` by default (not committed). Release `v1.0.0` contains:

| File | Purpose |
|---|---|
| `EuroFriendLem-Setup-1.0.0-x64.exe` | Windows x64 installer |
| `EuroFriendLem-1.0.0-win64-portable.zip` | Windows x64 manual install |
| `EuroFriendLem-1.0.0-linux-x64.zip` | Linux x64 manual install |
| `lem-phascogale-assets-1.0.0.zip` | runtime assets for builds (`FetchLemAssets.cmake`) |
| `SHA256SUMS.txt` | checksums of the release assets |

## How it works

- **Text to phonemes.** English G2P: CMUdict (~125k words), a built-in fallback
  lexicon and rule-based fallback, plus singing-friendly overrides (`every` is
  two syllables, `us` is `AH S`).
- **Syllables to notes.** One syllable per MIDI note; excess syllables wrap to
  the first note. For Lem targets the vowel is anchored to the note start,
  onset consonants lead in (up to 65 ms), and `vocal hit` shifts the whole
  phrase.
- **Unit selection.** Viterbi over the binary VXB1 unit bank: target and join
  costs, reference rails (register, vibrato, micro-intonation, phrasing),
  accent, and a cache bonus for already analysed takes. Consonants are balanced
  against the vowel of their own syllable: codas around −5 dB, onsets and
  voiced stops around −10.5 dB.
- **Rendering.** WORLD (DIO/StoneMask → CheapTrick → D4C → Synthesis) with pitch
  retargeting to the MIDI note; disk cache of take analysis
  (`~/.cache/eurofriend/takes`, one `.vxa` per take) and an in-memory LRU cache.
- **Live engine.** `LemLiveEngine` accepts `noteOn`/`noteOff`; a background
  worker selects and renders syllables with a 0.30 s look-ahead. Long notes
  continue as a wavetable sustain with vibrato. Prewarm starts with the engine;
  a cold first run can delay the first note by roughly 0.2–1 s.
- **Plug-in.** One VST3 component: `text`/`synth` tabs, preset bar (`default`,
  `accented`, `tight`, `wide` plus user presets), `load`/`save`/`?`, per-tab
  undo/redo and 10 automatable parameters. In the `load` dialog user presets can
  be renamed (`ren`) and deleted (`del`); factory presets are protected. During
  playback only tabs, `Save` and `Help` stay interactive.
- **CLI tools.** `vox_render` (legacy parametric v0.3 synth) and `lem_render`
  (offline Lem engine renderer).

Limitations: English text only, monophonic, fixed 0.30 s latency; hosts differ
in how they send transport events; the first cold run is slower than a warm one.

## Repository layout

```text
include/voxcore/        core headers (G2P, compiler, Lem, live, cache, transport)
src/                    core implementation
tests/                  6 ctest suites (compiler, synth, longform, Lem, engine, transport)
tools/                  vox_render.cpp, lem_render.cpp
data/                   cmudict.dict + CMUDICT_LICENSE.txt
plugin/
  source/               EuroFriend Lem VST3 plug-in and VSTGUI editor
  presets/              4 factory .efp presets
  cmake/                BundleAssets.cmake, FetchLemAssets.cmake, MinGW toolchain
packaging/
  linux/build_linux.sh  Linux VST3 zip build
  windows/              NSIS installer and MinGW cross-build
  release/              README.txt for zips and release packing
assets/readme/          3 images used by this README
third_party/
  world/                WORLD vocoder (modified BSD) + LICENSE.txt
  vst3sdk/              Steinberg VST 3 SDK submodule (MIT)
```

## Licenses

- **Code** — MIT, © 2026 nyannel; full text in [`LICENSE`](LICENSE).
- **Lem assets** — recordings and annotations of the Lem the Shapeshifter
  Singing Corpus belong to **wik_wav** and are licensed under **CC BY 4.0**;
  the character and voicebank are governed by the **Lem Voicebank Terms of
  Use**. Commercial use is allowed, NFTs/cryptocurrency are not; published
  works using the voice should credit the voicebank name, and the Voicebank
  Terms apply to representations of Lem. The full corpus `LICENSE` and
  `README.md` are shipped in `EuroFriendLem.vst3/Contents/Resources/assets/`
  and in the assets archive.
- **CMUdict** — BSD-style (Carnegie Mellon University),
  [`data/CMUDICT_LICENSE.txt`](data/CMUDICT_LICENSE.txt).
- **WORLD** — modified BSD (M. Morise),
  [`third_party/world/LICENSE.txt`](third_party/world/LICENSE.txt).
- **VST 3 SDK** — MIT (Steinberg Media Technologies GmbH), see
  `third_party/vst3sdk/LICENSE.txt`; "VST" is a trademark of Steinberg.

Full attribution and restrictions are in
[`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).

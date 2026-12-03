# Four Heads for SP-1

Four tracks share one workspace. Each track plays one sample through four independent heads, followed by four effect slots in order. On a fresh patch only head 1 is enabled. It plays the entire sample forward at its original speed. All FX slots start empty. The first version is a sample player with drive-based import.

## First play

1. On an SP-1 with an existing Tape Looper v4 takes library, hold Function until it powers on, then release. Four Heads reads the samples in Song 1. Each track uses the library's selected take on first boot, falling back to its first archived take.
2. Press **Play**. In the mix view the four sliders set track levels. Tap a track button to mute or unmute it. The physical volume buttons control the master level, which starts at the upstream setting of 10 out of 15.
3. **Double-tap a track** to open its heads. The side LED identifies the track. Head 1 is selected. Tap one of the four track buttons to select a head. Hold a button for about half a second to enable or disable that head. The selected button pulses.
4. Move a slider through its saved value to pick it up. Left to right, the sliders set **start**, **length**, **speed** and **texture**. Length uses the part of the sample after the start point. Speed runs from reverse double speed at the bottom, through stop at one quarter and normal forward speed at the middle, to forward double speed at the top. Texture increases loop overlap and scatters each new pass within the available sample.
5. Move the **rocker** up or down to load the next or previous sample on that track. Selection wraps in both directions. The other three tracks keep playing. The four heads and FX settings stay with the track.
6. **Hold Function and tap a track** to open its first FX slot. Tap buttons 1–4 to choose slots. The rocker also changes samples here. Tap **Function** to return to the mix. **Play** spins all heads up to their own speeds or lets them coast down to silence. Press it again during braking to pick up speed from the current position. After a full stop, the next press starts each head at its loop boundary.

Stop playback to save. The player saves after about 1.5 seconds without edits while stopped. A deliberate power-off also saves the current patch. Two controller-flash pages hold the settings and selected sample IDs across power cycles. Installing a firmware image over these pages resets the patch. The runtime opens the music catalog read-only.

## Companion and samples

Open `/four-heads/` from this branch's web server. On desktop Chrome, choose **Connect USB** and select the SP-1. On Pixel Chrome, use an HTTPS copy of the companion, tap **Connect Bluetooth**, and select the advertising SP-1. The sampler starts the companion radio role at boot on devices with the compatible upstream radio firmware.

Select a track, then choose an effect for each slot. Assignments take effect during playback. The four hardware sliders control the selected slot in the order shown in the companion.

- **Filter** — cutoff, resonance, drive, mix.
- **Echo** — delay time (up to about 305 ms), feedback, damping, mix.
- **Reverb** — size, decay, damping, mix.
- **Wobble** — wow rate, wow depth, flutter rate, flutter depth.

For audio import, connect USB, stop playback and hold **T2 + T3 for three seconds**. Once **SP1 MUSIC** mounts, open **Sample library** in desktop Chrome or Edge and choose that drive. Open a track and add one or more samples. Use **Eject…** to release the browser's file handles, eject the volume in the OS, and leave USB connected while the SP-1 completes its import. The four lists correspond to `SONGS/SONG01/TRACK1..4/TAKES` on the drive. Other songs remain on the device.

The companion's playback diagnostics report the longest render time including sample reads and the number of missed buffers. A block lasts 5,333 µs. Physical audio, real-time headroom with 16 active heads, and Bluetooth pairing still need an SP-1 listening test. Host tests use simulated media and transports.

## Build and verify

Use the Zephyr, HAL, SDK and patch versions from [the upstream build guide](../BUILDING.md). Set `src` to this checkout and `build_root` to an output directory. The sampler target selects its radio UART overlay and partition limits automatically.

```sh
cmake -GNinja -S "$src/tools/capacity422/runtime" -B "$build_root/four-heads" \
  -DBOARD=stem_player -DBOARD_ROOT="$src" -DSP1_FOUR_HEAD=ON
cmake --build "$build_root/four-heads"
python3 "$src/tools/package-four-heads.py" \
  --runtime "$build_root/four-heads/zephyr/zephyr.elf" \
  --toolchain-prefix "$ZEPHYR_SDK_INSTALL_DIR/arm-zephyr-eabi/bin/arm-zephyr-eabi-" \
  --output "$build_root/SP1-FOUR-HEADS.bin"
```

The packager requires pyelftools and an unused output filename. It verifies the SHA-256 of the checked-in preserving v4 image, replaces the musical runtime and its dispatcher, and checks all protected regions byte-for-byte. The target links in the 360 KiB below the settings pages. The original `sp1_looper.bin` at the repository root is the upstream looper.

From the repository root, run the portable renderer, panel and interrupted-save regressions and the upstream web tests with:

```sh
d=tools/capacity422/runtime/sampler
cc -std=c11 -O2 -Wall -Wextra -Werror tests/four-heads.c \
  "$d/sampler.c" "$d/panel.c" "$d/journal.c" -o /tmp/sp1-four-heads-tests
/tmp/sp1-four-heads-tests
node --test tests/*.mjs
python3 -m http.server 8080 --bind 127.0.0.1 --directory web
```

Open [the local companion](http://localhost:8080/four-heads/). Desktop localhost supports Web Serial. A phone needs its own reachable HTTPS origin for Web Bluetooth.

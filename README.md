# MIX Enhanced firmware

Vial-QMK firmware for the wired CUBE_STUDIO MIX with RP2040 controllers
and a Cirque trackpad on the right half.

## What changed

- Configure pointer speed, acceleration, smoothing, orientation, touch sensitivity,
  and typing protection at runtime.
- Set tap and click zones, double-tap drag, and ring or edge scrolling.
  Assign the supplied Vial keycodes for held precision and scroll modes.
- Optionally activate a Vial layer on trackpad movement or touch. Automatic
  Mouse Layer starts disabled.
- Settings synchronize across both halves and persist on the keyboard. The
  manufacturer’s default keymaps, all 16 Vial layers, encoder mappings, OLED
  behavior, USB IDs, Vial unlock combo, and tapping defaults are preserved.

Use standard Vial to edit the keymap and assign the supplied custom keycodes.
Changing the full set of trackpad settings requires a Vial build with MIX
Trackpad support. The firmware runs independently once configured.

## Firmware downloads

- [MIX](firmware/cube_studio_mix_vial.uf2) is the original CUBE_STUDIO firmware.
- [MIX Enhanced](firmware/cube_studio_mix_enhanced_vial.uf2) adds configurable
  trackpad behavior and Automatic Mouse Layer.

## Flashing

Use any of these methods to enter the bootloader:

- Double-tap the controller’s reset button.
- Hold the left half’s top-left `Esc` key while plugging in USB. This resets
  saved Vial settings on that half.
- Hold the layer 3 key (`Space` next to `Right Ctrl`) and press `Esc`.

Copy your chosen UF2 to the `RPI-RP2` drive. The half reboots after copying.
Flash both halves with the same file.

## Build from source

The keyboard source lives in [keyboards/cube_studio/mix](keyboards/cube_studio/mix).
The [Vial-QMK patch](firmware/vial-qmk.patch) adds the Cirque sample hook and
Automatic Mouse Layer changes to the pinned base. Build on Linux with Git
and Docker. From the root of this checkout, run:

```sh
mix_overlay="$PWD"
mix_build="$(mktemp -d)"
git -C "$mix_build" init -q
git -C "$mix_build" fetch --no-tags --depth=1 https://github.com/vial-kb/vial-qmk.git \
  dd43959ae5c08d8a28d38a1acf7b04e86b14a344
git -C "$mix_build" switch --detach FETCH_HEAD
git -C "$mix_build" submodule update --init --recursive --depth 1
mkdir -p "$mix_build/keyboards/cube_studio"
cp -R "$mix_overlay/keyboards/cube_studio/mix" "$mix_build/keyboards/cube_studio/"
git -C "$mix_build" apply "$mix_overlay/firmware/vial-qmk.patch"

mix_image=ghcr.io/qmk/qmk_cli@sha256:b7d7fa8fb4432b569931de5ad59098cb788f440ed61a62c5126746b71aee0f4a
docker run --rm --user "$(id -u):$(id -g)" -e HOME=/tmp -e SKIP_GIT=yes -e QMK_USERSPACE= \
  -v "$mix_build:/qmk_firmware" -w /qmk_firmware "$mix_image" \
  make cube_studio/mix:vial
printf '%s\n' "$mix_build/.build/cube_studio_mix_vial.uf2"
```

QMK outputs the Enhanced build as `cube_studio_mix_vial.uf2`. The prebuilt
Enhanced download is named `cube_studio_mix_enhanced_vial.uf2`. Vial-QMK
generates a build ID, so a fresh build can have a different checksum.

## Verification and credits

The firmware builds from the pinned source. Host tests exercise pointer
behavior, split synchronization, settings persistence, and the HID protocol.
Pointer movement and tap-to-click were confirmed on one physical MIX.
Full hardware validation is pending.

Based on the [CUBE_STUDIO MIX firmware](https://github.com/Felixm12138/qmk-vial-mix)
and [Vial-QMK](https://github.com/vial-kb/vial-qmk).
See the [license](firmware/COPYING) and the original source notices.

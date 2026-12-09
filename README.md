# Deadcast recomp SDK

The engine and port layer for Deadcast's recomp modules. A recomp module is a recompiled build of one Dreamcast
game for NextUI's handhelds, the TrimUI Brick and the Anbernic H700 ones: the game's SH-4 code translated to C++ at
build time from the builder's own disc, and played under Deadcast in place of its emulation. One build plays on both. A module is its own repository, with this one as a submodule (`sdk/`),
released as a tarball.

## What every module follows

1. **No in-game settings or menu changes.** The game's own menus stay as the original has them. Whatever a module
   lets the player choose is a setting declared in its manifest, shown in Options.
2. **A module, not a replacement.** Deadcast stays running and hosts the module as a child process. MENU, the menu, Options
   and the Recomp Store are Deadcast's. The module is the game: it draws, plays sound, and pauses, resumes and quits
   when told to, through the port layer (`src/framework/host_link.cpp`).
3. **No game data in git.** No disc images, nothing extracted from them and no translated code.
4. **The disc is checked.** The manifest lists every disc the module plays, by the SHA-1 its CHD's header records.
   Deadcast offers the module only for those discs, and the engine checks again before it runs.

## A module's repository

```
module.cfg          the manifest
store.json          what its page in the Recomp Store says
README.md           short: the game, Supported Formats, Features, Files, Building, Credits
game/<id>.toml      the game: its discs, its boot file, relocations, hooks, functions
game/CMakeLists.txt dreamcomp_add_port(<id> ...) with the module's own sources
src/                native code replacing the game's libraries, and the module's hooks
sdk/                this repository, a submodule
```

Ignore `build-brick/` and `game/extracted/`.

### module.cfg

```
id = mygame               unique; the folder it installs in
name = My Game
title = My Game           what the menu calls it
version = 1.0.0
exec = mygame             the executable, beside the manifest
needs = 1.2.0             the oldest Deadcast it runs under: the store offers it to no older one
platform = tg5040, h700   the handhelds it plays on, by NextUI's $PLATFORM; none: tg5040 (the Brick) only
disc = 0123abcd...        each disc it plays: the SHA-1 its CHD's header records (one line each)
setting = rumble | Vibration | 0=Off, 100=On | 100
                          each setting: key | name | value=label, ... | default
setting.tg5040 = ...      a setting on that handheld only, in place of a plain one with its key
control.h700 = ...        a control on that handheld only, in place of a plain one with its key (below)
```

The store offers a module only on the handhelds its `platform` names, and Deadcast plays it only there.

Deadcast shows them in Options, with Core on the module, keeps the values in the module's own `recomp-data/<id>/settings.cfg`, and hands every value to the module as it starts, as
`--set <key>=<value>`, a port layer setting (`dreamcomp::settings()`). The port layer applies `scale` and `rumble` (0-100)
itself, live; a module's own settings it applies itself, hearing of each change while the game runs through
`PortInfo::on_setting`. **Show FPS** is always the first row there, undeclared.

`scale` is the resolution drawn at: `1` (640x480) or `panel`, the largest 4:3 picture the screen holds. A module with no
Resolution row sets its own in `PortInfo::scale` (`dreamcomp::kScalePanel`, or `1`); with neither, it draws at 640x480.

A module that does something of its own with the handheld has the device through `dream::System`: `leds` and
`leds_release` light the LEDs (on every one, or on the back ones only), given back to NextUI while the host's menu is
up and when the run ends; `sample_frames` and `frame_sample` give it a small sample of each finished frame's pixels.
Where the device has neither, they are empty.

### Buttons

The port layer plays the game on this layout, with nothing declared:

| Control | Key | Default |
|---|---|---|
| D-pad | `dpad_up`, `dpad_down`, `dpad_left`, `dpad_right` | `UP`, `DOWN`, `LEFT`, `RIGHT` |
| A, B, X, Y | `a`, `b`, `x`, `y` | `A`, `B`, `X`, `Y` on the Brick; `B`, `A`, `Y`, `X` on an H700, by position (the Dreamcast's A the bottom button) |
| Start | `start` | `START` |
| L, R triggers | `ltrigger`, `rtrigger` | `L1,L2` and `R1,R2` |
| Stick | `stick_up`, `stick_down`, `stick_left`, `stick_right` | none; the handheld's own left stick, where it has one (the H700's), always drives it |

To let the player remap them, declare each control they may change in `module.cfg`, with its default:

```
control = a | A Button | A      key | name | the pad's inputs, comma separated, or NONE
```

Options then has a **Controls** page for the module, drawn by Deadcast, as the emulator's is: A waits for a press, X
clears, and a press taken leaves any other declared control that had it. The inputs are `A B X Y L1 R1 L2 R2 SELECT START
L3 R3 UP DOWN LEFT RIGHT`, by the labels on the device (the Brick's L3 and R3 are its `FN1` and `FN2`, either name taken). MENU is Deadcast's and cannot be bound, and Deadcast's menu keeps
its own buttons whatever the game's are. A control not declared stays on its default, and a module that declares none has
no page. The values reach the module like its settings, as `control.<key>`, and apply at once. They are the module's alone:
nothing comes from the emulator's Controls, and its defaults differ (there, the Dreamcast's A is the button labelled B).

### store.json

Every key is optional. The changelog is for the version in `module.cfg`, and `formats` lists the same discs:

```json
{
  "description": "The game in a line or two.",
  "formats": [{ "format": "CHD", "region": "Japan", "sha1": "9711a0d0..." }],
  "features": ["One line for each thing it adds."],
  "changelog": ["One line for each change in this version."],
  "repo": "https://github.com/..."
}
```

## The handhelds

| | TrimUI Brick (`tg5040`) | Anbernic H700 handhelds (`h700`) |
|---|---|---|
| Screen | 1024x768 | the handheld's own: 640x480 on most, 720x480 (RG34XX), 720x720 (RG CubeXX) |
| GPU | PowerVR GE8300, through the system's Vulkan loader | Mali-G31, through the Vulkan driver Deadcast ships (`DEADCAST_VULKAN_DRIVER`) |
| Pad | `TRIMUI Player1`, L2 and R2 analog | `ANBERNIC-keys`, L2 and R2 buttons |
| Vibration | strength 0-100 | on or off |
| LEDs | yes | none (`leds` is empty) |

A portrait screen (the RG28XX's) is not supported: the module ends with that error. The module opens Vulkan as it starts,
linking no Vulkan loader: the driver Deadcast names in `DEADCAST_VULKAN_DRIVER`, else the system's `libvulkan.so.1`. Its
frames go to the last pages fb0 holds, at most five, never NextUI's 0 and 1 (the Brick's 16-20, an H700's 2-5), and
Deadcast's menu over the game to the two before them.

## How Deadcast runs a module

Installed modules are in `<DEADCAST_HOME>/recomp/<id>/`. When a game's core is a module, Deadcast starts it as
`<exec> <disc>` and sleeps while it plays, so the emulator never starts. A module keeps its files (settings, memory
card, caches) in `<DEADCAST_HOME>/recomp-data/<id>/`, and nothing outside those two folders: deleting it removes both.

Any error of a module's ends its run: it cannot start, it crashes, it exits with anything but 0, or it does not answer
`pause`. Deadcast shows the error with one button, `A TRY EMULATOR CORE`. The game's core becomes the emulator and the
game starts again in it. The player can switch back in Options, and update or delete the module in the Recomp Store.

## Building a module

From the module's repository, with your own disc:

```
git submodule update --init --recursive
sdk/tools/toolchain/toolchain.sh
sdk/tools/toolchain/devlibs.sh <adb serial>
sdk/tools/build-module.sh /path/to/your/disc.chd
sdk/tools/pack-module.sh
```

`build-module.sh` makes `build-brick/<id>/`, what Deadcast installs. `pack-module.sh` makes the tarball for its
release. The toolchain needs `docker pull ghcr.io/loveretro/tg5040-toolchain:latest` first.

## Getting listed

1. Open a pull request adding your repository to Deadcast's `store/registry.txt`.
2. Publish a GitHub release with the tarball attached. Tag it with the version in `module.cfg`, and raise that
   version for every release.

The store's list picks up your latest release the next time it is rebuilt: on a schedule of an hour, which GitHub does not
guarantee, so it can take longer.

## Licences

GPL-2.0 (`LICENSE`); `THIRD_PARTY_NOTICES.md` lists what it builds on.

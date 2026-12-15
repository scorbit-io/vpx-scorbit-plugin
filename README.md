# Scorbit plugin for Visual Pinball X

A [Visual Pinball X](https://github.com/vpinball/vpinball) (VPX) plugin that connects a virtual
pinball table to [Scorbit](https://scorbit.io), so your games, scores and players are recorded
the way they are on a physical machine with Scorbit.

The plugin is the open-source half of the integration. The other half is the **Scorbit VPX
Helper**, which runs on the same computer and identifies the game, reads its scores and talks to
Scorbit. The plugin passes it the game's memory and display, and shows Scorbit's messages and
status inside VPX. The plugin holds no Scorbit account, key or credential, and makes no network
connection of its own.

**Status: pre-release.** ROM tables (those emulated by PinMAME) are fully supported. Original
tables can report their games from their script ([Table authors](#table-authors)).

## Requirements

- **Visual Pinball X 10.8.1 revision 6504 or newer, or VPX 10.9 beta 1.** VPX 10.8.0 has no
  plugin system. On Windows, the revision is the last number of the executable's **File
  version** (Properties > Details): `10.8.1.6504` is revision 6504, and `10.9.0.7267` is 10.9
  beta 1. An older VPX must not load this plugin: VPX's plugin interface has no version check,
  and a mismatched plugin corrupts memory as the table starts. VPX 10.9 beta 1 is on its
  [release page](https://github.com/vpinball/vpinball/releases/tag/v10.9.0-7267-6a54969e2).
- **VPX's PinMAME plugin, switched on** for ROM tables: in VPX's **Settings > Plugins**, or
  `[Plugin.PinMAME] Enable = 1` in `VPinballX.ini`. Without it, Scorbit can't see the game.
- **The Scorbit VPX Helper**, installed and paired with your Scorbit account. Without it, the
  plugin waits and says so.

Windows (x64, and 32-bit VPX on 64-bit Windows), macOS and Linux are supported.

## Install

**Scorbit Desktop** installs the plugin and the Scorbit VPX Helper, and switches on both the
plugin and VPX's PinMAME plugin.

**By hand:** copy the `scorbit` folder into a `plugins` folder in VPX's user folder, creating
`plugins` if it isn't there. The user folder is named after VPX's version, `10.8` for 10.8.1 and
`10.9` for 10.9:

| Platform | VPX user folder |
|---|---|
| Windows | `%APPDATA%\VPinballX\10.9\` |
| macOS | `~/Library/Application Support/VPinballX/10.9/` |
| Linux | `~/.local/share/VPinballX/10.9/` (or `$XDG_DATA_HOME/VPinballX/10.9/`) |

So on Windows the plugin goes in `%APPDATA%\VPinballX\10.9\plugins\scorbit\`. Then enable it in
`VPinballX.ini`:

```ini
[Plugin.Scorbit]
Enable = 1
```

`VPinballX.ini` is normally in the same user folder. If there is none there but there is one
beside VPX's executable, VPX is using that one: edit it, and don't create a new one in the user
folder, which VPX would switch to, leaving your existing settings behind.

If a frontend starts VPX with `-Ini <file>`, enable the plugin, and set `[Plugin.PinMAME] Enable = 1`,
in that file instead.

VPX also loads plugins from its own folder: `<VPX folder>\plugins\` on Windows,
`<VPX folder>/plugins/` on Linux, and `VPinballX_BGFX.app/Contents/PlugIns/` on macOS, which
changes the app bundle. A copy there takes precedence over the one in the user folder, so remove
an old one rather than leaving both.

**A new VPX version:** start it once before you install anything into its user folder. On its
first start it creates the folder and copies your settings and plugins from the previous version;
if the folder already exists, it copies nothing.

## Settings

All optional, under `[Plugin.Scorbit]` in `VPinballX.ini`:

| Key | Default | Meaning |
|---|---|---|
| `ShowStatus` | 1 | Show Scorbit's status messages and the status light. 0 shows neither. |
| `StatusNotices` | 1 | When status messages may cover the playfield: 0 never (the status light only); 1 outside a game, plus one at the end of a game that had a problem; 2 always. |
| `StatusBanner` | 1 | Show problems as a banner in the playfield, a small dark box for 3 seconds. 0 uses VPX's own small notice instead. VPX's notice is also used under Wayland, on an X server with no scalable font, and with VPX's DirectX 9 build in exclusive fullscreen. |
| `StatusBannerPosition` | 0 | Where the banner shows: 0 the bottom of the playfield, 1 the top, above VPX's own notices. |
| `StatusCorner` | 0 | Show a small status light in a screen corner: 0 off, 1 top left, 2 top right, 3 bottom left, 4 bottom right. Not on Wayland. |
| `StatusOpacity` | 100 | The status light's opacity, 10 to 100 percent. |
| `OverlayTransitions` | 1 | Animate Scorbit's DMD messages in and out, as a Scorbit-equipped machine does. 0 shows them at once. |
| `OverlayTransitionEffect` | 1 | The animation: 1 sparkle, 2 bar, 3 meteor, 4 glow, 5 line, 6 ticker. |
| `OverlayTransitionPace` | 10 | Milliseconds per DMD column, 1 to 254. |
| `OverlayTransitionWidth` | 8 | The band's width in DMD columns, 0 to 16; 0 turns the band effects off. |

The overlay settings are read when the plugin loads; the others apply at once.

## Table authors

An original table, one with no ROM for Scorbit to recognise, can declare its Scorbit machine and
report its game from its script, and read back leaderboards and players. See
[`docs/table-scripts.md`](docs/table-scripts.md), [`docs/vbs-sdk.md`](docs/vbs-sdk.md) and the
worked example [`docs/sample-table.vbs`](docs/sample-table.vbs).

## Building from source

CMake 3.28 or newer and a C++20 compiler. The VPX and PinMAME plugin headers are fetched at
configure time, pinned to the VPX revision above.

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
(cd build && ctest --output-on-failure)
```

On Windows, use the Visual Studio generator: `cmake -S . -B build -A x64`, then
`cmake --build build --config Release`. Configure with `-A Win32` for a 32-bit VPX.

On Linux, the status light and banner need the xcb headers: `libxcb1-dev`, `libxcb-shape0-dev`
and `libxcb-randr0-dev` on Debian and Ubuntu. Configure with `-DSCORBIT_STATUS_X11=OFF` to build
without them.

The build stages the plugin folder at `build/stage/scorbit/`. The tests need neither VPX nor the
Scorbit VPX Helper.

## Credits

The original prototype was written by [jsm174](https://github.com/jsm174) as a branch of Visual
Pinball X.

## AI assistance

Parts of this project were developed with AI assistance. All code is reviewed, built and tested
by Scorbit engineers before it is committed.

## License

GPL-3.0-or-later, see `LICENSE`. The VPX plugin API headers this project compiles against are
GPLv3+ as well.

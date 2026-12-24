# BOZ Vita

SPDX-License-Identifier: GPL-3.0-only

BOZ Vita is an unofficial PlayStation Vita runtime for the Marmalade/XE3U build
of *Call of Duty: Black Ops Zombies*. It loads the original XE3U image, applies
its relocations and game-specific patches, resolves Marmalade, EGL, and OpenGL
imports against Vita-native implementations, and enters the native game entry
point.

This repository contains no proprietary game assets. A legally obtained copy of
the original game data is required. Activision, Treyarch, Call of Duty, and
Black Ops are trademarks of their respective owners; this project is not
affiliated with or endorsed by them.

## Features

The runtime includes:

- direct loading of the game's softfp XE3U image;
- Vita-native Marmalade, EGL, OpenGL ES, audio, input, file, and networking
  compatibility layers;
- VitaGL rendering with a pinned upstream submodule and persistent shader cache;
- physical Vita controls, touch translation, microphone-backed voice chat, and
  generated LiveArea assets;
- configurable 60 Hz presentation smoothing, camera parameters, MSAA, display
  brightness, zombie limits, multiplayer identity, and compatibility fixes;
- a compatible multiplayer service implementation under
  `tools/boz_multiplayer_server/`.

The runtime does not load an Android ELF or initialize a Java environment.

## Requirements

Runtime requirements:

- a homebrew-enabled PlayStation Vita;
- `kubridge.skprx` installed and loaded;
- the BOZ VPK built from this repository;
- the original `boz.apk` from a legally obtained copy of the game.

Build requirements:

- Git with submodule support;
- CMake 3.14 or newer;
- a softfp VitaSDK toolchain containing the kubridge header and stub library, or
  Docker with the documented softfp image;
- GNU Make for the pinned VitaGL submodule.

A hardfp VitaSDK is incompatible with the original XE3U ABI and is rejected at
CMake configuration time.

## Game Data

The default data root is:

```text
ux0:data/boz/
```

Place the original APK at:

```text
ux0:data/boz/boz.apk
```

The runtime creates and maintains this layout:

```text
ux0:data/boz/
├── boz.apk
├── config.txt
├── cache/
│   ├── assets/
│   ├── gles1/
│   ├── livearea-generated-assets/
│   └── shaders/
└── data/
```

A compatible `.gz` resource archive may also be placed directly in
`ux0:data/boz/`. The runtime validates it, derives the corresponding generated
`*_gles1.dz` name, and keeps that archive at the same level. When the archive is
absent, the game's resource downloader may create it.

APK assets are imported up front on first launch to avoid extraction stalls.
Extracted APK and resource payloads are stored under `cache/assets/` and
`cache/gles1/`. VitaGL's compiled shader cache is rooted at `cache/shaders/`.
A pre-extracted game image is also accepted at:

```text
ux0:data/boz/cache/assets/boz.s3e
```

`boz.s3e` may remain in its original LZMA-alone compressed form.

Set `verify_data_files=0` in `config.txt` to skip expected APK and resource
archive size and segment-SHA checks. ZIP/gzip parsing, decompression,
safe-path validation, and required-file checks remain active.

The build-time paths are defined in `CMakeLists.txt`:

```cmake
set(DATA_PATH "ux0:data/boz/" CACHE STRING "Path to BOZ data (with trailing /)")
set(BOZ_S3E_PATH "${DATA_PATH}boz.s3e" CACHE STRING "Path to compressed BOZ Marmalade image")
set(BOZ_S3E_DEC_PATH "${DATA_PATH}boz.s3e.dec" CACHE STRING "Path to decompressed BOZ Marmalade image")
```

## LiveArea Generation

The VPK contains generic placeholder art. After
`cache/gles1/frontend/frontend.group.bin` becomes available, a later launch can
generate the LiveArea background and startup gate from the downloaded
`blackopstitle_ipad` texture. Generated files are staged under
`ux0:data/boz/cache/livearea-generated-assets/sce_sys/livearea/contents/`.
The packaged `icon0.png` and `pic0.png` remain unchanged.

On launch, the runtime reads the installed `content-rev` with
`sceLiveAreaGetRevision()`. An installed revision equal to or newer than the
generated revision is left untouched. Before regenerating, the runtime can reuse
a complete staged cache whose template declares the current revision or a newer
one. The packaged placeholder uses revision `1`; the current runtime generator
uses revision `13`.

Image generation runs on a low-priority worker, and replacement is submitted
asynchronously. The game continues without waiting or polling for completion.
If replacement fails or the game exits first, complete staged assets are
resubmitted on the next launch without regenerating them. No separate LiveArea
version-marker file is used. If the source texture is not yet available,
generation is deferred to a later launch.

## Configuration

The port reads `ux0:data/boz/config.txt`. Setting names are case-insensitive. A
missing file is created with these defaults:

```ini
xperia_play_controls=1
hide_onscreen_joysticks=1
verify_data_files=1
enable_smooth_fps=1
camera_fov=50.0
camera_nearClip=50.0
camera_farClip=50000.0
display_gamma=50%
# msaa possible values: none, 2x, 4x
msaa=4x
max_active_zombies=default
max_active_zombies_dead_ops=default
cotd_original_cast_enabled=0
multiplayer_solo_countdown_enabled=0
# multiplayer_nickname: min 3 characters, max 31; letters, numbers, dashes, and underscores only
multiplayer_nickname=
multiplayer_server=boz-online.xubi.org
```

Missing standard settings are appended to an existing file.

| Setting | Accepted value and fallback |
| --- | --- |
| `xperia_play_controls` | Integer boolean; defaults to `1`. |
| `hide_onscreen_joysticks` | Integer boolean; defaults to `1`. |
| `verify_data_files` | Integer boolean; defaults to `1`. |
| `enable_smooth_fps` | Integer boolean; defaults to `1`. |
| `camera_fov` | Finite floating-point value; defaults to `50.0`. |
| `camera_nearClip` | Finite floating-point value; defaults to `50.0`. |
| `camera_farClip` | Finite floating-point value; defaults to `50000.0`. |
| `display_gamma` | Percentage from `0%` through `100%`; defaults to `50%`. |
| `msaa` | `none`, `2x`, or `4x`; defaults to `4x`. |
| `max_active_zombies` | `default`, legacy `-1`, or a nonnegative integer. |
| `max_active_zombies_dead_ops` | `default`, legacy `-1`, or a nonnegative integer. |
| `cotd_original_cast_enabled` | Exact value `1` enables the original Call of the Dead cast in single-player; otherwise disabled. |
| `multiplayer_server` | Nonempty host name or IP address; defaults to `boz-online.xubi.org`. |
| `multiplayer_nickname` | Empty for the generated name, or 3-31 letters, numbers, dashes, or underscores. |
| `multiplayer_solo_countdown_enabled` | Exact value `1` permits solo multiplayer countdowns; defaults to `0`. |

The following options are accepted when manually added but are never generated
or appended:

| Setting | Accepted value and fallback |
| --- | --- |
| `multiplayer_port_offset` | Decimal integer from `0` through `10000`; defaults to `0`. |
| `multiplayer_same_wifi_guests` | `ios` or `legacy`; defaults to `ios`. See [Multiplayer](#multiplayer). |
| `devnoname120` | Exact value `1` enables developer-only settings. |
| `infinite_health` | Integer boolean; defaults to `0`. |
| `infinite_damage` | Integer boolean; defaults to `0`. |
| `infinite_stamina` | Integer boolean; defaults to `0`. |
| `infinite_points` | Integer boolean; defaults to `0`. |
| `infinite_ammo` | Integer boolean; defaults to `0`. |
| `jesus_mode` | Integer boolean; defaults to `0`. |
| `ops_god_mode` | Integer boolean; defaults to `0`. |
| `ops_many_lives` | Integer boolean; defaults to `0`. |
| `ops_infinite_bomb_boost` | Integer boolean; defaults to `0`. |
| `free_fly` | Integer boolean; defaults to `0`. |
| `run_speed_factor` | Finite floating-point value; defaults to `1.0`. |

### Presentation smoothing

`enable_smooth_fps=1` installs presentation-smoothing hooks for the main menu,
camera, player and model animation, first-person weapons and effects, and
animated materials. Setting it to `0` skips those hooks and retains the game's
stock presentation behavior. Compatibility, stability, and Dead Ops performance
fixes remain enabled independently.

### Controls

The on-screen touch joysticks are hidden by default:

```ini
hide_onscreen_joysticks=1
```

Set `hide_onscreen_joysticks=0` to retain the original joystick textures. This
disables the file-read texture patch rather than modifying atlas transparency.
The Y-axis sensitivity slider remains active, with its resolved sensitivity
multiplied by `3` across the entire slider range.

### Display

The game's native final-frame brightness effect is controlled by:

```ini
display_gamma=50%
```

`0%` is the darkest native setting, `50%` is the unmodified default, and `100%`
is the brightest native setting. Decimal percentages are accepted. New
configuration files include the neutral value automatically, and existing files
receive it when the setting is absent.

The main render-target antialiasing mode is selected before VitaGL starts:

```ini
# msaa possible values: none, 2x, 4x
msaa=4x
```

Values are case-insensitive. A missing setting appends the `4x` default; an
empty or invalid value is rewritten to `msaa=4x` at startup. Changes take effect
on the next application start.

### Zombie limits

```ini
max_active_zombies=default
max_active_zombies_dead_ops=default
```

The first setting controls standard maps and wave types; the second controls
Dead Ops. `default` preserves native map and round settings. The legacy value `-1` remains accepted for existing configuration files.

### Developer settings

Developer cheat settings are ignored unless the same file contains the exact
gate `devnoname120=1`. They are never generated or appended when absent.

```ini
devnoname120=1
infinite_health=1
infinite_damage=1
infinite_stamina=1
infinite_points=1
infinite_ammo=1
jesus_mode=1
ops_god_mode=1
ops_many_lives=1
ops_infinite_bomb_boost=1
free_fly=1
run_speed_factor=1.5
```

Boolean cheats accept integer values; any nonzero value enables them.
`run_speed_factor=1` preserves native movement speed and `2` doubles it.
`infinite_ammo` covers firearms and grenades. `jesus_mode` forces the native
unlimited-water-movement check. The `ops_*` settings affect only Dead Ops, and
`ops_many_lives` starts it with 9999 lives.

## Multiplayer

The included server can replace the retired online services. With Docker
Compose:

```bash
cd tools/boz_multiplayer_server
docker compose up -d --build
```

Or run the Go implementation directly:

```bash
cd tools/boz_multiplayer_server
go run .
```

Example client settings:

```ini
multiplayer_server=127.0.0.1
multiplayer_nickname=PlayerName
multiplayer_solo_countdown_enabled=0
```

A missing or whitespace-only `multiplayer_server` entry is replaced with
`boz-online.xubi.org`. A nonempty value is treated as an explicit user choice.
Vita3K can use loopback. A physical Vita must use the computer's LAN IPv4
address, and the server must listen on `0.0.0.0`. Protocol details are in
`docs/multiplayer-protocol.md`.

Voice chat uses the Vita microphone through the Marmalade `s3eSoundRecord`
compatibility implementation and requires no custom configuration entry.

`multiplayer_nickname` changes only the lobby identity sent to peers. It accepts
3-31 letters, numbers, dashes, or underscores. An empty or invalid value keeps
the generated game name. Names containing `noname` or `n0name` are also ignored
case-insensitively unless `devnoname120=1` is present. The authenticated device
identity and ticket user ID are unchanged.

Online rooms are compatible with Android, earlier Vita releases, and the iOS
1.3.5 release when it uses the same `multiplayer_server`. One case needs a
choice: a guest behind the same router as a Vita host connects to the host's
local address, and iOS stores that address differently. Vita hosts publish the
iOS form by default, so Android and earlier Vita releases on the same network
cannot join them. Add `multiplayer_same_wifi_guests=legacy` on the hosting Vita
for the reverse. Guests on other networks and Vitas running this release work
with either value.

`multiplayer_solo_countdown_enabled=0` preserves the native requirement for at
least two players. Setting it to `1` permits a one-player lobby to use the
game's normal countdown duration and clock.

## Architecture

The active runtime is deliberately narrow:

- `source/main.c` configures Vita process memory and calls `boz_runtime_main()`.
- `source/boz/boz_runtime.c` initializes Vita services, selects and loads the
  game image, initializes rendering, enters the game, and performs shutdown.
- `source/marmalade/xe3u_loader.c` parses XE3U, decompresses LZMA-alone images,
  maps executable and writable segments, applies relocations, resolves fixups,
  and flushes caches.
- `source/marmalade/s3e_compat.c` implements the imported Marmalade interfaces.
- `source/boz/boz_imports.c` dispatches generated imports by subsystem.
- `source/boz/boz_gl.c` provides the game-specific OpenGL compatibility layer,
  including fixed-point vertex conversion and CPU buffer shadows.
- `source/boz/native_symbols.c` exposes the Vita-native symbols reachable under
  the current import policy.
- `source/reimpl/egl.c` implements the EGL entry points imported by the XE3U
  image.

Shader source and compile calls pass through `source/utils/glutil.c`, which
retains shader memory for VitaGL and uses the fixed GLSL/shader-cache path built
by this repository.

## Build

Clone recursively, or initialize the dependency after cloning:

```bash
git submodule update --init --recursive
```

The `vitagl` gitlink is pinned to the exact upstream revision verified with this
runtime. CMake always builds and links that submodule with:

```text
NO_DEBUG=1
SOFTFP_ABI=1
NO_SPLASHSCREEN=1
HAVE_SHADER_CACHE=1
USE_SCRATCH_MEMORY=1
DEPTH_STENCIL_HACK=1
```

With an installed softfp VitaSDK:

```bash
export VITASDK=/path/to/vitasdk-softfp
cmake -S . -B build-vita -DCMAKE_BUILD_TYPE=Release
cmake --build build-vita -j2
```

With Docker:

```bash
docker run --rm --user "$(id -u):$(id -g)" \
  -e HOME=/tmp \
  -v "$PWD":/src \
  -w /src \
  atamanenko/vitasdk-softfp:latest \
  bash -lc 'cmake -S . -B build-vita -DCMAKE_BUILD_TYPE=Release && cmake --build build-vita -j2'
```

The normal build produces `build-vita/boz_vita.vpk`. The release target also
builds and validates the LGPL relink kit required for the dynamically
replaceable LGPL components:

```bash
cmake --build build-vita --target release -j2
```

Release artifacts are written under `build-vita/dist/`.

The optional deployment targets require an explicit Vita address:

```bash
cmake -S . -B build-vita -DPSVITAIP=192.168.1.100
cmake --build build-vita --target send
```

## Tests

Run the source and contract tests:

```bash
python3 -m unittest discover -s tests -p 'test_*.py'
python3 -m pytest -q
```

Run multiplayer-server tests separately:

```bash
cd tools/boz_multiplayer_server
go test ./...
```

Some parser/import tests require legally obtained game assets and skip when the
fixtures are unavailable. Network topology tests may also require a host that
allows binding additional loopback addresses.

## License

BOZ Vita is distributed under the GNU General Public License version 3 only.
See `LICENSE`. Components retained under compatible third-party licenses are
listed in `THIRD-PARTY-NOTICES.md`; their original notices remain in the
relevant source files or license directories.

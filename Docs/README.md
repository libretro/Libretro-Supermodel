# Supermodel (Sega Model 3) - Libretro Core

A Libretro port of [Supermodel](https://github.com/trzy/Supermodel), the Sega
Model 3 arcade emulator, for RetroArch and other Libretro frontends. The core
is written in C89 and builds for Linux, Windows, macOS, Android, iOS, tvOS,
Raspberry Pi and other ARM64 Linux systems.

## Features

- **Native Libretro integration:** RetroArch owns video, audio, input, saves
  and timing. Video is rendered with OpenGL (a desktop GL 4.1 core profile, or
  OpenGL ES 3.0 on mobile and ARM boards) or another API that the frontend
  offers; GL entry points are resolved through
  libretro-common `glsym`, so no system GL extension library is needed.
- **Timing:** `Model 3 Timing Mode` offers 60 Hz, the default of standalone
  Supermodel, which runs smoothly with correct audio pitch on ordinary 60 Hz and
  120 Hz displays, or the real Model 3 rate of 57.524 Hz for displays that can
  follow it (VRR).
- **Audio:** stereo at the rate of the game's sound chips, 44.1 kHz or, on the
  Model 1 and the original Model 2, 44,642.857 Hz, on the System 32 and the Namco System 21 55,930.4 Hz, on the System Multi 32 55,555.6 Hz, on the System 22 85,333.3 Hz
  and on the System 23 88.2 kHz. Resampling it is up to the frontend. Only chips of
  another rate on the same board are brought to it: the MPEG music, the C140, and the YM3438 or, on a System 32, what is next to it. All of
  it is calculated in integers, with one rounding to the 16 bits of the output, and is the
  same on all machines.
- **Save states and NVRAM:** full save-state support (also used by RetroArch
  run-ahead and netplay) and persistent NVRAM in the frontend's `.srm` save.
- **JIT recompiler:** a dynamic recompiler for the PowerPC and the R4650, for x86 and ARM of 32 and 64
  bits, and for the TMS32025, for those of 64 bits. It does exactly what the interpreter does, which it can be turned off for.
- **Emulation threading:** sound and drive boards on worker threads, optionally
  overlapping PowerPC emulation with graphics processing. The CPU draws the picture of a
  Namco System 22 or 23 with up to four threads.
- **One 3D engine for all APIs:** old and integrated GPUs without OpenGL 4.1
  get the same picture from the ARB2 and Direct3D 9 renderers.
- **Games of the Model 2, 2A, 2B and 2C:** with the same renderers, resolutions and widescreen
  hack.
- **Games of the Model 1:** Virtua Fighter, Virtua Racing, Virtua Formula, Star Wars Arcade,
  Wing War and NetMerc, with the same renderers too. Cabinets of Virtua Racing, Virtua Formula and Wing War
  [can be linked](#linked-cabinet-networking).
- **Games of the System 32 and System Multi 32:** Air Rescue, Alien 3: The Gun, Arabian Fight, Burning Rival, Dark Edge,
  Dragon Ball Z: V.R.V.S., F1 Exhaust Note, F1 Super Lap, Golden Axe: The Revenge of Death Adder, Hard Dunk,
  Holosseum, Jurassic Park, OutRunners, Rad Mobile, Rad Rally, SegaSonic The Hedgehog, Slip Stream, Spider-Man: The
  Videogame, Stadium Cross, Super Visual Football and its variants, and Title Fight. The picture is drawn by the CPU, at the 320 or
  416x224 pixels of the board, and no GPU is asked for. A higher internal resolution, 2x to 8x of that, is drawn by the CPU
  too, and can be changed while the game runs: sprites and tilemaps that the board zooms have all of their own pixels then,
  which stay sharp. It is the same with every video driver. The two screens of a Multi 32, of Exhaust Note and of Air Rescue
  are next to each other, and a second player has the other wheel of OutRunners, Stadium Cross and Exhaust Note with the
  second pad, as well as the other helicopter of Air Rescue. Cabinets of OutRunners, Rad Rally, F1 Super Lap and the linkable version of Stadium Cross
  [can be linked](#linked-cabinet-networking). Air Rescue, Alien 3, Exhaust Note, Golden Axe, Hard Dunk, Jurassic Park,
  OutRunners, Rad Mobile, Rad Rally, SegaSonic, Spider-Man, Stadium Cross and Super Lap are tested. Spider-Man, Arabian Fight and
  Golden Axe take four pads and Hard Dunk six, three for each of its screens. Golden Axe has to be told so in the Game Assignments of its
  Test menu (Cabinet Type: 4P), but for the US version.
- **Games of the Namco System 21:** Starblade, Solvalou, Air Combat, Cyber Sled and Driver's Eyes, with its screens to
  the left and right as [linked cabinets](#linked-cabinet-networking); and Winning Run, Winning Run: Suzuka GP and Winning Run '91, which have an older board. The picture is drawn as that of a System 22: by the CPU, or above the 496x480 pixels of the board by
  the GPU.
- **Games of the Namco System 22 and Super System 22:** Ridge Racer, Ridge Racer 2, Rave Racer, Ace Driver,
  Victory Lap, Cyber Commando, Time Crisis, Air Combat 22, Alpine Racer, Alpine Racer 2, Alpine Surfer, Aqua Jet,
  Armadillo Racing, Cyber Cycles, Dirt Dash, Prop Cycle and Tokyo Wars. At the 640x480 pixels that the board has
  the picture is drawn by the CPU, as the board does it, and no GPU is asked for. A higher internal resolution,
  supersampling or widescreen, set before the game is started, has it drawn by the GPU, with every renderer. A GPU
  below shader model 3, or one that ARB2's programs are too long for, shows the picture of the CPU then too. Cabinets
  [can be linked](#linked-cabinet-networking).
- **Games of the Namco System 23, Super System 23 and System 22.5:** Time Crisis II, Crisis Zone, Panic Park,
  Downhill Bikers, Final Furlong, Final Furlong 2, Rapid River, Gunmen Wars, Race On!, Motocross Go!, 500 GP and
  Angler King. The picture is drawn as that of a System 22: by the CPU, or above the 640x480 pixels of the board by the GPU. Two
  cabinets of Time Crisis II [can be linked](#linked-cabinet-networking).
- **Video options:** internal resolution from half to 8x native, supersampling,
  edge anti-aliasing, CRT colour profiles, a widescreen hack (optionally with a wide background
  layer), 2D upscaling filters and crosshairs.
- **Input:** RetroPad, keyboard, mouse and lightgun mappings for every Model 3
  control type, with dedicated layouts for driving, gun and Star Wars Trilogy
  controls (see [Controls](#controls)).
- **Force feedback:** drive-board force feedback is played on the controller's
  rumble motors. It needs the ROM of the drive board in the ROM set, which is
  optional: for the Model 2 `epr-16488a` (Daytona USA), `epr-17891` or
  `epr-17182` (Sega Rally) and `epr-18261` (Indy 500, Over Rev, Super GT 24h,
  Touring Car). Of the Namco games Rave Racer, Ace Driver, Victory Lap and Dirt Dash have
  it, without a ROM of its own; Rave Racer only with FEEDBACK STEERING on, under CHECK
  in its test mode. Race On! needs that of its motor board, `ro1_str-0a.ic16`.
  Motocross Go! has that of its own in its set.
- **Linked cabinets:** experimental network play of Model 2 and 3 games through RetroArch
  Netplay (see [Linked-cabinet networking](#linked-cabinet-networking)).

## Required assets

Like other Libretro cores, the core keeps its files in its own folder in the
RetroArch system directory, `[RetroArch System Directory]/supermodel/`:

- `Games.xml` identifies the ROM sets.
- `Supermodel.ini` holds Supermodel's own settings.
- `Music.xml` is optional and enables the corresponding music metadata.

Official copies of `Games.xml` and `Supermodel.ini` are built into the core and
extracted to that folder on first use when the files are missing. Existing
files are never overwritten, so they can be edited; after a core update, delete
or replace `Games.xml` by hand to pick up its newer definitions. If the folder is not
writable, the built-in copies are used directly. Files in the older
`supermodel/Config/` folder are still found. The core options listed in
RetroArch take precedence over the matching `Supermodel.ini` settings.

ROMs are the standard MAME-style ZIP sets named in `Games.xml`. Some chips have a program of their own, which has to
be in the ZIP of the game or its parent too:

| Board | Program | Without it there is no |
| --- | --- | --- |
| Namco System 21 | `c67.bin`, but not for Driver's Eyes and Winning Run | 3D |
| Namco System 21 | `c68.bin`, but not for Winning Run | control |
| Winning Run | `sys2mcpu.bin` | control |
| Namco System 22 and Super System 22 | `c71.bin` | 3D |
| Namco System 22 | `c74.bin` | sound |

The controls of a System 23 are on a board with a program of its own. A game starts without it, but nothing can be
done in it:

| Games | Program |
| --- | --- |
| Time Crisis II | `tssioprog.ic3` |
| Crisis Zone | `csz1prg0a.8f` |
| Panic Park, Final Furlong 2, Motocross Go! | `asca-3a.ic14` |
| Gunmen Wars, Race On! | `asc5_io-a.ic14`, or `asca-3a.ic14` |
| Downhill Bikers | `asc3_io-c.ic14` |
| Final Furlong, Rapid River | `asc1_io-a.ic13` |
| 500 GP, Angler King | none |

## Saves and NVRAM

NVRAM (high scores and the game's Service Menu settings) is saved by the
frontend as `<content>.srm`. To import a standalone Supermodel save, place
`<rom-set>.nv` directly in the frontend save directory. The core reads `.nv`
only when no `.srm` data was supplied. If both are present, `.srm` takes
precedence and the ignored `.nv` path is reported in the log. An invalid `.nv`
is ignored and replaced by default machine settings in a new `.srm`. The core
never writes or overwrites the native `.nv` file.

`Automatic Initial NVRAM Setup` affects only a newly created save. For the
supported ROM sets (Daytona USA 2, Dirt Devils, Harley-Davidson, LA
Machineguns, Le Mans 24, The Lost World, The Ocean Hunter, Scud Race, Sega
Rally 2, Ski Champ, Spikeout, Star Wars Trilogy and Virtual On 2) it starts
from that set's factory settings, selects the single-cabinet link mode and
sets Star Wars Trilogy to the Upright cabinet, so the game boots without a
network check or cabinet hardware that is not emulated. For the gun games it
also stores a gun calibration spanning the whole screen, which is the range
the core's cursor covers, so the sight follows the pointer without a Service
Menu calibration. Existing saves are never modified; delete a game's `.srm`
to regenerate them.

`NVRAM Settings` (off by default) adds the game's own Service Menu settings as
core options: Country, Difficulty, Link Mode, Car Number, Cabinet Type and a
few game-specific ones such as Le Mans 24's Special Car or the Daytona USA 2
vocal; the gun games get `Provide Calibration Data`, which rewrites the
whole-screen gun calibration. The options appear only for the loaded game.
While the switch is on, the displayed values are written into NVRAM at every
content start, so they override changes made in the Service Menu; turn it off
to let the Service Menu rule again. Changing one of these options while a game
runs writes it at once and resets the machine, as RetroArch's Restart would. Supported: Bass Fishing, Daytona USA 2,
Dirt Devils, ECA, Fighting Vipers 2, Harley-Davidson, LA Machineguns, Le Mans
24, The Lost World, Magical Truck Adventure, The Ocean Hunter, Scud Race, Ski
Champ, Spikeout, Sega Rally 2, Star Wars Trilogy, Virtua Fighter 3, Virtual
On 2 and Virtua Striker 2 (all versions).

## Video and audio options

`Widescreen Hack` expands the 3D camera's horizontal field of view into a 16:9
frame (683x384 at native resolution) instead of stretching the 4:3 image. Only
full-screen 3D views are widened and the 2D layers keep their geometry; some
games show glitches at the sides. `Widescreen + Wide Background`
also stretches the lower 2D background layer to fill the sides; HUD and upper
overlays keep their aspect ratio. Plain 4:3-to-16:9 stretching is left to
RetroArch's aspect-ratio settings. The change applies immediately; the wider
frame has about 38% more pixels, so judge performance separately.

`Aspect Ratio` is Auto by default: 16:9 while the Widescreen Hack is on, 4:3
otherwise. 4:3 keeps the original image whatever the hack says; 16:9 with the
hack off stretches the 4:3 image to fill a wide screen. It applies immediately,
provided RetroArch's aspect ratio setting is Core Provided.

`Edge Anti-Aliasing` smooths the edges of polygons by how much of a pixel they
cover, at a fraction of the cost of `Supersampling`. The arcade hardware always
did, so it is on by default; disabling it gives sharper edges and a little more
speed. Only the ARB Assembly tier of ARB2 and Direct3D 9 below shader model 3 cannot, and
games of the Model 2 have none. It takes effect
after restarting the content.

`Quad Rendering` (desktop OpenGL, Vulkan, Direct3D 11 and 12, deko3d) renders
the Model 3's quadrilaterals as quads, as the arcade hardware did, and is on by
default. Disabled, and with the other renderers, each is split into two
triangles, which is faster but can bend its texture and shading along the
diagonal, most visibly on large polygons. OpenGL needs a geometry shader for it,
which can be noticeably slow, in particular on macOS. Quads of the Model 2 are divided on the
CPU where that shows, with all of the renderers. It takes effect after restarting
the content.

`2D Layer Upscaling Filter` (Nearest, Biquintic, Bilinear or Bicubic) is
Supermodel's own filter for the 2D tile layers at internal resolutions above
native; at 496x384 Nearest is always used. `CRT Colour` applies Supermodel's
colour and gamma adaptation for the original arcade monitors (D93 and D65
profiles). `SCSP DSP Engine` selects the
MAME-derived sound DSP (default) or the legacy ElSemi engine for games with
audio problems on the new one, such as Fighting Vipers 2. These three take
effect after restarting the content.

## Controls

Service is on R3. Test, which opens the service menu, is R3 while L3 is held,
so that a stick that is pressed by accident does not end the game. Player 2
has the same on its own pad. `Service / Test Button Mapping` can put Test on L
and Service on R instead.

### Driving games

Steering is on the left analog stick and the pedals on the analog triggers;
L/R shift gears sequentially. By default the right stick is also an H-pattern
gearbox (up-left, down-left, up-right and down-right select gears 1-4) and Y
selects neutral; `Driving Controls Layout` can instead use the right stick as
a four-gear gate or a sequential lever, or leave it unused. The view buttons
are on the D-Pad (VR1 red, VR2 blue, VR3 yellow and VR4 green on up, down,
left and right; single view change on up). The handbrake (Sega Rally 2) and
the rear brake (Harley-Davidson) are on B; Harley-Davidson's music select is
on A. The steering response (linear or progressive) and the steering,
accelerator and brake output ranges can be adjusted; these options apply only
to driving games. The 63% steering and 75.3% pedal presets map the full stick
and trigger travel to the 30-80-D0 and 00-C0 ranges of the original controls.

### Other cabinets

- **Virtual On 2:** each analog stick drives one of the cabinet's two sticks;
  L2/R2 fire and L/R are the turbo buttons.
- **Sega Bass Fishing / Get Bass:** the left stick is the rod, the right stick
  the rod's stick, R2 reels and L2 sets the line tension (Get Bass); B or Start
  casts.
- **Ski Champ:** the left stick moves the skis, L/R are the poles, and Y, B
  (or Start) and A are the three select buttons.
- **Magical Truck Adventure:** each player's lever is the vertical axis of
  their own pad's left stick and the pedal is B.
- **Fighting games:** the D-Pad and the left stick both move; B, A, Y and X
  are Punch, Kick, Guard and Escape (Spikeout: Shift, Beat, Charge and Jump;
  Virtua Striker: Short Pass, Long Pass and Shoot on B, A and Y).

### Gun games

The Lost World, Ocean Hunter and L.A. Machineguns use one cursor per player.
`Gun Input Mode` selects its sources:

- **Hybrid (Lightgun / Mouse / Analog)** (default): RetroArch lightgun
  coordinates, relative mouse movement and the left analog stick all move the
  cursor; the last source moved takes priority.
- **Mouse + Analog Stick:** the same without the lightgun, so the mouse moves
  the cursor relatively instead of following the system pointer.
- **Lightgun**, **Mouse** or **Analog Stick Cursor:** only the selected source.

The left shot is the lightgun Trigger, the left mouse button or RetroPad B;
the right shot is the lightgun Reload or Aux A, the right mouse button or
RetroPad A. R and L double B and A when the shoulders are not Test/Service.
The lightgun's Start/Select and mouse buttons 4/5 also act as Start and Coin.

The Lost World has one trigger and reloads with a shot off-screen, which a
real lightgun does by itself (trigger while pointing away). With
`The Lost World: Off-Screen Reload Shortcut` (on by default) the lightgun
Reload input, the right mouse button and RetroPad A (or L) also fire an
off-screen shot without aiming away; `The Lost World: Mouse Edge Reload`
treats a mouse shot within 5% of the screen edge the same way.

`Show Crosshairs` is Automatic by default: player 1's crosshair in The Lost
World, Time Crisis, Time Crisis II and Crisis Zone, whose guns need an aim marker, and none in L.A. Machineguns and The
Ocean Hunter, which draw their own. The other values force a fixed choice.

### Star Wars Arcade and Wing War

The stick is that of Star Wars Trilogy, with the same `Star Wars Trilogy Input Mode`. The throttle is on
R2, which sets it as far as it is pressed, or on the right stick up and down (X and Z on the
keyboard), which move it and leave it there. The view buttons of Wing War are on the D-Pad. The gunner
of Star Wars Arcade is player 2: left stick, B and A.

### Star Wars Trilogy Arcade

The arcade yoke offers the same five modes in `Star Wars Trilogy Input Mode`.
Lightgun coordinates are absolute, mouse movement is relative, and the left
analog stick keeps the yoke's absolute, self-centring behaviour. The cabinet's
duplicated Trigger 2 / Event 2 pair comes from a second mouse or lightgun on
port 2. The core uses port 2 only after it has proved to be a separate device,
because some frontends report the same pointer on every port. Mouse buttons
4/5 and the lightgun's Start/Select act as Start and Coin. The Upright
cabinet's reversed horizontal axis is applied automatically from the cabinet
type stored in NVRAM; `Star Wars Trilogy Upright X-Axis Inversion` turns that
off when the frontend or the device already inverts the axis.

### Multiple mice and lightguns

Players 1 and 2 are independent, but two separate mice or lightguns need a
frontend input driver that reports multiple pointing devices (for example
`udev` on Linux or `raw` on Windows).

## Linked-cabinet networking

Experimental linked play through RetroArch Netplay is available for Daytona
USA 2, Dirt Devils, Harley-Davidson, Le Mans 24, Scud Race, Sega Rally 2, Ski
Champ, Spikeout, Spikeout Final Edition and Virtual On 2. During Netplay the
core uses only the official Libretro Netpacket interface; it does not open its
own sockets or perform peer discovery.

Two options appear for these games. `Linked Cabinets` is the total number of
cabinets in the session, including a relay or satellite where the game has
one; 1 Cabinet / Disabled (the default) disconnects the emulated network board.
`Auto Network Role Settings` writes this cabinet's link role and number into
the game's NVRAM, so no Service Menu visit is needed: Master for the RetroArch
host, Slave with its own number for each client, or a Live, Relay or Satellite
role where the game has one; Disabled leaves the NVRAM alone. Changing either
option resets the machine. Both show Not Supported for other games.

| Game | Cabinets |
| --- | --- |
| Daytona USA 2 | 2 to 17 |
| Scud Race | 2 to 8 |
| Dirt Devils, Le Mans 24, Sega Rally 2, Virtual On 2 | 2 to 5 |
| Harley-Davidson, Ski Champ, Spikeout | 2 to 4 |

RetroArch gives participant ID 0 to the host, which the core uses as the first
Model 3 cabinet and network initiator. Therefore:

- start the RetroArch Netplay host before its clients;
- set the host's cabinet to `Master`;
- never set a client's cabinet to `Master`;
- set every Type 1 client to `Slave`; Type 2 clients may also use a
  `Slave / Satellite` role;
- give every cabinet its own car or machine number.

The link role and number can also be set in the game's Service Menu or, with
`NVRAM Settings` enabled, through the game's `Link Mode` and `Car Number`
options, which are applied at every start.

Games of the Model 1 and 2 can be linked as well:

| Game | Cabinets |
| --- | --- |
| Virtua Racing, Virtua Formula | 2 to 8 |
| Wing War | 2 |
| Daytona USA, Indy 500, Manx TT Super Bike, Sega Touring Car Championship | 2 to 8 |
| Motor Raid, Sega Rally Championship | 2 to 5 |
| Over Rev, Super GT 24h, Sega Ski Super G, Wave Runner | 2 to 4 |
| Virtual-On | 2 |

Only `Linked Cabinets` has to be set for these: `Auto Network Role Settings` is Automatic. The
RetroArch host is the master and every client gets its own number, or it goes by the order
in a session of linked consoles. The settings are written once the game has set up its NVRAM,
which resets the machine. Virtua Racing, Motor Raid, Sega Rally and Manx TT also have a cabinet
that only watches, for the last one. A cabinet that is not linked any more is taken off the link, as it
would wait for the others. If one leaves during play, the others stop and have to be
restarted. Power Sled and Virtua Formula are not tested, and have to be set up in their
Service Menu. Virtua Racing has been tested with up to four cabinets and Wing War with two.

So can games of the System 32, in the same way:

| Game | Cabinets |
| --- | --- |
| OutRunners, Rad Rally | 2 to 4 |
| Stadium Cross (World, linkable) | 2 to 4 |
| F1 Super Lap | 2 to 8, and one that only watches |

There are two players at every cabinet of OutRunners and Stadium Cross. All have been tested with as many cabinets as they
take. F1 Super Lap starts three times with a new NVRAM, as it only keeps its settings from the second time on. The versions of
Stadium Cross without "linkable" in their name never look for other cabinets.

Games of the Namco boards can be linked too:

| Game | Cabinets |
| --- | --- |
| Rave Racer, Ridge Racer 2, Ace Driver, Victory Lap, Cyber Commando, Cyber Cycles, Tokyo Wars | 2 to 8 |
| Time Crisis II | 2 |
| Ridge Racer (Three Monitor Version), Driver's Eyes | 3 |

Set `Linked Cabinets` to the same number everywhere. On these and the Model 1 each cabinet waits for what the others
have sent in a frame. If one is late, as with an open menu, the others go on after a moment without anything new from it.
One that has left, or is late for about ten seconds, is as a cable that was pulled. The Namco boards link again when it
is back, and on the Model 1 all have to be restarted then.

- **Rave Racer, Ridge Racer 2:** `Auto Network Role Settings` gives every cabinet its own number and car. Another car
  can be chosen in the Test menu, and stays.
- **Ace Driver, Victory Lap, Cyber Commando, Cyber Cycles, Tokyo Wars:** give every cabinet its own number in the game
  options of the Test menu once: `PCB ID NUMBER`, `CPU NO.`, or `ID NUMBER`, and for Tokyo Wars `ID NO.` and
  `TEAM COLOR`. Cabinets with the same number do not see each other.
- **Time Crisis II:** the RetroArch host is the cabinet to the left, and the client the one to the right.
- **Ridge Racer (Three Monitor Version), Driver's Eyes:** the host is the screen in the middle, which has the
  controls, the first client the one to the left and the second the one to the right.

Rave Racer, Ridge Racer 2 and Time Crisis II have been tested, with two cabinets, and Rave Racer with three. The rest
works as in Supermodel, but was not tested here.

Every peer must use the same ROM set, core version and `Linked Cabinets` value.
Two- and three-cabinet sessions of the Model 3 have been tested; larger sessions are
experimental.

## Performance

For demanding titles (e.g. Sega Rally 2, Daytona USA 2, Le Mans 24) use a
release build. The core uses synchronous audio, so if the host cannot sustain
full speed the sound will stutter. On weaker hardware these options help
most, roughly in order:

- `PowerPC CPU Frequency`: underclocking is the largest single saving, at the
  cost of cycle accuracy;
- `Emulation Threading`: keep the default `Multi-threaded + GPU`;
- `JIT Recompiler`: keep it enabled;
- `Internal Resolution`: Half or Native;
- `Frame Skip`.

`Frame Timing Overlay` shows the per-frame PowerPC, render, GPU, sync, sound
and total times, colour-coded against the frame budget, plus 61-frame averages
of the engine, audio pacing and present times, the total and worst
`retro_run` time, the actual frontend frame rate and the rates the engine
alone and the whole callback could sustain.

## Build instructions

The core is built with the single `Makefile` in the repository root. When no
`platform` is given, it is detected from the host: `unix` on x86 Linux,
`linux-aarch64` on ARM64 Linux, `osx` on macOS and `win` on MSYS2.

```bash
make -j$(nproc)                    # build for the host
make DEBUG=1 -j$(nproc)            # debug build
make clean
```

| Platform | Command | Output |
|---|---|---|
| Linux x86_64 | `make` | `supermodel_libretro.so` |
| ARM64 Linux, native (e.g. on a Raspberry Pi) | `make` (`platform=linux-aarch64`) | `supermodel_libretro.so` |
| Raspberry Pi, cross-compiled | `make platform=rpi64 board=rpi5` (or `board=rpi4`) | `supermodel_libretro_aarch64.so` |
| Generic ARM64 Linux, cross-compiled | `make platform=aarch64` | `supermodel_libretro.so` |
| Windows (MinGW) | `make platform=win` | `supermodel_libretro.dll` |
| macOS | `make platform=osx` | `supermodel_libretro.dylib` |
| Android | `make platform=android [arch=arm64\|arm\|x86_64\|x86]` | `supermodel_libretro_android.so` |
| iOS / tvOS | `make platform=ios-arm64` / `platform=tvos-arm64` | `supermodel_libretro_ios.dylib` / `_tvos.dylib` |

### Linux

```bash
sudo apt install build-essential libgl1-mesa-dev libglu1-mesa-dev
make -j$(nproc)
cp supermodel_libretro.so ~/.config/retroarch/cores/
```

### Raspberry Pi and other ARM64 Linux

Building on the device itself needs no options: the Makefile selects
`linux-aarch64` with OpenGL ES 3 and the ARM64 JIT.

To cross-compile from an x86_64 Linux machine:

```bash
sudo apt install g++-aarch64-linux-gnu
make platform=rpi64 board=rpi5 -j$(nproc)    # Cortex-A76
make platform=rpi64 board=rpi4 -j$(nproc)    # Cortex-A72
make platform=rpi64 -j$(nproc)               # Cortex-A53 (default)
make platform=aarch64 -j$(nproc)             # generic ARM64, no CPU tuning
```

Copy the result to the device's RetroArch `cores` directory as
`supermodel_libretro.so`.

### Windows

Natively with [MSYS2](https://www.msys2.org/), in the "MSYS2 MinGW 64-bit"
terminal:

```bash
pacman -S mingw-w64-x86_64-toolchain mingw-w64-x86_64-make
make platform=win -j$(nproc)
```

Or cross-compiled from Linux:

```bash
sudo apt install binutils-mingw-w64-x86-64 g++-mingw-w64-x86-64 libz-mingw-w64-dev
make platform=win -j$(nproc)
```

Copy `supermodel_libretro.dll` to RetroArch's `cores` directory.

### macOS

On a Mac with the Xcode command line tools, `make platform=osx` builds for the
host architecture. Apple Silicon builds include the ARM64 JIT.

From Linux, [osxcross](https://github.com/tpoechtrager/osxcross) (expected in
`/opt/osxcross`, or set `OSXCROSS_ROOT`) builds a universal x86_64 + arm64
binary that uses the interpreter:

```bash
make platform=osx -j$(nproc)
make platform=osx OSXCROSS_ROOT=/custom/path -j$(nproc)
```

The minimum macOS version is 10.15. Copy
`supermodel_libretro.dylib` to `~/Library/Application Support/RetroArch/cores/`.

### Android

Requires the Android NDK, found at `~/Android/Sdk/ndk/28.2.13676358` or through
`NDK_ROOT`. The default architecture is arm64, which includes the JIT; the
target API level is 24.

```bash
make platform=android -j$(nproc)                 # arm64
make platform=android arch=arm -j$(nproc)        # armv7-a with NEON
make platform=android arch=x86_64 -j$(nproc)
NDK_ROOT=/path/to/ndk make platform=android -j$(nproc)
```

The core can also be built with `ndk-build` from the `jni/` directory. Install
the resulting `.so` in RetroArch with `Load Core > Install or Restore a Core`.

### iOS and tvOS

Built on a Mac with Xcode. These builds use OpenGL ES 3 and the interpreter:
the JIT needs an entitlement that a Libretro core cannot request on stock iOS
or tvOS.

## Smoke test

`Scripts/libretro_smoke_test.py` boots every set in `Games.xml` (or the sets
given with `--game`) in a throwaway RetroArch profile, runs a fixed number of
frames and keeps the final frame, the RetroArch log, the generated `.srm` and
a CSV/JSON summary per set. It needs Python 3.9 or later, RetroArch in `PATH`
(or `--retroarch`) and a directory of `<set>.zip` ROMs. Sets whose ROM is
missing are listed as such; crashes, non-zero exits and wall-clock timeouts
fail the run.

```bash
python3 Scripts/libretro_smoke_test.py --rom-dir /path/to/roms --list   # sets and ROM availability
python3 Scripts/libretro_smoke_test.py --rom-dir /path/to/roms          # all sets, 60 emulated seconds each
python3 Scripts/libretro_smoke_test.py --rom-dir /path/to/roms --game scud --seconds 10 --output /tmp/smoke
```

It uses the repository's build and `Config/` files by default; `--core`,
`--base-config` (a RetroArch config to start from, e.g. for the video driver)
and `--no-fast-forward` (run in real time) change that. Results go to
`~/Documents/RetroArch/supermodel-smoke/<timestamp>` unless `--output` is
given.

## License

Supermodel is distributed under the terms of the GNU General Public License,
version 3 or later. This Libretro core is a fork of
[trzy/Supermodel](https://github.com/trzy/Supermodel), written by Bart
Trzynadlowski, Nik Henson and the Supermodel contributors, and is released
under the same license. The full text is in [LICENSE](../LICENSE) at the root
of the repository and, together with the original Supermodel license notice,
in [Docs/LICENSE.txt](LICENSE.txt).

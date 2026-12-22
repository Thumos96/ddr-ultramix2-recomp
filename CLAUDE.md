# CLAUDE.md

This repository recompiles **Dance Dance Revolution Ultramix 2** (original Xbox)
into a native program with **recompose**, a static recompilation toolkit.
recompose supplies the lifting pipeline and the C runtime. This repository
holds only what belongs to our title.

recompose is a fork of DirectXbox-Recomp, formerly `xboxrecomp`. Its CMake
targets, variables and settings folder still use the name `xboxrecomp`.

**How this file was checked (2026-12-09).** Commands and flags were read in
recompose's source. Those marked **[ran]** were also run on Windows, against a
synthetic XBE from `scripts/make_test_xbe.py` in a scratch copy of the template.
Windows commands have since been run on the real game too, except
`xdk_port_symbols`, `abi_analysis` and `--all`. Nothing has been run on macOS or Linux. **⚠** marks a place where
recompose's docs and code disagree, or where a tool writes into recompose.

## Current state (2026-12-09)

| | |
|---|---|
| Title ID | `4B4E0021` ("DDR ULTRAMIX 2", North America, version 4) |
| `default.xbe` SHA-1 | `168d4144b034d312bc4193378cbb8b8a040ae227` |
| Entry point | `0x0010FBB3` |
| XDK | **5849** for every library. D3D8 is not LTCG. No XACT or WMA library. |
| Kernel | 146 imports, all handled |
| XDK symbols | 346 named; no XMV names |
| Lift | `--game-only`: 11,620 of 11,630 functions, 79 XDK functions replaced, 13 call targets stubbed |
| Other XBEs | `dashupdate.xbe`, `downloader.xbe`, `update.xbe`: not recompiled |

- **Toolkit:** `recompose/` is `https://github.com/Joshspeakman/recompose` at
  `a59f74329133c95f7e465415f6054743eb4fe746` plus `patches/recompose-ddr.patch`,
  Ultramix 1's file (approved by the user on 2026-12-09) plus the viewport clip below
  (approved on 2026-12-10), the texture-hashing skip (2026-12-10) and the draw-constant
  change (2026-12-12, under "Music select screen") and the register cache (2026-12-13,
  "Register cache") and the fullscreen fix (2026-12-17: `src/d3d/rhi_d3d11.c`, DXGI no
  longer handles Alt+Enter too, and the window keeps its size after exclusive fullscreen;
  before, it stayed as big as the screen and the display could drop to 60 Hz; tested both
  ways in and out, borderless and exclusive). Do not copy Ultramix 1's patch over it.
  `scripts/get_recompose.py` fetches and patches it. After an approved change in
  `recompose/`, run `scripts/make_recompose_patch.py`.
- **Other long-session fixes (2026-12-19, the user's request; same in all three games).**
  - **Precise clock** (`precise_clock`, `RECOMP_PRECISE_CLOCK`, on; Original Game preset off; Emulation tab;
    `src/recomp_manual.c`). The game's clock (`0x00291640`) is whole ms, but some animations put it in a 32-bit float
    as seconds before they subtract: steps of 2 ms after 4.5 hours, 8 ms after 18, as on the console. With the
    option on those places use the clock itself: four `subss` (three in `sub_0003F1E0`, pressed and held arrows; `0x00107A90`, a blink), the arrow flash (`0x0003F5E0`, from `0x000351FB`; one play mode only), the scrolling text (fmod `0x0015C7F2`, from `0x000FF5E0`) and two turning icons (`0x000219B0`). Off is the console's result, bit for bit.
    What is worked out on the x87 stack was exact already, and a start time kept as a float only shifts an
    animation by a constant.
  - **`RECOMP_FLOAT_SUB_HOOK(0xVA)`** (recompose, generic: `manual_scan.py`, `lifter.py`): a line of its own in
    `recomp_manual.c`; the lifted `subss` there calls the title's `recomp_float_sub_hook(va, a, b)`. Lift again
    (`--from lift`) after adding one.
  - **Pipelines** (`rhi_vulkan.c`, `pipes_drop`): those of a destroyed shader or vertex layout are freed, and past
    512 the longest unused go, never one used in the last 600 frames. Freed through the trash, so after the GPU
    has finished with them. Tested with the limit at 8 in trial builds; the validation layer is not installed here,
    so not checked with it.
  - **Counters:** critical-section reports (`kernel_rtl.c`) stop counting at 17; stream pauses
    (`hle_dsound_stream.c`) are 64-bit. Not tested near their limits.
  - **Checked** at a guest clock of 5 and 24 hours (moved through `g_off` in `guest_clock.c`): a frame's step was off by up to 6.8 ms at 24 hours and 1.9 at 5 with it off, under 0.001 ms with it on. The flash, scrolling text and icons were tested by calling them with the call site's arguments, not seen on their own screens; the blink was not reached.
  - **Scripted runs:** windowed, `RECOMP_FPS_CAP=60`, `RECOMP_VRR=0`, closed with WM_CLOSE instead of killed,
    and as few as will do. Uncapped only where the test needs it.
- **Slowdown after a long session on Vulkan: fixed in recompose** (2026-12-19, the user's OK;
  `recompose/src/d3d/rhi_vulkan.c`, `trace_on`; found in Ultramix 3, whose frame time jumped from under
  1 ms to 10-43 ms after 105 minutes uncapped and stayed there). The debug trace's (`RECOMP_VK_TRACE`) line
  counter went up on every call, trace or no trace; after 2^31 calls the int was negative, less than the limit
  of 0, so the trace turned itself on and wrote some 9,000 lines a second to the log. It now counts only the
  lines it prints. Direct3D 11 is not affected. Tested with the counter started just short of 2^31 in trial
  builds (Vulkan, uncapped, 150 s): the old code fell from 2,588 to 16 fps for good, the fixed one held
  about 2,300-3,400 fps. A session of natural length has not been run.
- **One-step build:** `build-desktop.cmd`, or `py -3 scripts/build.py`. It asks
  before downloading DXC (Vulkan); `--no-vulkan` builds D3D11 only. The current
  build has Vulkan too (DXC fetched; `dxcompiler.dll` beside the exe; checked 2026-12-16), not yet run with it.
- **Ported from Ultramix 1:** patch, build scripts, launcher, disc picker, title
  settings, menu presets and welcome, faster movie decoding, and the gameplay
  features below.
- **Gameplay hooks** (`src/recomp_manual.c`, `src/step_log.c`), each explained
  where it is. Options are in the in-game menu; the variable overrides for one run.

  | Feature | Option, variable, default | Hooks |
  |---|---|---|
  | Smooth scrolling | `smooth_scroll`, `RECOMP_SMOOTH_SCROLL`, on | `00032520`, `00051640` |
  | Judging at the press | `instant_judge`, `RECOMP_INSTANT_JUDGE`, off | `00040CF0`, `00040A80`; drawing `00034CD0`, `0003F6E0`, `0003F680` |
  | Exact step timing | `exact_timing`, `RECOMP_EXACT_TIMING`, off | `00040CF0` |
  | Arrows on both D-pad and buttons (needs either judging option) | `both_buttons`, `RECOMP_BOTH_BUTTONS`, on (Original Game preset off) | `00040CF0` |
  | Assist sounds under audio sync | with `audio_sync` | `00033030` |
  | Fast loading | `fast_loading`, `RECOMP_FAST_LOADING`, off | `0002B300`, `0001A8F0` |
  | Precise clock in long sessions | `precise_clock`, `RECOMP_PRECISE_CLOCK`, on (Original Game preset off) | `0003F1E0`, `00107A90`, `0003F5E0`, `0015C7F2`, `000219B0` |
  | Step logs, replay | `step_logs`, `RECOMP_STEP_LOGS`, on; `RECOMP_STEP_REPLAY=<log>` | `0003F1E0` |
  | Challenge Mode slides at their 60 fps speed | always on; `RECOMP_SLIDE_LOG=1` prints them | `00024110`, `000243A0` |
  | Edit Mode at its 60 fps speed | always on; `RECOMP_SLIDE_LOG=1` prints the scroll | `00109340`, `001037A0`, `00103840`, `001033D0`, `0005AE50`, `0005ADF0` |
  | Held-button repeats at their 60 fps speed | always on; `RECOMP_SLIDE_LOG=1` prints them | `0001A8F0` |
| Frame-counted effects at their 60 fps speed (results, static, flashes, score and life gauge) | always on | `00065350`, `00065660`, `0008A4D0`, `0002A420`, `00036E80`, `0003D990`, `0003FFE0`, `000895D0` |

- **Not needed:** one clap per note (the game already does this) and Ultramix 1's
  transition fix (those found are movies).
- **Not found:** a dancer trail.
- **Above 60 fps:** Original Game stays at 60 fps; Modern PC is 144 fps since 2026-12-21
  (the user's choice; it was 60 until then). The clock is ms `[0x291640]`, frame ms `[0x291644]`, frame count `[0x29164C]`.
  - Fixed: Challenge Mode's lists and rules panel. At 144, 240 and about 1,000 fps the
    slide in takes 47-59 ms to its last pixel and the slide out 199-212 ms to 640, as at
    60 fps. In frames of 16 ms or more the game's own steps run.
  - Fixed: Edit Mode's scroll, thumbstick scroll, zoom, held arrow (a freeze arrow after
    24 frames), held clear button and input pause. Scripted at 60, 240 and about 560 fps:
    a quarter note takes 130-134 ms, the thumbstick scrolls 1,915-1,922 px/s, a held arrow
    counts to 24 in 383-394 ms. A held D-pad's repeat was quicker above 60 fps (fixed
    2026-12-16, below). Not
    tested: the finer mode (`00103840`), the clear button, how long the zoom takes, and
    Edit Mode's other menus.
  - Fixed 2026-12-13 (the user asked what else is tied to the frame rate): every reader of
    the frame count runs with a count of 60 Hz frames of the guest clock in it (`frames60`,
    `f60_update`, which Edit Mode's `edit_tick` now shares). They are: the results' grade
    letter (`00065350`: zooms in over 10 frames of its own count +0x18, spins 0.02 rad a
    frame) and its sweeping line and two rings (`00065660`); the results' score count-up,
    whose tick sound played on every other frame (`0008A4D0`, last frame in `[0x291408]`);
    the static between screens (`0002A420`, noise on even frames); two odd-frame flashes on
    the song screen (`00036E80`, `0003D990`, not looked at on screen). `0003FFE0` (from
    `00040CF0` and `0002B710`; it is the `00040010` above) moves each player's shown score
    (+0x358 toward +0x354 of the play object, stride 0xB0) by gap * frame ms / 100, whole
    numbers, so in frames under 10 ms a gap of 10 to 99 stood still; a second value the same
    way (+0x39C toward +0x398, not identified); and the life gauge (+0x364 toward +0x35C) a
    tenth of the way a frame, so uncapped it jumped. It now runs on 60 Hz frames only, with
    the ms since its last run. `000895D0` (results panel, from `0008B870`) moves +0x1C68 toward
    +0x1C6C by gap * ms / 200 rounded toward 0, so it stopped up to 200 / ms short (12 at
    60 fps); it still draws every frame but sees the ms of the 60 Hz frames only (0 between).
    What that number shows was not identified; the results panel looked the same at 60 and
    uncapped, and a full song uncapped ran to the results without a crash.
  - Measured after the fix, scripted Perfect song ("After all", Heavy) at 60 fps and
    uncapped: the gauge reaches each new value in 333-435 ms at both (uncapped it was
    immediate before), the shown score reaches a note's 92,825 in 950 / 975 ms and ends equal
    to the score, the count-up ticks every 31-36 ms at both (46 ticks), the AA letter turns
    at the same speed in screenshots. 30 fps: a song scores normally. Edit Mode's held arrow
    still counts every 16.7 ms uncapped.
  - **How surveyed (2026-12-13):** (1) guest RAM after 4 frames' updates, the 4th made 60 ms
    long, at 21 moments (title, main menu, every mode's first screen, music select, loading,
    song, FAILED, results), looking for values that step the same each frame whatever its
    length (Ultramix 1's `classify.py` method): only push-buffer counters and the frame count
    in menus; in songs, vertex buffers and the camera and dancer matrices, which follow the
    song clock. (2) Screenshots at the same guest ms (tick source = clock / 10) at 60 and
    uncapped through Game Mode to the song: transitions, screen build-ups, the music select
    and the CLEARED animation take the same time; the dancer's pose matches at the same song
    tick (camera and dancer moves are random per play, at any rate). (3) The frame count's
    readers, disassembled.
  - Still faster above 60 fps, left as it is: the loads between menu screens and before a song
    take one step a frame (after Start the main menu appears ~0.5 s sooner uncapped, the next
    screen ~0.16 s sooner); the animations themselves keep their time.
  - Already on time: the main menu leaving, and the title and bottom bars' wipes.
  - Only code that reads the clock was searched. A step with no clock would not show.
- **Tested with scripted input** (`RECOMP_STEP_TEST`, see `step_log.c`), no crash:
  - Full songs with the options off, all on, and judging options on at 360 fps: the
    game's own five counts equalled the log's, so each note is scored once.
  - Presses from -29 to +25 ticks. With either judging option on, a press is stored
    once, on the frame it is made, and one before the window is a miss. With both off,
    the console's behaviour is kept: an early press moves up to 40 ms toward its note.
  - Challenge Mode with either judging option on: a hit waits until every earlier note is
    hit or missed (at most 29 ticks, 193 ms). Judged at the press, the note after a
    skipped one had reached combo 11 before the miss, and failed "combo no higher than
    10". Replaying the user's two failed tries (Light 5; a jump adds 2 to the combo): the
    old build failed at the same press, the new one and the console's judging play on. A
    real 11th still fails. Over a whole challenge the game's counts equalled the log's.
    Other modes still score at once, so there a miss can come after the next hit.
  - With either judging option on: the second button of an arrow is a new press
    (2026-12-11, the user's `ddrultramix2-input-bug.mp4` and log `20261211-000640.txt`, try
    10). The game reads the D-pad and a face button (X left, A down, Y up, B right) as one
    arrow, and play object block +2 is only "pressed in the last 7 ticks". The user held
    Left on the D-pad for a freeze, the thumb rolled into Up-left at 2881, and Y for the Up
    freeze at 2975 gave no press: missed, mission failed. `second_button()` (rewritten 2026-12-16 for every player and controller, below) adds that
    arrow to the fresh presses and to +2 for the frame. Checked: D-pad Up held from 1165, Y
    tapped every 200 ms, both Up notes judged (-11, +4); mapping checked button by button.
    Not covered: two keyboard keys bound to one pad button.
    Made an Emulation tab option at the user's request (`both_buttons`, same day): off, D-pad
    Up held and Y tapped, both Up notes missed; on, Good and Perfect.
    The receptor's shrink on a press is drawn from the arrow's press time (block +0x4C + 4*arrow;
    block +0x0C + 4*arrow is the time it was last held, set every frame it is down, from the
    ms clock at 0x291640). So the second press sets +0x4C from +0x0C, and the arrow shrinks
    (user's report and clips `Replay 2026-12-11 02-39-36.mp4`, `09-59-36.mp4`). It was first
    set from +0x14, which is Up's held time, so only Up shrank. Checked with frame dumps
    (receptors at y 60-120, x 60-300 of the 640x480 dump, 60 px each): D-pad Up held + Y and
    D-pad Left held + X both shrink; with the +0x4C write off, neither does. Setting block +6
    or releasing the pad struct (0x28DD00, one 0xBC record per port) for a frame was not needed.
  - Ultramix 1's frozen bars before beat 0 (its 511a113) do not happen here: the game sets
    last frame's position (+0x70) far below any chart's start, not 0, and the hook holds only
    against the game's own value. At 360 fps a song with a 5,088-unit lead-in moved from
    its first frame.
  - Beat units a frame at 60 fps: 32 or 64 without smooth scrolling, mostly 38-42 with.
  - 55 of 55 notes clapped once, started early by the sound lag.
  - Replay with the same options: 22 of 22 notes identical.
  - Movies: 3,201 pictures matched the lifted conversion exactly.
- **Not tried:** real play, looking at the picture (frames were measured), versus
  and party modes, double, the demo with the options on, the disc picker, the DLC
  installer with a disc, Vulkan.
- **Ultramix 1's song packs:** the XBE certificate lists 4B4E0019 as an alternate title, and
  the song loader (file offset 0x7F3E0) mounts it as `W:\` with XMountAlternateTitle and lists
  the packs of `W:\` and `T:\`. So `scripts/install_dlc.py` installs both games' packs from a
  DLC disc: Ultramix's to `TDATA/4b4e0019/$c/`, signed with title 4B4E0019 (the pack's own,
  at 0x24 of ContentMeta.xbx). Tested with a made-up disc only, not yet in game.
- **Viewport clip** (`shadow_clip_to_viewport` in recompose's `src/hle/hle_d3d8.c`):
  the game cuts its menus off with `D3DDevice_SetViewport`, called from `000B0E12`, and
  recompose dropped that for vertex-program draws, so Challenge Mode's rules ran over
  their heading. Such draws now get the viewport as a scissor.
  `RECOMP_VIEWPORT_CLIP=0` turns it off, to compare.
  - Tested: no rules text outside its box at 60 and about 300 fps, 3x resolution and
    widescreen. 32 captured frames from menus and a song, replayed with
    `d3d8_replay` with and without scissors, were identical.
  - To reach a scrolling text: Start, Start, Down x3, A, Down x2, A.
- **To reach Edit Mode's chart:** Start, Start, Up x3, A, A, A, Right. Hold scripted Ups
  for 80 ms: Down x7 at the default 200 ms went elsewhere uncapped.
- **Xbox LIVE > New Account (2026-12-15, the user's request):** the game writes a launch
  data page (type 1, `\Device\CdRom0;dashupdate.xbe`, reason word 7) and calls
  `HalReturnToFirmware` routine 2. `dashupdate.xbe` is not recompiled, so the process
  exited. `ddr_new_account_install` (`src/main.c`) puts a `dashupdate.xbe=` entry first in
  `RECOMP_LAUNCH_MAP`: `new_account_app` (`RECOMP_NEW_ACCOUNT_APP`; relative to the exe;
  `|<folder>` optional, else the game folder) or, by default, this exe, so the game
  reboots. A user's own `dashupdate.xbe=` entry in `launch_map` wins. The launched program
  gets `RECOMP_LAUNCH_DATA`, `RECOMP_GAME_DIR` and `RECOMP_RETURN_TO`. A boot handed a page
  naming `dashupdate.xbe` drops it. Same code in Ultramix 1. Also set from the in-game
  menu (Emulation tab, a text field: recompose call `recomp_menu_add_title_text_option`,
  applied from the next New Account) and the launcher ("Choose a program..." / "Restart
  the game instead", writing `titles/4B4E0021.conf`). Not built or played.
- **Presets tab (2026-12-15, the user's request, in the patch):** the presets moved from the
  top of the Emulation tab to their own first tab, as in shrek-recomp's menu
  (`tab_presets`, `tab_list` in `hle_menu.cpp`; LB/RB follow the list). Same in Ultramix 1.
- **Audit, 2026-12-16 (the user asked for remaining bugs and speedups; nothing changed in code):**
  - The four bug videos in the project files (combo, input, stutter, text transition) were all handled in earlier work, above.
  - Runtime logs `build/Release/logs` up to 2026-12-16: no crash (the last one ends with the window closed), no failed draws or textures.
    Only `[UNIMPL] in al, dx` (48x), `out dx, al`, `wbinvd` in the D3D section at boot, run as no-ops.
  - Candidates found then, all done the same day (next bullet): held-button repeats, `both_buttons` beyond controller 1, the ABI
    reports, one host draw per inline Begin/End, clang-cl. Left: movie decoding on its own thread.
- **Small bugs, merged draws, Clang (2026-12-16, the user asked for all three; uncommitted):**
  - Held-button repeats: the table at `0x0027AE08` (first wait, repeat in ms: 300/30, 400/60, 500/150, 750/300; read by
    `sub_00046930` and six like it) ran on the ms clock, so above 60 fps waits were not rounded up to a frame. `repeat_waits()`
    (start of `sub_0001A8F0`) replaces it with whole 60 Hz frames less 1 ms. Edit Mode, Down held: 60.3-60.5 ms a step uncapped
    before, 65.2 after, 66.7 at 60 fps both times. The song wheel uses 500/150, exactly nine frames, and was never off.
  - `second_button(p)` reads the game's own pad records (`0x0028DD00 + 0xBC*port`: +0 buttons, +2 analog, +0xB8 type, 2 is a dance
    pad) for each human player's port(s), not port 0. Four arrows: the player's own port; eight: by the double setting
    `[0x27B23A]` (0: the two ports at `0x0027BBD0 + 16*p`; 2: the player's own; others: the two buttons are different arrows, so
    nothing is added). Up held, Y tapped, up notes hit: controller 1 8/10 (before 6/6), controller 2 12/15 (before 0/7), two players
    at once 4/4 each, Double 3/3.
  - ABI reports, ten: `0015DAA0`/`0015DADB` (SEH prolog/epilog), `0015E1B0` (EH prolog), `0015CCB0` (chkstk), `00168450` (64-bit
    divide with remainder in ebx:ecx), `00160338`/`001684E8`/`00168590` (x87 math helpers) keep the registers they are meant to
    change; `0017814A`/`00178776` (XMV): `sub_00177E90` stores 2 bytes below its array, over their saved edi/esi, on the console too.
    No lift bug. A song and the Challenge Mode menus under the check gave these ten and no others.
  - Merged draws and clang-cl: see "Merged menu draws and Clang" under the performance notes.
- Run one test at a time: of four started together, only the first reached a song.
- Test runs need `RECOMP_WELCOME=0`, or the first-start welcome holds the game.
  Use `RECOMP_DISPLAY_CONFIG=<file>` to keep the user's settings untouched.
- Running the game creates `CACHE/`, `TDATA/` and `UDATA/` in `game/`, even with
  `RECOMP_SAVE_DIR` set.

---

## 1. Project architecture

### recompose: generic, shared by every title

| Part | Where in recompose | Role |
|---|---|---|
| Driver | `scripts/recompile.py` | Runs the four stages in order |
| 1 parse | `tools/xbe_parser` | Header, sections, libraries, kernel imports → analysis JSON |
| 2 disasm | `tools/disasm` | Capstone disassembly, function discovery, xrefs, strings |
| 3 identify | `tools/func_id` | Classifies functions: CRT, RenderWare, game |
| 4 lift | `tools/recomp` | x86 → C, dispatch table, XDK replacement thunks |
| XDK naming | `tools/xdk_symbols`, `tools/xdk_port_symbols` | Names statically linked XDK functions |
| Disc | `tools/xiso` | Lists and extracts disc images |
| Bring-up | `tools/kernel_audit`, `tools/seed_from_log`, `tools/recomp/icall_feedback.py`, `scripts/run_and_report.py`, `scripts/section_calls.py` | Kernel coverage, seeds from runs, reports |
| Runtime headers | `templates/runtime/` | Register model, memory and indirect-call macros. Copied into our `gen/` by every lift |
| Project template | `templates/new-game/` | The starting point for this repository |
| C runtime | `src/` | See below |

Runtime libraries in `src/`, all linked through the `xboxrecomp` CMake target:

- `kernel`: Xbox kernel ordinals, memory layout, files, threads.
- `hle`: XDK functions replaced **by name** (D3D8, DirectSound, XAPI input, XMV).
- `d3d`: the renderer. One D3D8 device over `rhi.h`, with D3D11, Vulkan and Metal backends.
- `audio`, `apu`, `nv2a`, `usb`: audio and hardware models.
- `input`, `host`, `platform`, `config`, `video`, `net`, `launcher`: host side.

How the halves meet: `tools.xdk_symbols` gives names to addresses. The lift
then replaces each named function that has an `HLE_EXPORT(Name)` in `src/hle`
with a thunk in `recomp_hle.c`. Without the symbols file, nothing is replaced by name.

### This repository: title-specific (layout)

```
ddr-ultramix2-recomp/
├── CLAUDE.md
├── .gitignore              from templates/new-game, plus the lines in section 3
├── CMakeLists.txt          from templates/new-game
├── src/
│   ├── main.c              from templates/new-game: entry point and game folder
│   ├── recomp_manual.c     from templates/new-game: our overrides and hooks
│   ├── step_log.c          step logs, replay and test steps
│   └── recomp/gen/         GENERATED by the lift. Never edit or commit
├── config/
│   ├── seeds/<TITLEID>.json
│   ├── sections/<TITLEID>.json
│   ├── xbe_patches/<TITLEID>.json
│   └── extra_symbols/<TITLEID>.json
├── recompose/              the toolkit, pinned. Ignored by git
├── rom/*.iso               never read or commit
├── game/                   extracted disc, analysis and symbols JSON. Never commit
└── build/                  CMake tree. Never commit
    ├── _pipeline/          --work-dir: disasm/, func_id/, recomp/
    └── xbsdb/              XbSymbolDatabase build
```

`<TITLEID>` is eight uppercase hex digits without `0x`. Config files are
optional; create one only when there is something to put in it.

### Where recompose expects title data inside itself

| recompose convention | Used by | How we keep it here |
|---|---|---|
| `config/seeds/<TITLEID>.json` | `recompile.py` reads, `seed_from_log` writes | `--project "$T"` makes `recompile.py` prefer our `config/seeds/`. Always give `seed_from_log` `--seeds`. |
| `config/sections/<TITLEID>.json` | `recompile.py` | Same `--project` lookup |
| `config/xbe_patches/<TITLEID>.json` | `recompile.py` | Same `--project` lookup, or `--xbe-patches FILE` |
| `config/extra_symbols/<TITLEID>.json` | `xdk_symbols` reads, `xdk_port_symbols` writes | **⚠ `--project` does not cover this.** Pass `--extra` to `xdk_symbols`. Run `xdk_port_symbols` only with `--dry-run`. |
| `titles/<name>/` and `games/<title>/` | `new_title.py`, `regen_title_main.py`, README quick start | **⚠ Do not run those scripts**: they write into `recompose/titles/`. Copy the template here and edit `main.c` by hand. |
| `tools/*/output/` | Every stage without `--work-dir` | Always pass `--work-dir`. Two titles both named `default.xbe` otherwise overwrite each other. |
| `tools/abi_analysis/output/` | The lift, even with `--work-dir` | See the ABI note in 2.4 |
| `tools/recomp/output/icall_*.json` | `icall_feedback` | Pass `--db` and `--sites-db` |
| `third_party/XbSymbolDatabase/build/` | `xdk_symbols` looks for its CLI there | Build into our `build/xbsdb`, set `XBSDB_CLI` |

If our seeds, sections or patches file is missing, `recompile.py` falls back to
recompose's file for the same title ID. `xdk_symbols --extra` does the same when
the path does not exist. So a mistyped path is silent: check the printed file names.

---

## 2. Exact pipeline and commands

### 2.0 Setup for every command

Run the tools **from the recompose root** (they are `tools.*` packages) and pass
**absolute paths**. `recompile.py` starts each stage with recompose as its
working directory and does not resolve `--seeds`, `--gen-dir` or `--hle-symbols`.

```powershell
$T = "C:\path\to\ddr-ultramix2-recomp"         # this repository
$R = "$T\recompose"
$iso = (Get-ChildItem "$T\rom\*.iso").FullName      # the disc image keeps its own name
$env:PYTHONDONTWRITEBYTECODE = "1"     # no __pycache__ inside recompose
Set-Location $R
```

On macOS and Linux set `T` and `R` the same way, use `python3` for `py -3`, and
use `/` in paths. The tools and flags are the same.

**Requirements**

| | Windows | macOS (Apple Silicon) | Linux (x86-64) |
|---|---|---|---|
| Python | 3.10+ with `capstone` | same | same, usually in a venv |
| CMake | 3.20+ | 3.20+ | 3.20+ |
| Compiler | Visual Studio, C++ desktop workload; its Clang components if wanted (faster game) | clang, with Ninja | clang (GCC works, about 3x slower on lifted code) |
| Graphics | Nothing extra for D3D11 | Vulkan SDK (loader, MoltenVK, DXC) | Vulkan loader and driver (Mesa), DXC |

```powershell
py -3 -m pip install capstone
```

Linux packages: `bash tools/linux/install_deps.sh` (uses sudo).

**This machine:** Python 3.14.6 with capstone 5.0.7. Visual Studio Build Tools
2026 (generator `Visual Studio 18 2026`) with its Clang 20.1.8 (`-T ClangCL`). Its CMake
4.2.3 is not on `PATH`. No Ninja or Vulkan SDK.

```powershell
$cmake = "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
```

**Submodules.** This writes into the recompose checkout, so ask first. In
`recompose/` all of these are already initialised.

```powershell
git -C $R submodule update --init --depth 1 third_party/XbSymbolDatabase third_party/SDL third_party/libsamplerate third_party/Vulkan-Headers third_party/volk third_party/VulkanMemoryAllocator third_party/miniupnp
```

- `XbSymbolDatabase` is for 2.3, `libsamplerate` is required by the build, and
  `SDL` falls back to an installed SDL3.
- The three Vulkan ones are needed only for Vulkan. `miniupnp` is optional.
- `Cxbx-Reloaded`, `xemu` and `nxdk` are not needed.

### 2.1 Extract the disc (`tools.xiso`) [ran]

```powershell
py -3 -m tools.xiso ls $iso
py -3 -m tools.xiso unpack $iso -o "$T\game"
```

Also available: `get ISO NAME -o OUT` for one file. The result must have
`game\default.xbe`.

### 2.2 Title ID, XDK versions, entry point (`tools.xbe_parser`) [ran]

```powershell
py -3 -m tools.xbe_parser "$T\game\default.xbe" | Select-String "Title ID|Entry Point|^  \w+ +\d+\.\d+\.\d+ "
py -3 -m tools.xbe_parser "$T\game\default.xbe" --quiet --json "$T\game\default_analysis.json"
```

Other flag: `--extract-sections DIR`. The filter matters: the full report also
prints the certificate's keys.

**⚠** The JSON's `xdk_version` is only the build of the *first* library. Read
the Libraries list for D3D8, DSOUND and XAPILIB, which can differ. A library
named `D3D8LTCG` means a link-time-optimised D3D8.

### 2.3 Name the XDK functions

**Build the XbSymbolDatabase CLI once [ran]**, outside recompose:

```powershell
& $cmake -S "$R\third_party\XbSymbolDatabase" -B "$T\build\xbsdb" -DXBSDB_BUILD_UNITTEST=OFF
& $cmake --build "$T\build\xbsdb" --config Release
$env:XBSDB_CLI = "$T\build\xbsdb\projects\cli\Release\XbSymbolDatabaseCLI.exe"
```

`XBSDB_BUILD_UNITTEST=OFF` is our addition. recompose's command leaves it on,
and the configure step then downloads xxHash from GitHub. With Ninja or
Makefiles, add `-DCMAKE_BUILD_TYPE=Release`; the CLI's folder may differ, so
search `build/xbsdb` for `XbSymbolDatabaseCLI`.

**Run `tools.xdk_symbols` [ran]** before the lift:

```powershell
py -3 -m tools.xdk_symbols "$T\game\default.xbe" --extra "$T\config\extra_symbols\4B4E0021.json"
```

- Leave out `--extra` until that file exists.
- Output: `game\default_xdk_symbols.json`, which `recompile.py` finds by itself.
  `--out FILE` moves it, and the lift then needs `--hle-symbols FILE`.
- The CLI is looked up from `--cli`, then `XBSDB_CLI`, then recompose's own build folder.
- The database covers XDK 3911 to 5849: D3D8, DirectSound and XAPI. It does not
  cover XMV (video) or networking.

**Fill gaps with `tools.xdk_port_symbols`.** It copies names from another title
built with the same XDK, by unique byte match inside the library's section. The
source XBE needs its own `_xdk_symbols.json` beside it. Ultramix 1 is XDK
5659, not 5849, but its XMV section has the same code (section 4). The tool compares
raw bytes, addresses included, so it may still miss functions there.

```powershell
py -3 -m tools.xdk_port_symbols --from "<other game>\default.xbe" --to "$T\game\default.xbe" --library XMV --dry-run
```

**⚠ Always use `--dry-run`**, then copy the printed `+ name 0xADDRESS` lines by hand:

- It has no output flag and writes to `recompose/config/extra_symbols/`.
- It writes a bare JSON list, but `xdk_symbols` reads an object with a `symbols`
  key, so the file it writes makes `xdk_symbols` fail.

Our file's format (`address` is a decimal integer; values here are placeholders):

```json
{
  "_title": "name (0x<TITLEID>), XDK <build>",
  "symbols": [
    {"name": "XMVPlaybackCreate", "address": 69632, "library": "XMV", "kind": "function",
     "call": "stdcall", "stack_bytes": 12, "_note": "0x00011000: how it was found"}
  ]
}
```

With no second title, `scripts/section_calls.py` lists the calls that cross into
a library section, for naming by hand. Then re-run `xdk_symbols` and `--from lift`.

### 2.4 Parse → disasm → identify → lift (`scripts/recompile.py`) [ran]

Create the project files (2.6) first, so that `recomp_manual.c` is seen.

```powershell
py -3 scripts/recompile.py "$T\game\default.xbe" --work-dir "$T\build\_pipeline" --project "$T" --game-name "DDR Ultramix 2" --dry-run
py -3 scripts/recompile.py "$T\game\default.xbe" --work-dir "$T\build\_pipeline" --project "$T" --game-name "DDR Ultramix 2"
```

The dry run prints each stage's command. Check that every path is in this repository.

| Flag | Meaning |
|---|---|
| `--work-dir DIR` | This title's stage outputs. **Always pass it.** |
| `--project DIR` | Generated C goes to `DIR/src/recomp/gen`, functions defined in `DIR/src/recomp_manual.c` are not generated, and `DIR/config/` is preferred. **Always pass it.** |
| `--from STAGE` | Run from `parse`, `disasm`, `identify` or `lift` to the end. Restarts at `parse` if the XBE or patches changed. |
| `--only STAGE` | Run one stage. Stops with an error if the XBE changed. |
| `--all` | Also lift CRT and XDK code. The default is `--game-only`. |
| `--seeds FILE`, `--no-seeds` | Override or ignore the seed file |
| `--xbe-patches FILE`, `--no-xbe-patches` | Override or ignore the patch file |
| `--hle-symbols FILE` | Symbols JSON that is not beside the XBE |
| `--jobs N`, `--split-cost N`, `-v` | Lift processes, size of generated files, verbose |

| After changing | Re-run with |
|---|---|
| Seeds or section overrides | `--from disasm` |
| Extra symbols (after `xdk_symbols`), or which functions `recomp_manual.c` defines | `--from lift` |
| XBE patches | No `--from`: the whole pipeline |
| Only the body of an existing override | Nothing: just rebuild |

Use `--all` only for a concrete reason, such as a needed library function that
`--game-only` left out. Keep passing it on later lifts, or they go back to game-only.

**⚠ Do not use `--text-only`.** GETTING_STARTED.md and INSTRUCTIONS.md show it
for `tools.disasm`. `recompile.py` explains that it truncates functions in the
library sections.

**⚠ ABI analysis is not part of `recompile.py`.** GETTING_STARTED.md says not to
skip `tools.abi_analysis`, but the driver neither runs it nor has a flag for its
output. The lift warns `abi not found` and loads 0 ABI entries. In the current
code that data affects only comments, the optional `--header` output, and whether
some functions without a prologue inherit the caller's `ebp`. Treat the warning
as expected. To try the data on a frame bug **[ran]**:

```powershell
py -3 -m tools.abi_analysis "$T\game\default.xbe" --disasm-dir "$T\build\_pipeline\disasm" --func-id-dir "$T\build\_pipeline\func_id" --output-dir "$T\build\_pipeline\abi"
```

Then run the `tools.recomp` command from `--dry-run --only lift` by hand, with
its paths quoted and `--abi-dir "$T\build\_pipeline\abi"` added.

### 2.5 Kernel coverage (`tools.kernel_audit.coverage`) [ran]

```powershell
py -3 -m tools.kernel_audit.coverage "$T\game\default_analysis.json" --list
```

It compares the title's imports with `src/kernel/kernel_bridge.c` in the
recompose you run it from, so use the checkout you build with. Unhandled imports are sorted into:

- **A**: an `xbox_*` function exists but has no bridge wrapper. Not mechanical:
  check who owns allocations and whether pointers are guest addresses.
- **B**: a data export. Needs a value, not a function.
- **C**: no implementation.

It also lists unhandled imports with no argument size: those leak guest stack on
every call. An import listed here is not necessarily ever called. `--list` adds
the handled ones.

### 2.6 Create the project files (done 2026-12-09)

Copy `CMakeLists.txt`, `.gitignore` and `src/` from `$R\templates\new-game`, then edit:

- **`CMakeLists.txt`**: `project(ddr_ultramix2_recomp C CXX)`. Keep `CXX`: the
  renderer has C++ in it. **⚠** README.md and GETTING_STARTED.md show `C` only.
  The template's `XBOXRECOMP_DIR` default is `../xboxrecomp`; ours is `recompose/`.
- **`src/main.c`**: replace `YOUR_GAME_NAME` and set:

  ```c
  #define YOUR_GAME_ENTRY_POINT   0x0010FBB3   /* from 2.2 */
  #define YOUR_GAME_XBE_PATH      "..\\..\\game\\default.xbe"
  #define YOUR_GAME_DIR           "..\\..\\game"
  #define YOUR_GAME_XBE_NAME      "default.xbe"
  ```

The game folder is found relative to the **executable**: `RECOMP_GAME_DIR` if
set, then `<exe dir>\game`, then `<exe dir>\YOUR_GAME_DIR`, then the same with
one `..\` removed. `..\\..\\game` therefore works for `build\Release\` (Visual
Studio) and `build\` (Ninja). Keep the backslashes: the runtime converts them.

### 2.7 Configure and build

Build **this** project. Building recompose itself gives libraries, not the game.
Our CMake adds recompose as a subdirectory, with its output in our `build/`.

**Windows [ran]:**

```powershell
& $cmake -S $T -B "$T\build" -G "Visual Studio 18 2026" -A x64 -T ClangCL "-DXBOXRECOMP_DIR=$R" -DRECOMP_ABI_CHECK=ON   # without -T: MSVC
& $cmake --build "$T\build" --config Release
```

Output:
`build\Release\ddr_ultramix2_recomp.exe`. For Visual Studio 2022 use
`-G "Visual Studio 17 2022"`.

**macOS** (not run; needs the Vulkan SDK system-wide or `VULKAN_SDK` set):

```bash
cmake -S "$T" -B "$T/build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DXBOXRECOMP_DIR="$R" -DRECOMP_ABI_CHECK=ON
cmake --build "$T/build"
```

**Linux** (not run):

```bash
CC=clang CXX=clang++ cmake -S "$T" -B "$T/build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DXBOXRECOMP_DIR="$R" -DRECOMP_ABI_CHECK=ON
cmake --build "$T/build"
```

**CMake options**

| Option | Meaning |
|---|---|
| `XBOXRECOMP_DIR` | The recompose checkout |
| `RECOMP_ABI_CHECK` | Checks saved registers and the stack after every call. Default OFF. Use ON until the title boots. |
| `XBOXRECOMP_VULKAN` | Builds the Vulkan backend. Defaults to ON when the three Vulkan submodules and DXC's `dxcapi.h` are found. |
| `XBOXRECOMP_METAL` | macOS only. Defaults to ON when Vulkan is on and the SDK has SPIRV-Cross. |
| `XBOXRECOMP_DXC_INCLUDE` | Folder holding `dxcapi.h`, searched first |
| `XBOXRECOMP_FFMPEG_DIR` | FFmpeg build for recompose's XMV player. Without its headers that player is compiled out. |
| `XBOXRECOMP_LIFTED_OPT` | Optimisation level for lifted code, not on MSVC |
| `XBOXRECOMP_GENERATED_WARNINGS` | Shows warnings in lifted code |
| `XBOXRECOMP_PREBUILT` | Uses a runtime built once with `--target xboxrecomp_engine` |

These are cached: pass them again, or use a new build folder, to change them.

**Choosing the renderer at run time:** `RECOMP_D3D8_BACKEND`, or `renderer = ...`
in the settings file.

| Host | Default | Others |
|---|---|---|
| Windows | `d3d11` (always built) | `vulkan`, if built |
| macOS | `metal` if built, else `vulkan` | `moltenvk`, when Metal is built |
| Linux | `vulkan` | None. Without it the build has no renderer, only a CMake warning. |

**⚠ Where the graphics docs are wrong or unclear**

- **macOS:** README.md and GETTING_STARTED.md say it runs Vulkan on MoltenVK.
  `src/d3d/rhi.c` uses Metal whenever Metal was built, and ignores `vulkan` there.
- **Vulkan on Windows:** README.md says the Vulkan SDK provides DXC. CMake on
  Windows looks only in `XBOXRECOMP_DXC_INCLUDE` and `recompose/third_party/dxc/inc`,
  never in `VULKAN_SDK`. With DXC elsewhere, `dxcompiler.dll` must also be beside
  the executable or on `PATH`.
- **This machine:** our `recompose/` now has DXC, so it builds Vulkan as well (2026-12-16). The
  reference checkout has one in `third_party/dxc`, which turns Vulkan on.
- **Linux DXC:** `tools/linux/fetch_dxc.sh` installs into `recompose/third_party/dxc`,
  so ask first. The alternative is DXC elsewhere and
  `-DXBOXRECOMP_DXC_INCLUDE=<prefix>/include/dxc`.
- **Linux status:** README.md says no title has been run there. GETTING_STARTED.md
  says TimeSplitters 2 runs. Unresolved.

### 2.8 Run, then feed the run back

```powershell
py -3 scripts/run_and_report.py "$T\build\Release\ddr_ultramix2_recomp.exe" --out-dir "$T\build\runs"
py -3 -m tools.seed_from_log "$T\build\runs\<run>.err" "$T\game\default.xbe" --functions "$T\build\_pipeline\disasm\functions.json" --seeds "$T\config\seeds\4B4E0021.json" --dry-run
```

- Running opens a window, plays sound and writes saves. For scripted runs set
  `RECOMP_SAVE_DIR` to a new folder, `RECOMP_MUTE=1` and `RECOMP_WINDOW_BACKGROUND=1`.
- Review the candidates, drop `--dry-run`, then `--from disasm` and rebuild.
- A program that makes a few kernel calls and exits cleanly has usually missed a
  thread start routine, which this step finds.
- Seed unresolved **calls**, not **jumps**. A jump target is often inside a
  function, and seeding it splits that function.
- **⚠** INSTRUCTIONS.md passes `--seeds config/seed_functions.json`.
  `recompile.py` ignores that old file.

---

### Performance in a song (2026-12-10, the user's question after an xemu video that stuttered with the movie and dancer)

Scripted song with the background movie (30 pictures a second), D3D11, temporary frame timer in `sub_0001A8F0` (removed):
- 60 fps cap: 100 s of play, every frame 16.6-18.4 ms, none over 20 ms. Only loading frames are long (song load ~130 ms).
- Uncapped: mean 0.9 ms a frame, p99 ~3 ms, max 8-14 ms. A frame that decodes a movie picture takes ~2.6 ms against ~1.0 ms; most frames over 4 ms are not movie frames (driver and present).
- Profile (`RECOMP_SAMPLE=1000`, main thread): `d3d8_shaders_prepare_draw` 9.8%, `level0_checksum` 5% (texture change check, mostly the movie texture), `level0_key` 4% (texture replacement hashing every movie upload although `textures/4B4E0021/load` has no packs), `hle_d3d8_push_constants_sync` 4%, driver present ~6%.
- **recompose change (the user approved it, 2026-12-10; in the patch):** `d3d8_texreplace_level0` skips `level0_key` while no pack has a picture (`g_index_count` 0) and dumping is off; `apply_all` hashes those textures if a rescan finds one. After: `level0_key` gone from the profile, no crash in 115 s. Uncapped song 920 fps against 1,002 before (45-110 s means, one run each): within run-to-run noise, no measurable gain.

Music select screen (user report 2026-12-12: about 295 fps uncapped there):
- Scripted (`10000:start,16000:start,19000:a,22000:a,25000:a`, cap off): about 290 fps from 27 s. About 560 inline Begin/End draws a frame, all fixed function.
- Profile, main thread: renderer 50% (`d3d8_shaders_prepare_draw` alone 21%), game code 28%, movie decode 13%, driver 9%. GPU 3D engine about 10% busy, so CPU bound.
- **recompose change (the user approved it, 2026-12-12; in the patch):** `d3d8_shaders.c` builds the fixed-function transform, light and pixel constant blocks in ordinary memory and copies each in whole (`cb_send`). They had been filled field by field in the mapped, write-combined buffer and read back by `|=`.
- Result (with the send-skipping withdrawn below), alternating builds: music select 293, 289 fps before; 396, 397 after. Song uncapped (50-80 s means, one run each): about 1,060 before, 1,200 after. Song frames compared side by side: the same picture (the lit dancer included).
- Measuring note: fps runs on this machine can differ by a third between sessions, so compare builds in alternating runs (`work\run.ps1 -Exe`). A `getenv` in the per-draw path cost as much as the fix gained.
- **Withdrawn the same day:** sending a block only when it differed from the last one sent. It gained nothing measurable over the copy alone (387 and 385 fps), and in some runs the Challenge Mode header (top bar) and button hints (bottom bar) were missing for the whole run: 4 of 27 runs with it, 0 of 19 before the change, 0 of 26 with every block sent. Seen in dumps at 31.5 s of `10000:start,16000:start,19500:down:80,20400:down:80,21300:down:80,25000:a,28500:down:80,31000:a` (cap 60). The cause was not found; the user had played that build.
- After the withdrawal: music select 294, 291 fps (build from before the change) against 394, 405; menu text right in 14 of 14 runs; a song uncapped 1,170-1,280 fps.
- **Second recompose change (the user approved "the renderer repeat-skipping", 2026-12-12; in the patch):** `d3d8_vsh.c` remembers the hash of the last four vertex declarations (`decl_hash_of`). Each inline draw under a program sets the sixteen-register declaration and then the program's own back (`hle_d3d8.c`), and each was hashed byte by byte. Music select 427, 433 fps before; 448, 448 after (alternating, before the withdrawal above). Profile after the first change: `d3d8_vsh_set_declaration` 3.4% of the main thread.
- Tried and removed: stepping past a replaced `SetVertexData*` call's own push-buffer writes instead of walking them (`hle_d3d8_push_skip`). +12% on music select, but menu text went missing (a Challenge Mode screen lost its header and hints, the main menu its items) in the run checked. The walk there is 5% of the main thread (`hle_d3d8_push_constants_sync`).
- What is left on music select (main thread, after the first change): game code 37%, renderer about 36% (walk 8%, inline vertex copies, state checks), movie decode 13%, driver 11%.

### Merged menu draws and Clang (2026-12-16, the user asked for both)

All music select figures: uncapped, D3D11, means of 5 s at 35-40 s, builds alternating, the same session.

- **Merged draws (recompose change, in the patch):** `dev_DrawPrimitiveUP` (`d3d8_device.c`) holds a draw it has set up and adds the next ones to it while everything the set-up reads is equal by value (`merge_matches`; `d3d8_vsh_draw_key` for the program's side). `rhi.c` issues the held draw (`rhi_hold_draw`, `SETTLE`) before any other call that reaches the GPU; only binding the same textures again leaves it held. Triangle lists, strips, fans, quads and line lists; never register-combiner draws or ones that sample their own target. `RECOMP_MERGE_DRAWS=0` turns it off, `RECOMP_MERGE_STATS=1` counts.
- 82% of the user-pointer draws on music select merge (570 a frame to about 100). The menus are drawn under a vertex program as 2-triangle strips, not fixed function as written above. 484-498 fps before, 514-533 after (+8%). Renderer and driver were 7.5% of the main thread and are 4.4%; the rest is game code and the HLE's per-vertex calls.
- **Checked pixel by pixel** with a temporary build: one batch in 97 was drawn both ways, separately with the full set-up for every draw and merged, from the same starting picture, and read back. 0 of 28,200 batches differed (music select, a song, Challenge Mode), 0 of 4,800 in widescreen at 2x, 0 of 8,400 on Vulkan. Challenge Mode header and hints right in 20 of 20 runs.
- **Build cores (2026-12-16, the user's request):** `scripts/build.py` uses half the logical CPUs, the last ones, so never core 0 (`--jobs N` for another number): that many compilers and lift processes, held there by process affinity, which everything it starts inherits (`use_cores`, `parallel`; the same code as Ultramix 1's). Full clean build on an 8-core PC: 127 s, 4 compilers at most, on cores 4-7 only.
- **clang-cl:** `scripts/build.py` uses Visual Studio's Clang for a new build folder when it is installed (`--msvc` for Microsoft's). Music select 517-528 fps with MSVC, 628-646 with Clang (+22%); a song 1,300 against 1,467 (one run each).
- **`/Zc:tlsGuards-` is what makes it fast** (`CMakeLists.txt`). Without it Clang was slower than MSVC (487-500 fps) and the program 74 MB: it checks for an uninitialised thread variable before every use of `g_cpu`. Inlining limits, `/O1` and `/Ob1` made no difference to that. Found by compiling a small hand-written file against `recomp_types.h`.
- With the Visual Studio generator the program's C files take `CMAKE_CXX_FLAGS_RELEASE`, not the C flags (it links as C++): set both when trying flags, and delete the objects, or nothing changes.
- One `__try` in the runtime (`recomp_sample.c`, the profiler); clang-cl catches only faults inside calls there.
- **The finished build** (`build/Release`, Clang, every change of the day): music select 602-625 fps against 484-495 for the exe of that morning, alternating. Checked on Clang builds: five whole songs with `RECOMP_STEP_TEST=0` at cap 60, every note Perfect; Challenge Mode text right in 6 of 6 runs; a song on Vulkan drew normally; no crash. The song differs from run to run, so no chart was compared note by note with the MSVC build.
- `build/` was switched by moving `CMakeCache.txt` and `CMakeFiles` to `build/backup-2026-12-16/msvc-build/`, with an MSVC build of the same source (`ddr_ultramix2_recomp.msvc-final.exe`). That backup folder also holds the sources, patch, notes and exe from before the day's work.

### Register cache (2026-12-13, the user approved it after asking whether Shrek Extra Large's game-code speedups apply)

Shrek Extra Large (GameCube, gcn-recomp) got most of its recompiled-code speed from keeping guest registers in C locals inside each function. recompose had the same cost: `eax`..`esp` are fields of the thread-local `g_cpu`, and MSVC re-reads them after every store through a pointer.

- **recompose change (in the patch):** `tools/recomp/regcache.py`, called at the end of `translator.py`'s function emit. Each lifted function reads the registers it uses into `_rc_eax`.. at entry and `#define`s the names to them. A statement that can reach code reading `g_cpu` (a call, indirect call, kernel/HLE call, `return`, an explicit `g_eax`, any helper the runtime headers do not show to be register-free) is a barrier: registers written since the last barrier (dataflow over gotos and fall-through) are stored first, the statement runs on the globals, and all are read back after it and before any goto out of it. The back-edge check stores and reloads only on its slow path. Control running off the end stores too. Functions with setjmp are left alone. The guest memory base is copied into a local (`_rc_mo`, `XBOX_PTR` redefined per function). `recomp_types.h`: `RECOMP_BACKEDGE_PENDING()`, and the call macros' failure paths write `g_eax`. `RECOMP_LIFT_REGCACHE=0` in the lift's environment turns it off. Tests: `tools/recomp/test_regcache.py`.
- 11,402 of 11,829 lifted functions use it. `scripts/gen_xmv_fast.py` (title) now caches only MMX/XMM in a body that already caches the general registers; the first build crashed in the movie decoder without that.
- Music select uncapped, alternating: 460, 461 fps before; 508, 504 after (+10%). Lifted code 48.6% → 42.9% of the main thread. Exe 22.7 → 19.0 MB. Build of the lifted code ~3.5 min on 4 cores.
- Checked: the same song (`...,25000:a,27000:down:80,28500:a,31000:a,34000:a,37000:a`, `RECOMP_STEP_TEST=0`, cap 60) on both builds: identical notes, arrows and grades in the step logs (102 Perfect), identical results panel (max combo 104, AAA, 100,000,000). Challenge Mode menu frames identical. A song uncapped (~1,220 fps) played clean, no crash in any run. The game's clock is not deterministic, so whole-RAM comparison was not possible (lockstep needs title hooks Ultramix 2 does not have).
- Seen: `sub_0009C7E0` took ~9% more time per frame (its calls' stores and reloads cost more than the cache saves); most others got faster (`sub_00167F40` ~45% less).

### More game-code and renderer speedups (2026-12-13, the user asked for all four suggested after the register cache)

Music select uncapped, alternating with the register-cache build: 509, 488, 511 fps before; 543, 534, 559 after (+8%; about +18% over the build before the register cache, 460).

- **Vector registers in locals (in the patch):** `regcache.py` caches `xmm0-7` (`RecompXmm`) and `mm0-7` (`RecompMmx`) like the general registers. A lane store (`xmm0.f[0] = ...`) counts as a write. Static helpers a runtime generator macro writes (`RECOMP_MMX_BINOP(MMX_PADDD, ...)` and kin) are read as pure, or every MMX op in the movie IDCT was a barrier. `gen_xmv_fast.py` caches only registers the lift did not already. Alone about +7%. `sub_0009C7E0`, which the first cache had made ~9% slower, now takes half the time it did originally.
- **Tried and left off:** caching a vector register only where the function names it more often than it has barriers (`RECOMP_LIFT_REGCACHE_SIMD_RATIO=1`): 527 against 536 fps.
- **Guarded indirect calls (in the patch):** `lifter.py` now guards every recorded target it translated (up to six) and leaves the rest to the dispatch, instead of guarding a site only when all its targets are translated and at most four. Recorded with a feedback build (`build_fb`, configured with `/DRECOMP_ICALL_FEEDBACK` in C and C++ flags; run it, close the window so it dumps `icall_targets.dump` and `icall_sites.dump` in `build/Release`, then `py -3 -m tools.recomp.icall_feedback --db build/_pipeline/recomp/icall_targets.json merge build/Release/icall_targets.dump --sites-db build/_pipeline/recomp/icall_sites.json`). A song and the Challenge Mode menus gave 433 sites. No measurable gain: `recomp_lookup` is already a flat table (~1% of the main thread), and the lookups left come from sites the recording does not cover (indirect tail jumps are not recorded). A lift without the file is the same as before.
- **Texture checksum (in the patch):** `level0_checksum` in `hle_d3d8_texture.c` runs four hash chains over interleaved words instead of one. 232 → 63 samples (1.6% → 0.4% of the main thread). Its values are only compared with themselves.
- **Not changed:** the push-buffer walk (`hle_d3d8_push_constants_sync`, ~5%). The sampler gives no per-line costs, nothing in it stood out as wasted, and the last shortcut tried there hid menu text.
- **Checked:** songs at cap 60 with `RECOMP_STEP_TEST=0` all Perfect (63/63 and 60/60 judged notes); the same chart on both builds gave identical notes, arrows and grades over the part both played (song choice from the scripted menu input varies between runs now, on both builds); Challenge Mode menu frames match apart from the animated background; an uncapped song all Perfect; no crashes.


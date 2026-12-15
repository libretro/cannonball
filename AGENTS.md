# AGENTS.md

## Project

Cannonball is the OutRun engine (a C port of djyt/cannonball) as a libretro
core. It reimplements the arcade's 68000 game code, so "correct" means "what
the arcade does".

- Code is C89 (built as gnu89) and must compile with MSVC. New files are `.c`,
  never `.cpp`. Declarations go at the top of a block.
- Follow the surrounding code. Name variables and struct fields after what
  they hold; no bare generic names (a field called `small` broke an MSVC build).
- Keep comments short. Prefer the smallest change that solves the task.

## Pacing

libretro drives the core: `retro_run` is the only clock.

- No wall clocks (`time()`, `clock()`, timers), no sleeping, no threads,
  locks or semaphores.
- No libc `rand()`: its state is shared with the frontend. Use the engine's
  own generators in `outils.c` (`outils_random`, `outils_entropy_get`).
- No allocation during play: allocate at load or when the frame rate changes.
- Memory the engine reads must be initialised (a `malloc`'d SegaPCM table
  once made the audio differ from run to run).

## Frame rates

The game logic always runs at 30 Hz, as on the arcade. `retro_run` picks the
logic frames with an accumulator (`cannonball_tick_acc`: +30 per frame, one
update per `config.fps`), so any rate works, including non-multiples of 30.

- Low (30), Original (60/30) and Smooth (60) must keep their behaviour
  exactly.
- Above 60 fps, a logic update runs exactly what Low (30) runs (`Outrun_tick`
  sets `config.fps` to 30 for it). The engine state after it is saved in
  `outrun_hifps_state`.
- Every frame, update frames included, draws a prediction
  (`outrun.predict_frame`): it starts again from the saved state and moves
  everything on once, by the time since the update (`Outrun_predict_share`,
  `Outrun_predict_speed`). Nothing may be shown later than Low (30) shows it,
  and everything on screen (road, road stripes, hills, sprites, the distant
  landscape tilemaps) must move on every frame. Count it: road RAM and the picture must change on (nearly)
  every frame at speed.
- The road is drawn through a four-buffer pipeline in `oroad.road_y` (what a
  road tick computes is drawn three road ticks later). The updates keep
  their own pipeline; the frames run another at the frame rate
  (`outrun_hifps_road`, parked while an update runs and in save states).
- Anything an update changes (coins, the timer toggle) must happen before
  `Outrun_hifps_save()`, or the next frame's restore throws it away. Input
  handled outside `Outrun_tick` runs after `Outrun_hifps_undo()`.
- A predicted frame must not change the game: no scenery or traffic
  spawning, no sounds, no input, no palette or tilemap setup. Anything it
  writes must be in `outrun_hifps_state`, or be scratch that is filled before
  it is read. A new engine global means a new entry there, and in the save
  states.

## Save states

`src/main/libretro/savestate.c` walks the machine state once for size, save
and load: game RAM, video RAM and the sound chips, not data decoded from the
ROMs. Pointers, function pointers included, are stored as indices so a state
loads in another session, process or library copy. States save and load in
the menu and in game, and load straight after the content loads, before any
frame: run-ahead's second instance and a frontend's load at start do that.
Saving above 60 fps stores the last logic update, not a prediction. Test a
change by saving in one process and loading in a fresh one (also straight
after the content loads, and in the menu), and by saving and loading every
frame: the run must not change. In RetroArch, run-ahead with and without the
second instance must show the frame the plain run shows that many frames
later.

## Arcade behaviour

- Reproduce the 68000's 32-bit wraparound with unsigned arithmetic, not
  signed overflow.
- Where the original reads outside a table, read what the arcade's RAM holds
  there explicitly (see the traffic incline in `otraffic.c`), never out of
  bounds.

## Copies

Remove a copy wherever one can be removed. Audio is mixed in place in the
PCM chip's buffer and video is converted in place before `video_cb`; keep it
that way.

## libretro-common

`deps/libretro-common` must be identical to RetroArch's. Change RetroArch's
copy first, then resync. Keep only the files the core builds and the headers
they include (all platforms), plus the MSVC compat headers.

## Building

The Makefile tracks header dependencies; still do a clean build after
changing a struct if objects came from another branch. The core needs no
system packages.

## Verifying

The ROMs cannot go into the repository or CI. Test with a headless frontend
that loads the OutRun Revision B set, drives input per logic update and plays
for minutes, not seconds (the attract AI with "force AI" and Faster Car
reaches every stage, the goal and the high score table):

- At every rate above 60, the saved state at each update must equal Low (30).
- Coin taps shorter than an update, between updates, must count at every
  rate.
- Low (30), Original and Smooth (60) must match the previous build frame for
  frame, audio included.
- Run UBSan and valgrind over the same play.

Deliver patches as `git format-patch` mailbox files.

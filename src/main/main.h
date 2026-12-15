#pragma once
#ifdef __cplusplus
extern "C" {
#endif


#include "globals.h"

#include "libretro/audio.h"

extern Audio cannonball_audio;

/* Frame counter */
extern int cannonball_frame;

/* Tick Logic. Used when running at non-standard > 30 fps */
extern bool cannonball_tick_frame;

/* Frames rendered for the current 30 Hz logic update, and which of them
 * this is (1 on the logic frame). Not always fps / 30, e.g. at 440 fps. */
extern int cannonball_tick_frames;
extern int cannonball_tick_index;

/* FPS Counter */
extern int cannonball_fps_counter;

/* Engine Master State */
extern int cannonball_state;

/* Video geometry/timing refresh (defined in libretro/main.cpp) */
void update_geometry(void);
void update_timing(void);

enum
{
    STATE_BOOT,
    STATE_INIT_MENU,
    STATE_MENU,
    STATE_INIT_GAME,
    STATE_GAME,
    STATE_QUIT
};

#ifdef __cplusplus
}
#endif

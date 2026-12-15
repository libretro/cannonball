/***************************************************************************
    Save states.

    One walk over the machine state serves three jobs: measuring the size,
    saving into the frontend's buffer and loading from it. Game RAM, video
    RAM and the sound chips are saved, not data decoded from the ROMs.
    Pointers are stored as indices so states load in another session.
***************************************************************************/

#include <string.h>

#include "main.h"
#include "video.h"
#include "trackloader.h"
#include "roms.h"
#include "frontend/config.h"
#include "frontend/menu.h"
#include "frontend/ttrial.h"
#include "hwvideo/hwtiles.h"
#include "hwvideo/hwsprites.h"
#include "hwvideo/hwroad.h"
#include "hwaudio/segapcm.h"
#include "hwaudio/ym2151.h"
#include "engine/outrun.h"
#include "engine/oanimseq.h"
#include "engine/oattractai.h"
#include "engine/obonus.h"
#include "engine/ocrash.h"
#include "engine/oferrari.h"
#include "engine/ohiscore.h"
#include "engine/ohud.h"
#include "engine/oinitengine.h"
#include "engine/oinputs.h"
#include "engine/olevelobjs.h"
#include "engine/ologo.h"
#include "engine/omap.h"
#include "engine/omusic.h"
#include "engine/ooutputs.h"
#include "engine/opalette.h"
#include "engine/oroad.h"
#include "engine/osmoke.h"
#include "engine/osprites.h"
#include "engine/ostats.h"
#include "engine/otiles.h"
#include "engine/otraffic.h"
#include "engine/outils.h"
#include "engine/audio/osound.h"
#include "engine/audio/osoundint.h"
#include "libretro/input.h"
#include "libretro/savestate.h"

#define SAVESTATE_MAGIC   0x53534243 /* "CBSS" */
#define SAVESTATE_VERSION 3 /* 1: no session section, saved in game only; 2: no frames' road pipeline */

enum { SAVESTATE_SIZE, SAVESTATE_SAVE, SAVESTATE_LOAD };

typedef struct savestate_io
{
    uint8_t* data;
    size_t   size;
    size_t   pos;
    int      mode;
    bool     ok;
    uint32_t version;    /* of the state being sized or loaded */
    uint8_t  has_update; /* a logic update has run (for prediction above 60 fps) */
} savestate_io;

static void savestate_bytes(savestate_io* io, void* p, size_t n)
{
    if (!io->ok)
        return;
    if (io->mode != SAVESTATE_SIZE)
    {
        if (io->pos + n > io->size)
        {
            io->ok = false;
            return;
        }
        if (io->mode == SAVESTATE_SAVE)
            memcpy(io->data + io->pos, p, n);
        else
            memcpy(p, io->data + io->pos, n);
    }
    io->pos += n;
}

static void savestate_u32(savestate_io* io, uint32_t* v)
{
    savestate_bytes(io, v, sizeof(*v));
}

/* A sprite pointer, as an index into the jump table (0xFFFF: none) */
static void savestate_entry(savestate_io* io, oentry** p)
{
    uint16_t index = 0xFFFF;
    if (io->mode == SAVESTATE_SAVE && *p)
        index = (uint16_t)(*p - osprites.jump_table);
    savestate_bytes(io, &index, sizeof(index));
    if (io->mode == SAVESTATE_LOAD)
    {
        if (index == 0xFFFF)
            *p = NULL;
        else if (index < JUMP_ENTRIES_TOTAL)
            *p = &osprites.jump_table[index];
        else
            io->ok = false;
    }
}

static void savestate_anim(savestate_io* io, oanimsprite* anim)
{
    savestate_entry(io, &anim->sprite);
}

/* The track loader's current level: a stage, the road split or an end */
/* section. Its other pointers are set once at load. */
enum { SAVESTATE_LEVEL_NONE, SAVESTATE_LEVEL_STAGE, SAVESTATE_LEVEL_SPLIT, SAVESTATE_LEVEL_END };

static void savestate_level_ref(Level* level, uint8_t* kind, uint8_t* index)
{
    int i;
    *kind  = SAVESTATE_LEVEL_NONE;
    *index = 0;
    for (i = 0; i < STAGES; i++)
        if (level == &trackloader.levels[i])
        {
            *kind  = SAVESTATE_LEVEL_STAGE;
            *index = (uint8_t)i;
            return;
        }
    if (level == trackloader.level_split)
        *kind = SAVESTATE_LEVEL_SPLIT;
    for (i = 0; i < 5; i++)
        if (level == &trackloader.levels_end[i])
        {
            *kind  = SAVESTATE_LEVEL_END;
            *index = (uint8_t)i;
        }
}

static Level* savestate_level_ptr(uint8_t kind, uint8_t index)
{
    switch (kind)
    {
        case SAVESTATE_LEVEL_STAGE: return index < STAGES ? &trackloader.levels[index] : NULL;
        case SAVESTATE_LEVEL_SPLIT: return trackloader.level_split;
        case SAVESTATE_LEVEL_END:   return index < 5 ? &trackloader.levels_end[index] : NULL;
    }
    return NULL;
}

static void savestate_trackloader(savestate_io* io)
{
    TrackLoader live = trackloader;
    uint8_t ref[4] = {0, 0, 0, 0};
    int i;

    if (io->mode == SAVESTATE_SAVE)
    {
        savestate_level_ref(trackloader.current_level, &ref[0], &ref[1]);
        /* The path is always the path of one of the levels */
        for (i = 0; i < STAGES; i++)
            if (trackloader.current_path == trackloader.levels[i].path)
            {
                ref[2] = SAVESTATE_LEVEL_STAGE;
                ref[3] = (uint8_t)i;
            }
        if (!ref[2] && trackloader.current_path == trackloader.level_split->path)
            ref[2] = SAVESTATE_LEVEL_SPLIT;
        if (!ref[2] && trackloader.current_path == trackloader.levels_end[0].path)
            ref[2] = SAVESTATE_LEVEL_END;
    }

    savestate_bytes(io, &trackloader, sizeof(trackloader));
    savestate_bytes(io, ref, sizeof(ref));

    if (io->mode == SAVESTATE_LOAD)
    {
        Level* path_level;
        uint32_t scalars[8];

        /* Keep this session's data pointers, take the saved offsets */
        scalars[0] = trackloader.display_start_line;
        scalars[1] = trackloader.curve_offset;
        scalars[2] = trackloader.wh_offset;
        scalars[3] = trackloader.scenery_offset;
        scalars[4] = trackloader.pal_sky_offset;
        scalars[5] = trackloader.pal_gnd_offset;
        scalars[6] = trackloader.heightmap_offset;
        scalars[7] = trackloader.scenerymap_offset;
        trackloader = live;
        trackloader.display_start_line = (uint8_t)scalars[0];
        trackloader.curve_offset       = scalars[1];
        trackloader.wh_offset          = scalars[2];
        trackloader.scenery_offset     = scalars[3];
        trackloader.pal_sky_offset     = scalars[4];
        trackloader.pal_gnd_offset     = scalars[5];
        trackloader.heightmap_offset   = scalars[6];
        trackloader.scenerymap_offset  = scalars[7];
        /* Levels are looked up in this session's tables */
        path_level = savestate_level_ptr(ref[2], ref[3]);
        trackloader.current_level      = savestate_level_ptr(ref[0], ref[1]);
        trackloader.current_path       = path_level ? path_level->path : NULL;
        if (!trackloader.current_level)
            io->ok = false;
    }
}

static void savestate_engine(savestate_io* io)
{
    int i;

    /* Outrun: its outputs pointer belongs to this session */
    {
        struct OOutputs* outputs = outrun.outputs;
        savestate_bytes(io, &outrun, sizeof(outrun));
        outrun.outputs = outputs;
        savestate_bytes(io, outputs, sizeof(*outputs));
    }

    /* sprite_order2 (last) is scratch, filled before it is read */
    savestate_bytes(io, &osprites, offsetof(OSprites, sprite_order2));
    savestate_bytes(io, &oroad, sizeof(oroad));
    savestate_bytes(io, &opalette, sizeof(opalette));
    savestate_bytes(io, &oattractai, sizeof(oattractai));
    savestate_bytes(io, &obonus, sizeof(obonus));
    savestate_bytes(io, &ohiscore, sizeof(ohiscore));
    savestate_bytes(io, &ohud, sizeof(ohud));
    savestate_bytes(io, &oinitengine, sizeof(oinitengine));
    savestate_bytes(io, &oinputs, sizeof(oinputs));
    savestate_bytes(io, &olevelobjs, sizeof(olevelobjs));
    savestate_bytes(io, &ologo, sizeof(ologo));
    savestate_bytes(io, &omap, sizeof(omap));
    savestate_bytes(io, &osmoke, sizeof(osmoke));
    savestate_bytes(io, &otiles, sizeof(otiles));

    savestate_bytes(io, &oanimseq, sizeof(oanimseq));
    savestate_anim(io, &oanimseq.anim_flag);
    savestate_anim(io, &oanimseq.anim_ferrari);
    savestate_anim(io, &oanimseq.anim_pass1);
    savestate_anim(io, &oanimseq.anim_pass2);
    savestate_anim(io, &oanimseq.anim_obj1);
    savestate_anim(io, &oanimseq.anim_obj2);
    savestate_anim(io, &oanimseq.anim_obj3);
    savestate_anim(io, &oanimseq.anim_obj4);
    savestate_anim(io, &oanimseq.anim_obj5);
    savestate_anim(io, &oanimseq.anim_obj6);
    savestate_anim(io, &oanimseq.anim_obj7);
    savestate_anim(io, &oanimseq.anim_obj8);

    /* The passenger routines are code: saved as numbers. Version 1 saved */
    /* the addresses, so its loads keep this session's routines. */
    {
        void (*pass1)(struct OCrash*, oentry*) = ocrash.function_pass1;
        void (*pass2)(struct OCrash*, oentry*) = ocrash.function_pass2;
        uint8_t ids = OCrash_pass_functions_get(&ocrash);
        savestate_bytes(io, &ocrash, sizeof(ocrash));
        ocrash.function_pass1 = pass1;
        ocrash.function_pass2 = pass2;
        if (io->version >= 2)
        {
            savestate_bytes(io, &ids, sizeof(ids));
            if (io->mode == SAVESTATE_LOAD && io->ok &&
                !OCrash_pass_functions_set(&ocrash, ids))
                io->ok = false;
        }
    }
    savestate_entry(io, &ocrash.spr_ferrari);
    savestate_entry(io, &ocrash.spr_shadow);
    savestate_entry(io, &ocrash.spr_pass1);
    savestate_entry(io, &ocrash.spr_pass1s);
    savestate_entry(io, &ocrash.spr_pass2);
    savestate_entry(io, &ocrash.spr_pass2s);

    savestate_bytes(io, &oferrari, sizeof(oferrari));
    savestate_entry(io, &oferrari.spr_ferrari);
    savestate_entry(io, &oferrari.spr_pass1);
    savestate_entry(io, &oferrari.spr_pass2);
    savestate_entry(io, &oferrari.spr_shadow);

    savestate_bytes(io, &otraffic, sizeof(otraffic));
    for (i = 0; i < 9; i++)
        savestate_entry(io, &otraffic.traffic_adr[i]);

    /* lap_ms is a table chosen by an option: this session's */
    {
        const uint8_t* lap_ms = ostats.lap_ms;
        savestate_bytes(io, &ostats, sizeof(ostats));
        ostats.lap_ms = lap_ms;
    }

    /* Music: tile data is this session's, the track is an index */
    {
        RomLoader* tilemap    = omusic.tilemap;
        RomLoader* tile_patch = omusic.tile_patch;
        int16_t track = -1;
        if (io->mode == SAVESTATE_SAVE && omusic.next_track)
            track = (int16_t)(omusic.next_track - config.sound.music);
        savestate_bytes(io, &omusic, sizeof(omusic));
        savestate_bytes(io, &track, sizeof(track));
        omusic.tilemap    = tilemap;
        omusic.tile_patch = tile_patch;
        if (io->mode == SAVESTATE_LOAD)
            omusic.next_track = (track >= 0 && track < 8) ? &config.sound.music[track] : NULL;
    }

    savestate_trackloader(io);

    {
        uint32_t seed    = outils_random_seed_get();
        uint32_t entropy = outils_entropy_get();
        savestate_u32(io, &seed);
        savestate_u32(io, &entropy);
        if (io->mode == SAVESTATE_LOAD)
        {
            outils_random_seed_set(seed);
            outils_entropy_set(entropy);
        }
    }
}

static void savestate_video(savestate_io* io)
{
    hwtiles*   tiles   = video.tile_layer;
    hwsprites* sprites = video.sprite_layer;

    savestate_bytes(io, &video.enabled, sizeof(video.enabled));
    savestate_bytes(io, video.palette, sizeof(video.palette));

    savestate_bytes(io, tiles->text_ram, sizeof(tiles->text_ram));
    savestate_bytes(io, tiles->tile_ram, sizeof(tiles->tile_ram));
    savestate_bytes(io, &tiles->x_clamp, sizeof(tiles->x_clamp));
    savestate_bytes(io, tiles->page, sizeof(tiles->page));
    savestate_bytes(io, tiles->scroll_x, sizeof(tiles->scroll_x));
    savestate_bytes(io, tiles->scroll_y, sizeof(tiles->scroll_y));
    savestate_bytes(io, tiles->tile_banks, sizeof(tiles->tile_banks));

    savestate_bytes(io, &sprites->x1, sizeof(sprites->x1));
    savestate_bytes(io, &sprites->x2, sizeof(sprites->x2));
    savestate_bytes(io, sprites->ram, sizeof(sprites->ram));
    savestate_bytes(io, sprites->ramBuff, sizeof(sprites->ramBuff));

    savestate_bytes(io, &hwroad.road_control, sizeof(hwroad.road_control));
    savestate_bytes(io, &hwroad.color_offset1, sizeof(hwroad.color_offset1));
    savestate_bytes(io, &hwroad.color_offset2, sizeof(hwroad.color_offset2));
    savestate_bytes(io, &hwroad.color_offset3, sizeof(hwroad.color_offset3));
    savestate_bytes(io, &hwroad.x_offset, sizeof(hwroad.x_offset));
    savestate_bytes(io, hwroad.ram, sizeof(hwroad.ram));
    savestate_bytes(io, hwroad.ramBuff, sizeof(hwroad.ramBuff));

    if (io->mode == SAVESTATE_LOAD && io->ok)
    {
        Video_refresh_all_palette(&video);

        /* The music screen patches the tile graphics in widescreen */
        hwtiles_restore_tiles(tiles);
        if (outrun.game_state == GS_MUSIC && config.s16_x_off > 0 &&
            omusic.tile_patch && omusic.tile_patch->loaded)
            hwtiles_patch_tiles(tiles, omusic.tile_patch);
    }
}

static void savestate_audio(savestate_io* io)
{
    /* Sound driver and chip objects are this session's; their state is saved */
    {
        SegaPCM* pcm     = osoundint.pcm;
        YM2151*  ym      = osoundint.ym;
        uint8_t* pcm_ram = osoundint.pcm_ram;
        savestate_bytes(io, &osoundint, sizeof(osoundint));
        osoundint.pcm     = pcm;
        osoundint.ym      = ym;
        osoundint.pcm_ram = pcm_ram;
        savestate_bytes(io, pcm_ram, PCM_RAM_SIZE);
    }
    {
        uint8_t* pcm_ram = osound.pcm_ram;
        YM2151*  ym      = osound.ym;
        savestate_bytes(io, &osound, sizeof(osound));
        osound.pcm_ram = pcm_ram;
        osound.ym      = ym;
    }
    {
        SegaPCM  live = *osoundint.pcm;
        savestate_bytes(io, osoundint.pcm, sizeof(SegaPCM));
        osoundint.pcm->ram       = live.ram;
        osoundint.pcm->low       = live.low;
        osoundint.pcm->pcm_rom   = live.pcm_rom;
        osoundint.pcm->sc.buffer = live.sc.buffer;
        savestate_bytes(io, live.low, 16);
    }
    {
        int16_t* buffer = osoundint.ym->sc.buffer;
        size_t   size   = YM2151_state_size();
        savestate_bytes(io, osoundint.ym, sizeof(YM2151));
        osoundint.ym->sc.buffer = buffer;
        if (io->ok && io->mode != SAVESTATE_SIZE && io->pos + size > io->size)
            io->ok = false;
        if (io->ok && io->mode == SAVESTATE_SAVE)
            YM2151_state_save(io->data + io->pos);
        else if (io->ok && io->mode == SAVESTATE_LOAD)
            YM2151_state_load(io->data + io->pos);
        io->pos += size;
    }
    savestate_u32(io, &cannonball_audio.wavfile.pos);
    if (io->mode == SAVESTATE_LOAD && cannonball_audio.wavfile.length &&
        cannonball_audio.wavfile.pos >= cannonball_audio.wavfile.length)
        cannonball_audio.wavfile.pos = 0;
}

/* The menu, its time trial screen and the course the session has selected */
static const char** savestate_menu_list(uint8_t index)
{
    switch (index)
    {
        case 0:  return menu->menu_main;
        case 1:  return menu->menu_gamemodes;
        case 2:  return menu->menu_cont;
        case 3:  return menu->menu_timetrial;
        case 4:  return menu->menu_about;
        case 5:  return menu->menu_settings;
        case 6:  return menu->menu_video;
        case 7:  return menu->menu_sound;
        case 8:  return menu->menu_controls;
        case 9:  return menu->menu_engine;
        case 10: return menu->menu_enhancements;
        case 11: return menu->menu_handling;
        case 12: return menu->menu_musictest;
        case 13: return menu->text_redefine;
    }
    return NULL;
}

#define SAVESTATE_MENU_LISTS 14

static void savestate_menu(savestate_io* io)
{
    uint8_t list = 0xFF;
    uint8_t i;

    if (io->mode == SAVESTATE_SAVE)
        for (i = 0; i < SAVESTATE_MENU_LISTS; i++)
            if (menu->menu_selected == savestate_menu_list(i))
                list = i;
    savestate_bytes(io, &list, sizeof(list));
    if (io->mode == SAVESTATE_LOAD)
    {
        if (list == 0xFF)
            menu->menu_selected = NULL;
        else if (list < SAVESTATE_MENU_LISTS)
            menu->menu_selected = savestate_menu_list(list);
        else
            io->ok = false;
    }
    savestate_bytes(io, &menu->state, sizeof(menu->state));
    savestate_bytes(io, &menu->redef_state, sizeof(menu->redef_state));
    savestate_bytes(io, &menu->frame, sizeof(menu->frame));
    savestate_bytes(io, &menu->horizon_scroll_rem, sizeof(menu->horizon_scroll_rem));
    savestate_bytes(io, &menu->road_scroll_rem, sizeof(menu->road_scroll_rem));
    savestate_bytes(io, &menu->message_counter, sizeof(menu->message_counter));
    savestate_bytes(io, menu->msg, sizeof(menu->msg));
    savestate_bytes(io, &menu->cursor, sizeof(menu->cursor));
    savestate_bytes(io, &menu->is_text_menu, sizeof(menu->is_text_menu));
    savestate_bytes(io, &menu->menu_selected_num, sizeof(menu->menu_selected_num));
    savestate_bytes(io, menu->menu_text, sizeof(menu->menu_text));
    savestate_bytes(io, &menu->ttrial->state, sizeof(menu->ttrial->state));
    savestate_bytes(io, &menu->ttrial->level_selected, sizeof(menu->ttrial->level_selected));
    savestate_bytes(io, menu->ttrial->best_converted, sizeof(menu->ttrial->best_converted));
}

/* Which state machine step runs next, and the course (Japanese or not, */
/* prototype stage 1 or not) whose ROMs and tracks this session has */
/* selected. A state saved on another course selects that one first, as */
/* the menu and the game do, so the walk below finds its tracks. */
static void savestate_session(savestate_io* io)
{
    uint8_t s[4];

    s[0] = (uint8_t)cannonball_state;
    s[1] = pause_engine ? 1 : 0;
    s[2] = roms.rom0p == &roms.j_rom0 ? 1 : 0;
    s[3] = trackloader.stage_data ? trackloader.stage_data[0] : 0;
    savestate_bytes(io, s, sizeof(s));
    if (io->mode != SAVESTATE_LOAD || !io->ok)
        return;

    if (s[0] != STATE_INIT_MENU && s[0] != STATE_MENU &&
        s[0] != STATE_INIT_GAME && s[0] != STATE_GAME)
    {
        io->ok = false;
        return;
    }
    /* No course yet: loaded straight after the content, before a frame */
    if (!trackloader.stage_data ||
        s[2] != (roms.rom0p == &roms.j_rom0 ? 1 : 0) ||
        s[3] != trackloader.stage_data[0])
    {
        if (s[2] && roms.jap_rom_status != 0 && !Roms_load_japanese_roms(&roms))
        {
            io->ok = false;
            return;
        }
        Outrun_select_course(&outrun, s[2] != 0, s[3] == 0x3A);
    }
    cannonball_state = s[0];
    pause_engine     = s[1] != 0;
}

static bool savestate_walk(savestate_io* io)
{
    uint32_t magic   = SAVESTATE_MAGIC;
    uint32_t version = io->version;

    savestate_u32(io, &magic);
    savestate_u32(io, &version);
    if (io->mode == SAVESTATE_LOAD &&
        (magic != SAVESTATE_MAGIC || version != io->version))
        return false;
    savestate_bytes(io, &io->has_update, sizeof(io->has_update));
    if (io->version >= 2)
        savestate_session(io);

    {
        int32_t acc = cannonball_tick_acc;
        int32_t frame = cannonball_frame;
        savestate_bytes(io, &acc, sizeof(acc));
        savestate_bytes(io, &frame, sizeof(frame));
        if (io->mode == SAVESTATE_LOAD)
        {
            cannonball_tick_acc = acc;
            cannonball_frame    = frame;
        }
    }
    {
        int* pad_config = input.pad_config;
        int* key_config = input.key_config;
        int* axis       = input.axis;
        savestate_bytes(io, &input, sizeof(input));
        input.pad_config = pad_config;
        input.key_config = key_config;
        input.axis       = axis;
    }

    savestate_engine(io);
    savestate_video(io);
    savestate_audio(io);
    if (io->version >= 2)
        savestate_menu(io);
    {
        size_t   len;
        uint8_t* road = Outrun_hifps_road_bytes(&len);
        if (io->version >= 3)
            savestate_bytes(io, road, len);
        else if (io->mode == SAVESTATE_LOAD)
            Outrun_hifps_road_drop(); /* none in the state */
    }
    return io->ok;
}

static size_t savestate_size_version(uint32_t version)
{
    savestate_io io;
    io.data    = NULL;
    io.size    = 0;
    io.pos     = 0;
    io.mode    = SAVESTATE_SIZE;
    io.ok      = true;
    io.version = version;
    io.has_update = 0;
    savestate_walk(&io);
    return io.pos;
}

size_t savestate_size(void)
{
    return savestate_size_version(SAVESTATE_VERSION);
}

/* Saves in any state the machine settles in between frames, so states */
/* (and run-ahead, rewind, netplay) also work in the menu */
bool savestate_save(void* data, size_t size)
{
    savestate_io io;
    if (cannonball_state == STATE_BOOT || cannonball_state == STATE_QUIT ||
        !data || size < savestate_size())
        return false;
    /* Save the last logic update, not a frame predicted after it */
    io.has_update = 0;
    if (cannonball_state == STATE_GAME)
        io.has_update = Outrun_hifps_state_settle() ? 1 : 0;
    io.data    = (uint8_t*)data;
    io.size    = size;
    io.pos     = 0;
    io.mode    = SAVESTATE_SAVE;
    io.ok      = true;
    io.version = SAVESTATE_VERSION;
    return savestate_walk(&io);
}

/* Loads in any state, also straight after the content loads (a frontend */
/* restoring a state at start, or a second instance for run-ahead) */
bool savestate_load(const void* data, size_t size)
{
    savestate_io io;
    uint32_t     header[2];

    if (cannonball_state == STATE_BOOT || cannonball_state == STATE_QUIT ||
        !data || size < sizeof(header))
        return false;
    memcpy(header, data, sizeof(header));
    if (header[0] != SAVESTATE_MAGIC || header[1] < 1 ||
        header[1] > SAVESTATE_VERSION)
        return false;
    /* Version 1 was saved in game only, on the course the game selects */
    if (header[1] == 1 && cannonball_state != STATE_GAME)
        return false;
    /* Reject a state of another size before anything is overwritten */
    if (size != savestate_size_version(header[1]))
        return false;
    io.data    = (uint8_t*)data;
    io.size    = size;
    io.pos     = 0;
    io.mode    = SAVESTATE_LOAD;
    io.ok      = true;
    io.version = header[1];
    io.has_update = 0;
    /* Loaded before this session started a game: set that up first */
    if (!cannonball_init_game_once())
        return false;
    if (!savestate_walk(&io))
        return false;
    Outrun_hifps_state_loaded(io.has_update != 0);
    return true;
}

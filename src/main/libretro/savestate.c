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
#include "frontend/config.h"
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
#define SAVESTATE_VERSION 1

enum { SAVESTATE_SIZE, SAVESTATE_SAVE, SAVESTATE_LOAD };

typedef struct savestate_io
{
    uint8_t* data;
    size_t   size;
    size_t   pos;
    int      mode;
    bool     ok;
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

    savestate_bytes(io, &ocrash, sizeof(ocrash));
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

static bool savestate_walk(savestate_io* io)
{
    uint32_t magic   = SAVESTATE_MAGIC;
    uint32_t version = SAVESTATE_VERSION;

    savestate_u32(io, &magic);
    savestate_u32(io, &version);
    if (io->mode == SAVESTATE_LOAD &&
        (magic != SAVESTATE_MAGIC || version != SAVESTATE_VERSION))
        return false;
    savestate_bytes(io, &io->has_update, sizeof(io->has_update));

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
    return io->ok;
}

size_t savestate_size(void)
{
    savestate_io io;
    io.data = NULL;
    io.size = 0;
    io.pos  = 0;
    io.mode = SAVESTATE_SIZE;
    io.ok   = true;
    io.has_update = 0;
    savestate_walk(&io);
    return io.pos;
}

bool savestate_save(void* data, size_t size)
{
    savestate_io io;
    if (cannonball_state != STATE_GAME || !data || size < savestate_size())
        return false;
    /* Save the last logic update, not a frame predicted after it */
    io.has_update = Outrun_hifps_state_settle() ? 1 : 0;
    io.data = (uint8_t*)data;
    io.size = size;
    io.pos  = 0;
    io.mode = SAVESTATE_SAVE;
    io.ok   = true;
    return savestate_walk(&io);
}

bool savestate_load(const void* data, size_t size)
{
    savestate_io io;
    /* Reject a state of another size before anything is overwritten */
    if (cannonball_state != STATE_GAME || !data || size != savestate_size())
        return false;
    io.data = (uint8_t*)data;
    io.size = size;
    io.pos  = 0;
    io.mode = SAVESTATE_LOAD;
    io.ok   = true;
    io.has_update = 0;
    if (!savestate_walk(&io))
        return false;
    Outrun_hifps_state_loaded(io.has_update != 0);
    return true;
}

/***************************************************************************
    Save states. See savestate.c.
***************************************************************************/

#pragma once
#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>
#include <boolean.h>

size_t savestate_size(void);
bool savestate_save(void* data, size_t size);
bool savestate_load(const void* data, size_t size);

#ifdef __cplusplus
}
#endif

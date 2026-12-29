#pragma once
#include "fieldwork_world.h"

// Releases 9 through 13 share the old wire layout. Each roster row starts
// with five u32 values, followed by a zero-padded 40-byte ASCII string.
// Widen in wire order before invoking the generated, checked decoder.
#define LEGACY_NAME_SCHEMA UINT64_C(0x162b365052b801b5)
enum { OLD_WORLD_BYTES = 136746, OLD_ROW = 20 + 40, NEW_ROW = 20 + FW_NAME_BYTES };
_Static_assert(FW_PLAYER_LIMIT == 33 && FW_SHARED_BYTES == OLD_WORLD_BYTES + 33 * (NEW_ROW - OLD_ROW),
               "Version the generated world before changing its layout");
static inline bool decode_recorded_world(Simulation *out, const uint8_t *wire, size_t bytes,
                                         uint64_t schema, uint8_t *scratch)
{
   if (!wire)
      return false;
   if (schema == LEGACY_NAME_SCHEMA)
   {
      if (!scratch || bytes != OLD_WORLD_BYTES)
         return false;
      for (unsigned j = 0; j < 8; ++j)
      {
         if (wire[j] != (uint8_t)(LEGACY_NAME_SCHEMA >> (8 * j)))
            return false;
         scratch[j] = (uint8_t)(FW_SHARED_SCHEMA >> (8 * j));
      }
      for (unsigned i = 0; i < FW_PLAYER_LIMIT; ++i)
      {
         const uint8_t *src = wire + 8 + i * OLD_ROW;
         if (src[OLD_ROW - 1])
            return false;
         memcpy(scratch + 8 + i * NEW_ROW, src, OLD_ROW);
         memset(scratch + 8 + i * NEW_ROW + OLD_ROW, 0, NEW_ROW - OLD_ROW);
      }
      memcpy(scratch + 8 + FW_PLAYER_LIMIT * NEW_ROW, wire + 8 + FW_PLAYER_LIMIT * OLD_ROW,
             OLD_WORLD_BYTES - 8 - FW_PLAYER_LIMIT * OLD_ROW);
      wire = scratch;
   }
   else if (schema != FW_SHARED_SCHEMA || bytes != FW_SHARED_BYTES)
      return false;
   return fw_shared_decode_scene(out, wire, FW_SHARED_BYTES) && fw_roster_valid(&out->roster);
}

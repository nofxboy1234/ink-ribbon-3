#ifndef IR_MAP_IO_H
#define IR_MAP_IO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "map_types.h"

/*
  CRC-32/IEEE 802.3 (reflected polynomial 0xEDB88320, init/xor 0xFFFFFFFF).
  Passing NULL (or size 0) returns 0, matching the CRC of an empty buffer.
*/
uint32_t ir_crc32(const void* data, size_t size);

/*
  Load an .irmap v2 file into *out.

  *out must be zero-initialized (and must not own an existing map). On success
  the map owns freshly allocated arrays and string table; release them with
  ir_map_free(). On failure *out is left zeroed and false is returned. The
  loader validates magic/version/flags/reserved, CRC, the exact file size,
  all counts, floor IDs, enum ranges, nav indices/neighbors/edge refs, string
  offsets, and float finiteness. modified is set to false on success.
*/
bool ir_map_load(IrMap* out, const char* path);

/*
  Atomically save a validated map to path.

  The file is serialized byte-by-byte in little-endian order into a temporary
  buffer, its CRC is computed, and it is written to "<path>.tmp". The temporary
  file is flushed and fsync'd, closed, then renamed onto path. On any failure
  the temporary file is removed and false is returned. modified is set to
  false only after a successful rename.
*/
bool ir_map_save(IrMap* map, const char* path);

/* Free every allocation owned by map and zero the struct. NULL is safe. */
void ir_map_free(IrMap* map);

#endif

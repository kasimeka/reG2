// The audio entities' SoundPosEntry from a fixed pool in the rollback set (net/engine/sound_pool.cpp): the host's
// SoundPosEntry::operator new and delete call these, so a client restoring an older world brings its entries back
// with the rest instead of pointers to freed ones.
#pragma once
#include <cstddef>

namespace reg2client
{
void* SoundPosNew(size_t size);
void SoundPosDelete(void* entry);
} // namespace reg2client

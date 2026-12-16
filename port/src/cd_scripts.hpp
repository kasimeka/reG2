// Multiplayer scripts of other official data that play as the 2004 freeware's (port/docs/netcode.md)
#pragma once
#include <stdint.h>

namespace CdScripts
{
// The freeware's CRC-32 for a script that plays as the freeware's, else <crc>
uint32_t FreewareCrc(uint32_t crc);

// Makes the loaded <scriptData> of a script with CRC-32 <crc> play as the freeware's
void Fix(uint32_t crc, uint8_t* scriptData);
} // namespace CdScripts

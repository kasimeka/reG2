// See cd_scripts.hpp.
#include "cd_scripts.hpp"
#include "../net/core/crc32.hpp"
#include <stdio.h>
#include <vector>

namespace
{
struct CdScript
{
    uint32_t mCdCrc; // the CD file's CRC-32
    uint32_t mFreewareCrc; // the freeware file's
    uint32_t mGenerator; // the first changed generator's offset in the script data; the second is 0x48 after it
};

// res-2p..res-6p.SCR
const CdScript kScripts[] = {
    {0x08EA64EB, 0x93AB6BC9, 0x2AD4},
    {0xEEC14D32, 0xBDADCD12, 0x2AF0},
    {0x5250B2E2, 0x221DB4C4, 0x2B0C},
    {0x1C8D0F49, 0xB69AC4CB, 0x2B28},
    {0x5C8D77BB, 0x88F9DFB3, 0x2B44},
};
} // namespace

uint32_t CdScripts::FileCrc(const char* path)
{
    FILE* f = fopen(path, "rb");
    if (!f)
    {
        return 0;
    }
    uint32_t crc = 0;
    std::vector<char> buffer(1 << 16);
    size_t n;
    while ((n = fread(buffer.data(), 1, buffer.size(), f)) > 0)
    {
        crc = net::Crc32(buffer.data(), n, crc);
    }
    fclose(f);
    return crc;
}

uint32_t CdScripts::Fix(const char* path, uint8_t* scriptData)
{
    const uint32_t crc = FileCrc(path);
    if (!crc)
    {
        return 0;
    }

    for (const CdScript& s : kScripts)
    {
        if (s.mCdCrc == crc)
        {
            if (scriptData)
            {
                // SCR_GENERATOR's mType, mObjId and mAmmo: the CD's two 5-shot rocket launchers become powerups 237 and 235
                uint8_t* first = scriptData + s.mGenerator;
                uint8_t* second = first + 0x48;
                first[2] = 32; // GENERATOR_DECSET4
                first[0x1A] = 237;
                first[0x20] = 0;
                second[0x1A] = 235;
                second[0x20] = 1;
            }
            return s.mFreewareCrc;
        }
    }
    return crc;
}

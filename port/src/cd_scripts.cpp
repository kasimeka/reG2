// See cd_scripts.hpp.
#include "cd_scripts.hpp"

namespace
{
struct CdScript
{
    uint32_t mCrc; // the other data's CRC-32
    uint32_t mFreewareCrc; // the freeware file's
    uint32_t mGenerator; // the first changed generator's offset in the script data (the second is 0x48 after it), or 0
};

const CdScript kScripts[] = {
    // res-2p..res-6p.SCR of the 1999 CD (and the 10.5 Freeloader): two 5-shot rocket launcher generators
    {0x08EA64EB, 0x93AB6BC9, 0x2AD4},
    {0xEEC14D32, 0xBDADCD12, 0x2AF0},
    {0x5250B2E2, 0x221DB4C4, 0x2B0C},
    {0x1C8D0F49, 0xB69AC4CB, 0x2B28},
    {0x5C8D77BB, 0x88F9DFB3, 0x2B44},
    // Industrial-2P, 4P, 5P and 6P.scr of the V10.3 patch (6P also in Vike's 11.44 installer): the hospital's two
    // ambulances parked at z 2.0 instead of 3.0, where SCRCMD_PARKED_CAR_DECSET puts the freeware's anyway
    {0x6B85C632, 0x1C977FF3, 0},
    {0x7DB64114, 0x4747ECE5, 0},
    {0x25F9BBFB, 0xDD6B0379, 0},
    {0x62B95E6A, 0xEFECA5D7, 0},
};
} // namespace

uint32_t CdScripts::FreewareCrc(uint32_t crc)
{
    for (const CdScript& s : kScripts)
    {
        if (s.mCrc == crc)
        {
            return s.mFreewareCrc;
        }
    }
    return crc;
}

void CdScripts::Fix(uint32_t crc, uint8_t* scriptData)
{
    for (const CdScript& s : kScripts)
    {
        if (s.mCrc == crc && s.mGenerator)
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
    }
}

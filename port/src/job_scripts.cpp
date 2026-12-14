// See job_scripts.hpp.
#include "job_scripts.hpp"
#include "ScriptManager.hpp"
#include "cd_scripts.hpp"
#include <stdio.h>

namespace
{
// A first yellow job whose pass leaves its phone ringing when the gang's shared third yellow job was passed first: that
// phone then offers the third job again. The other gangs' first jobs kill it then.
struct PhoneFix
{
    u32 mCrc; // the freeware job file's CRC-32
    u16 mLastPassCmd; // the pass's last command before its RETURN
    u16 mThirdPassed; // the third job's passed flag
    u16 mPhone;
    u16 mPhoneThread;
};

const PhoneFix kPhoneFixes[] = {
    {0xCB315C7F, 1964, 283, 213, 691}, // ste_rm1, Residential's Greatest Hits!
    {0x8D5AA38B, 1280, 126, 56, 821}, // bil_rm1, Industrial's, the Russians'
};

struct Cmd
{
    SCR_CMD_HEADER mHeader;
    u16 mParam1;
    u16 mParam2;
};

// The added commands take the job's last base pointers and the script data's last bytes, which no script reaches.
const u16 kJobPointers = 0xC00 / sizeof(u16);
const u16 kAddedCmds = 4;
const u32 kAddedData = 0x10000 - kAddedCmds * sizeof(Cmd);

void Write(u16 idx, u16 type, u16 next, s16 returnValue, u16 param1, u16 param2)
{
    Cmd* pCmd = reinterpret_cast<Cmd*>(&gScriptManager->mScriptData[gScriptManager->mBasePointers[idx]]);
    pCmd->mHeader.mCmdThis = idx;
    pCmd->mHeader.mType = type;
    pCmd->mHeader.mCmdNext = next;
    pCmd->mHeader.mReturnValue = returnValue;
    pCmd->mParam1 = param1;
    pCmd->mParam2 = param2;
}
} // namespace

void JobScripts::Fix(const char_type* pScriptName, u16 baseIdx)
{
    char_type path[256];
    snprintf(path, sizeof(path), "data\\%s\\%s", gScriptManager->mScrFileName, pScriptName);
    const u32 crc = CdScripts::FileCrc(path);
    for (const PhoneFix& fix : kPhoneFixes)
    {
        if (fix.mCrc != crc)
        {
            continue;
        }

        // if (third passed == 1) { SET_PHONE_DEAD phone; DISABLE_THREAD its thread }
        const u16 test = baseIdx + kJobPointers - kAddedCmds;
        const u16 ifJump = test + 1;
        const u16 dead = test + 2;
        const u16 disable = test + 3;
        for (u16 i = 0; i < kAddedCmds; i++)
        {
            gScriptManager->mBasePointers[test + i] = kAddedData + i * sizeof(Cmd);
        }
        SCR_CMD_HEADER* pLast = gScriptManager->GetBasePointer(fix.mLastPassCmd);
        const u16 after = pLast->mCmdNext;
        const s16 rv = pLast->mReturnValue;
        Write(test, SCRCMD_S_EQUAL_I, ifJump, rv, fix.mThirdPassed, 1);
        Write(ifJump, SCRCMD_IF_JUMP, dead, rv, 0, after);
        Write(dead, SCRCMD_SET_PHONE_DEAD, disable, rv, fix.mPhone, 0);
        Write(disable, SCRCMD_DISABLE_THREAD, after, rv, fix.mPhoneThread, 0);
        pLast->mCmdNext = test;
        return;
    }
}

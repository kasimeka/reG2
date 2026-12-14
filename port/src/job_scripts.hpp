// Fixes to the freeware's job scripts, as loaded (port/src/job_scripts.cpp)
#pragma once
#include "types.hpp"

namespace JobScripts
{
// Fixes job script <pScriptName>, just loaded from base pointer <baseIdx> on, when it is one with a known script bug
void Fix(const char_type* pScriptName, u16 baseIdx);
} // namespace JobScripts

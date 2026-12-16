// The decomp's spellings the library's copies of its headers use (fix16.hpp, ang16.hpp, the generated boundary):
// its integer types and the macros of its Function.hpp, which mean nothing outside the original's build.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace reg2client
{
using s8 = int8_t;
using u8 = uint8_t;
using s16 = int16_t;
using u16 = uint16_t;
using s32 = int32_t;
using u32 = uint32_t;
using f32 = float;
using f64 = double;
using char_type = char;
} // namespace reg2client

#ifndef __stdcall
    #define __stdcall
#endif
#ifndef __int64
    #define __int64 long long
#endif
#define REG2CLIENT_EXPORT
#define REG2CLIENT_INLINE inline
#define REG2CLIENT_PORT_CONST const

// The game's macros the engine uses, as reG2's Source defines them (Game.hpp, Police.hpp, map_0x370.hpp, Camera.hpp).
// A host's game must agree: MAX_PLAYERS is reG2's network game's (net/core/player_limit.hpp), not the original's 6.
#pragma once
#include <cstddef>
#include "../../net/core/player_limit.hpp"

#define MAX_PLAYERS NET_MAX_PLAYERS
#define MAX_PURSUIT_TARGETS 4

#define GET_SLOPE_BITS(slope_byte) (static_cast<u8>((slope_byte) & 0xFCu)) // slope_byte with its first 2 bits cleared
#define GET_SLOPE_IDX(slope_byte) (static_cast<u8>((slope_byte) >> 2))     // 0 to 63
#define IS_AIR_TYPE(slope_byte) (((slope_byte) & 3) == 0)
#define IS_GRADIENT_SLOPE(slope_byte) (GET_SLOPE_BITS(slope_byte) > 0 && GET_SLOPE_BITS(slope_byte) < 0xB4u) // slope idx 1 to 44
#define GET_BLOCK_TYPE(slope_byte) (static_cast<u8>((slope_byte) & 3))
#define IS_SLOPE_IN_BLOCK_ABOVE(slope_byte) (GET_SLOPE_BITS(slope_byte) == 0xFC) // slope idx 63: the slope is in the block above

// reG2's Function.hpp: an array's length; a view array's too
namespace reg2client
{
template <class A>
constexpr size_t CountOf(const A& a)
{
    if constexpr (requires { A::Count(); })
    {
        return A::Count();
    }
    else
    {
        return sizeof(a) / sizeof(a[0]);
    }
}
} // namespace reg2client
#define GTA2_COUNTOF(a) (reg2client::CountOf(a))

// reG2's Function.hpp: the host's, as games differ (reG2 32, the original 16)
#define SOUND_CHANNELS (reg2client::TheGame().soundChannels)

#define UI_X(x) PortUiX(x)
#define UI_Y(y) PortUiY(y)

// The game's globals as the engine names them (game_views.hpp): each one reads the host's global, whose address the
// host gives in GlobalTable, at every use, so it follows the game as it changes (a new game's pools).
#pragma once
#include "game.hpp"

namespace reg2client
{
// A global pointer to a host object (reG2's `PedPool* gPedPool`): `gPedPool->…`, `if (gGame_0x40)`
template <class Ptr, void* GlobalTable::* Address>
struct GlobalPtr
{
    Ptr Get() const
    {
        return Ptr(*static_cast<void**>(TheGame().globals.*Address));
    }
    operator Ptr() const
    {
        return Get();
    }
    REG2CLIENT_VIEW_INLINE auto operator->() const
    {
        return Get().operator->();
    }
    explicit operator bool() const
    {
        return static_cast<bool>(Get());
    }
};

// A global host object (reG2's `TagGame gTagGame`): `gTagGame->…`, and its view where reG2 takes a reference to it
template <class Ptr, void* GlobalTable::* Address>
struct GlobalObject
{
    Ptr Get() const
    {
        return Ptr(TheGame().globals.*Address);
    }
    operator Ptr() const
    {
        return Get();
    }
    REG2CLIENT_VIEW_INLINE operator decltype(*Ptr())() const
    {
        return *Get();
    }
    REG2CLIENT_VIEW_INLINE auto operator->() const
    {
        return Get().operator->();
    }
};

// A global plain value (reG2's `bool bDo_blood`): read and assigned in place
template <class T, void* GlobalTable::* Address>
struct GlobalValue
{
    T& Get() const
    {
        return *static_cast<T*>(TheGame().globals.*Address);
    }
    operator T&() const
    {
        return Get();
    }
    const GlobalValue& operator=(const T& v) const
    {
        Get() = v;
        return *this;
    }
    // reG2's cast of a pointer global ((unsigned char*)gLightGrid): what it points to
    template <class U>
    explicit operator U*() const
    {
        return (U*)Get();
    }
};
} // namespace reg2client

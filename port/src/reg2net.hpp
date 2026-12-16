// The netcode's packages (port/reg2net) as reG2's game code reaches them: their public headers, and the hooks they set
// (port/src/net_hooks.hpp) called with the game's own pointers. The packages' headers define the game's macros as the
// packages build them (reg2client/game_macros.hpp): all but GTA2_COUNTOF and SOUND_CHANNELS as Source does, and those
// two stay Source's here.
#pragma once
#pragma push_macro("GTA2_COUNTOF")
#pragma push_macro("SOUND_CHANNELS")
#undef GTA2_COUNTOF
#undef SOUND_CHANNELS
#include "reg2client/hooks.hpp"
#include "reg2client/host.hpp"
#include "reg2client/rand/draw.hpp"
#include "reg2client/rand/owner.hpp"
#include "reg2client/rand/state.hpp"
#include "reg2client/reg2client.hpp"
#pragma pop_macro("GTA2_COUNTOF")
#pragma pop_macro("SOUND_CHANNELS")

#include <type_traits>
#include <utility>

// Hands reG2's game and platform to the packages (reg2net_game.cpp), once; before anything else of the netcode runs
void PortReg2Net_Init();

namespace PortNet
{
// An argument the game passes as a hook's parameter <P>: its object as a handle (P from a pointer) or a view (P from a
// reference to it), its record as the packages' layout-identical one (a pointer to it), else the value itself
template <class P, class A>
P ToNet(A&& a)
{
    using T = std::remove_cvref_t<A>;
    if constexpr (std::is_pointer_v<P> && std::is_pointer_v<T>)
    {
        return reinterpret_cast<P>(a);
    }
    else if constexpr (std::is_pointer_v<T> || std::is_null_pointer_v<T>)
    {
        return P(const_cast<void*>(static_cast<const void*>(a)));
    }
    else if constexpr (std::is_class_v<T> && std::is_constructible_v<P, void*>)
    {
        return P(const_cast<void*>(static_cast<const void*>(&a)));
    }
    else
    {
        return static_cast<P>(a);
    }
}

// A handle a hook returns, as the game's pointer it asks for
template <class H>
struct ObjectOut
{
    H handle;
    template <class T>
    operator T*() const
    {
        return static_cast<T*>(handle.Object());
    }
};

template <class R, class... P, class... A>
decltype(auto) CallNet(R (*hook)(P...), A&&... args)
{
    if constexpr (requires(R r) { r.Object(); })
    {
        return ObjectOut<R>{hook(ToNet<P>(std::forward<A>(args))...)};
    }
    else
    {
        return hook(ToNet<P>(std::forward<A>(args))...);
    }
}

// A function hook (reg2client::Hooks' <Member>) as the game's code uses it: tested, and called with its own pointers
template <auto Member>
struct Hook
{
    explicit operator bool() const
    {
        return reg2client::gHooks.*Member != nullptr;
    }
    template <class... A>
    decltype(auto) operator()(A&&... args) const
    {
        return CallNet(reg2client::gHooks.*Member, std::forward<A>(args)...);
    }
};
} // namespace PortNet

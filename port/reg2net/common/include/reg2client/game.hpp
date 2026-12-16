// reg2client's game boundary (docs/boundary.md): everything the netcode knows of a game, which the host fills in once.
#pragma once
#include "ang16.hpp"
#include "decomp.hpp"
#include "fix16.hpp"
#include "game_macros.hpp"
#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>

// What makes or hands out a view, always inlined. A view binds every field of its type (a hundred for a ped), too much
// for the optimiser to inline on its own, and called, ped->mX bound them all and copied them out. Inlined, the fields
// a statement doesn't read go
#if defined(_MSC_VER) && !defined(__clang__)
#define REG2CLIENT_VIEW_INLINE __forceinline
#else
#define REG2CLIENT_VIEW_INLINE __attribute__((always_inline)) inline
#endif

namespace reg2client
{
// A host object of one kind. Never dereferenced here: `->` gives its view (game_generated.hpp), whose members are
// the host's own memory and whose methods are the host's operations.
template <class View>
class Handle
{
  public:
    constexpr Handle() = default;
    constexpr Handle(std::nullptr_t) {}
    constexpr explicit Handle(void* object) : mObject(object) {}

    REG2CLIENT_VIEW_INLINE View operator->() const
    {
        return View(mObject);
    }
    // reG2's *ped: the object itself (a view of it)
    REG2CLIENT_VIEW_INLINE View operator*() const
    {
        return View(mObject);
    }
    constexpr explicit operator bool() const
    {
        return mObject != nullptr;
    }
    constexpr void* Object() const
    {
        return mObject;
    }
    // reG2's casts of a pointer ((void*)ped in its logs, (unsigned char*)player, (const char*)cell): the host's object
    template <class T>
    constexpr explicit operator T*() const
    {
        return static_cast<T*>(mObject);
    }
    // reG2's identity uses of a pointer: a const void* key, an owner compared, fwrite's source
    constexpr operator const void*() const
    {
        return mObject;
    }
    friend constexpr bool operator==(Handle, Handle) = default;
    friend constexpr auto operator<=>(Handle, Handle) = default;
    friend constexpr bool operator==(Handle h, std::nullptr_t)
    {
        return h.mObject == nullptr;
    }
    // reG2's pointer arithmetic over an array of the game's records (a train's index in its array): records are the
    // host's size apart
    friend Handle operator+(Handle h, ptrdiff_t n)
    {
        return Handle(static_cast<unsigned char*>(h.mObject) + n * static_cast<ptrdiff_t>(View::Size()));
    }
    friend Handle operator-(Handle h, ptrdiff_t n)
    {
        return h + -n;
    }
    friend ptrdiff_t operator-(Handle a, Handle b)
    {
        return (static_cast<unsigned char*>(a.mObject) - static_cast<unsigned char*>(b.mObject)) /
               static_cast<ptrdiff_t>(View::Size());
    }

  private:
    void* mObject = nullptr;
};

// A member of the host object at <base>, by the offset its layout gives. The library is built with
// -fno-strict-aliasing: T is the library's copy of the host's type, which the host asserts has its layout.
template <class T>
T& Field(void* base, uint32_t offset)
{
    return *reinterpret_cast<T*>(static_cast<unsigned char*>(base) + offset);
}

inline void* At(void* base, uint32_t offset)
{
    return static_cast<unsigned char*>(base) + offset;
}

struct Game;
// The tables Init was given (game.cpp). Every field of every view is found through them: an inline load the optimiser
// can drop wherever a view's field goes unused, so a view costs only the fields read. Init first
extern const Game* gTheGame;
inline const Game& TheGame()
{
    return *gTheGame;
}
} // namespace reg2client

template <class View>
struct std::hash<reg2client::Handle<View>>
{
    size_t operator()(reg2client::Handle<View> h) const noexcept
    {
        return std::hash<void*>()(h.Object());
    }
};

#include "game_generated.hpp"

namespace reg2client
{
// The tables the host hands over (they have to live as long as the library is used)
struct Game
{
    LayoutTable layouts;
    OpsTable ops;
    GlobalTable globals;
    FunctionTable functions;
    // The game's sine and cosine tables (Fix16 per 1/4 degree, 1440 each): Ang16's arithmetic reads them
    const Fix16* sinTable;
    const Fix16* cosTable;
    // The sound's channels (reG2's SOUND_CHANNELS: 32, the original's 16)
    int soundChannels;
};

inline const LayoutTable& Layouts()
{
    return TheGame().layouts;
}
inline const OpsTable& Ops()
{
    return TheGame().ops;
}
} // namespace reg2client

#include "game_views.hpp"

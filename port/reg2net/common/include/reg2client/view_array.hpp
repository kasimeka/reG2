// An array of records embedded in a host object (reG2's `sound_0x68 masSamples[2][32]`): `a[i]` is the i-th record's
// view, `a[i][j]` the j-th of the i-th row; records are the host's size apart (its layout's size).
#pragma once
#include "game.hpp"
#include <cstddef>
#include <cstdint>

namespace reg2client
{
template <class Element, size_t N>
struct ViewArray
{
    void* base;

    static uint32_t Size()
    {
        return static_cast<uint32_t>(N) * Element::Size();
    }
    static constexpr size_t Count()
    {
        return N;
    }
    // reG2's array decaying to a pointer to its first record (TrainPtr first = transport->mTrainArray)
    operator Handle<Element>() const
    {
        return Handle<Element>(base);
    }
    REG2CLIENT_VIEW_INLINE Element operator[](size_t i) const
    {
        return Element(static_cast<unsigned char*>(base) + i * Element::Size());
    }

    // reG2's for (Object& o : pool->mPool): each record's view in turn
    struct Iterator
    {
        const ViewArray* array;
        size_t i;
        REG2CLIENT_VIEW_INLINE Element operator*() const
        {
            return (*array)[i];
        }
        Iterator& operator++()
        {
            ++i;
            return *this;
        }
        bool operator!=(const Iterator& other) const
        {
            return i != other.i;
        }
    };
    Iterator begin() const
    {
        return {this, 0};
    }
    Iterator end() const
    {
        return {this, N};
    }
};
} // namespace reg2client

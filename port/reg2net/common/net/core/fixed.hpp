// port/net core: storage whose size is fixed when it is made, for what runs every frame, and the check that guards its
// bounds. A FixedVector is std::inplace_vector's subset the netcode uses (C++26, not in the toolchains yet): its
// elements live inside it, so filling it never allocates; going past its capacity is a NET_CHECK failure.
#pragma once
#include <algorithm>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <functional>
#include <utility>
#include <stdlib.h>
#include <string.h>

// A bound or invariant the netcode relies on, on in every build: a failure prints what and where, and aborts (the
// crash report has it), rather than writing past a buffer
#define NET_CHECK(cond, what) ((cond) ? (void)0 : ::net::CheckFailed(what, __FILE__, __LINE__))

namespace net
{
[[noreturn]] inline void CheckFailed(const char* what, const char* file, int line)
{
    printf("net: CHECK FAILED %s (%s:%d)\n", what, file, line);
    fflush(stdout);
    abort();
}

template <class T, size_t N>
class FixedVector
{
  public:
    typedef T value_type;
    typedef T* iterator;
    typedef const T* const_iterator;

    static constexpr size_t capacity()
    {
        return N;
    }
    size_t size() const
    {
        return mSize;
    }
    bool empty() const
    {
        return mSize == 0;
    }
    bool full() const
    {
        return mSize == N;
    }
    void clear()
    {
        mSize = 0;
    }
    void push_back(const T& v)
    {
        NET_CHECK(mSize < N, "FixedVector full");
        mItems[mSize++] = v;
    }
    T& emplace_back()
    {
        NET_CHECK(mSize < N, "FixedVector full");
        mItems[mSize] = T();
        return mItems[mSize++];
    }
    void pop_back()
    {
        NET_CHECK(mSize > 0, "FixedVector empty");
        mSize--;
    }
    // New elements are T() (value-initialised)
    void resize(size_t n)
    {
        NET_CHECK(n <= N, "FixedVector resized past its capacity");
        for (size_t i = mSize; i < n; i++)
        {
            mItems[i] = T();
        }
        mSize = n;
    }
    void assign(size_t n, const T& v)
    {
        NET_CHECK(n <= N, "FixedVector assigned past its capacity");
        for (size_t i = 0; i < n; i++)
        {
            mItems[i] = v;
        }
        mSize = n;
    }
    iterator erase(iterator at)
    {
        NET_CHECK(at >= begin() && at < end(), "FixedVector erase outside it");
        for (iterator i = at; i + 1 < end(); i++)
        {
            *i = *(i + 1);
        }
        mSize--;
        return at;
    }
    iterator erase(iterator first, iterator last) // [first, last), as remove_if leaves it
    {
        NET_CHECK(first >= begin() && first <= last && last <= end(), "FixedVector erase outside it");
        const iterator kept = std::move(last, end(), first);
        mSize = (size_t)(kept - begin());
        return first;
    }
    T& operator[](size_t i)
    {
        NET_CHECK(i < mSize, "FixedVector index out of range");
        return mItems[i];
    }
    const T& operator[](size_t i) const
    {
        NET_CHECK(i < mSize, "FixedVector index out of range");
        return mItems[i];
    }
    T& back()
    {
        return (*this)[mSize - 1];
    }
    const T& back() const
    {
        return (*this)[mSize - 1];
    }
    T* data()
    {
        return mItems;
    }
    const T* data() const
    {
        return mItems;
    }
    iterator begin()
    {
        return mItems;
    }
    iterator end()
    {
        return mItems + mSize;
    }
    const_iterator begin() const
    {
        return mItems;
    }
    const_iterator end() const
    {
        return mItems + mSize;
    }

  private:
    T mItems[N] = {};
    size_t mSize = 0;
};

// Up to N keys, each with a value, kept inside it: std::unordered_map's subset the netcode uses (find, [], insert, erase,
// count, iteration in no particular order, as std::unordered_map's). Open addressing with linear probing in twice N
// slots (a power of two), backward-shift deletion: no tombstones, so a long game's inserts and erases don't slow it.
// Keys have a std::hash. More than N keys is a NET_CHECK failure
template <class K, class V, size_t N>
class FixedMap
{
    static constexpr size_t Slots()
    {
        size_t s = 1;
        while (s < 2 * N)
        {
            s *= 2;
        }
        return s;
    }
    static const size_t kSlots = Slots();

  public:
    struct Entry
    {
        K first;
        V second;
    };
    template <class E, class M>
    class Iter
    {
      public:
        Iter(M* map, size_t at) : mMap(map), mAt(at)
        {
            Skip();
        }
        E& operator*() const
        {
            return mMap->mEntries[mAt];
        }
        E* operator->() const
        {
            return &mMap->mEntries[mAt];
        }
        Iter& operator++()
        {
            mAt++;
            Skip();
            return *this;
        }
        bool operator==(const Iter& o) const
        {
            return mAt == o.mAt;
        }
        bool operator!=(const Iter& o) const
        {
            return mAt != o.mAt;
        }

      private:
        friend class FixedMap;
        void Skip()
        {
            while (mAt < kSlots && !mMap->mUsed[mAt])
            {
                mAt++;
            }
        }
        M* mMap;
        size_t mAt;
    };
    typedef Iter<Entry, FixedMap> iterator;
    typedef Iter<const Entry, const FixedMap> const_iterator;

    size_t size() const
    {
        return mSize;
    }
    bool empty() const
    {
        return mSize == 0;
    }
    void clear()
    {
        for (size_t i = 0; i < kSlots; i++)
        {
            mUsed[i] = false;
        }
        mSize = 0;
    }
    iterator begin()
    {
        return iterator(this, 0);
    }
    iterator end()
    {
        return iterator(this, kSlots);
    }
    const_iterator begin() const
    {
        return const_iterator(this, 0);
    }
    const_iterator end() const
    {
        return const_iterator(this, kSlots);
    }
    iterator find(const K& k)
    {
        return iterator(this, Find(k));
    }
    const_iterator find(const K& k) const
    {
        return const_iterator(this, Find(k));
    }
    size_t count(const K& k) const
    {
        return Find(k) != kSlots;
    }
    // The value of <k>, value-initialised if it is new
    V& operator[](const K& k)
    {
        return mEntries[Insert(k)].second;
    }
    // {where, whether it is new}: as std::unordered_map::insert, an existing key's value kept
    std::pair<iterator, bool> insert(const Entry& e)
    {
        const size_t had = mSize;
        const size_t at = Insert(e.first);
        if (mSize != had)
        {
            mEntries[at].second = e.second;
        }
        return {iterator(this, at), mSize != had};
    }
    size_t erase(const K& k)
    {
        const size_t at = Find(k);
        if (at == kSlots)
        {
            return 0;
        }
        Remove(at);
        return 1;
    }
    // Removes every entry <pred> holds for. A removal shifts later entries of its run back, one wrapping round from
    // the array's start into its end too: the keys are gathered first, so each is judged once
    template <class P>
    void EraseIf(P pred)
    {
        K doomed[N];
        size_t n = 0;
        for (size_t i = 0; i < kSlots; i++)
        {
            if (mUsed[i] && pred(mEntries[i]))
            {
                doomed[n++] = mEntries[i].first;
            }
        }
        for (size_t i = 0; i < n; i++)
        {
            erase(doomed[i]);
        }
    }

  private:
    static size_t Hash(const K& k)
    {
        uint64_t x = (uint64_t)std::hash<K>()(k);
        x ^= x >> 33;
        x *= 0xff51afd7ed558ccdull;
        x ^= x >> 33;
        return (size_t)x & (kSlots - 1);
    }
    size_t Find(const K& k) const
    {
        for (size_t i = Hash(k);; i = (i + 1) & (kSlots - 1))
        {
            if (!mUsed[i])
            {
                return kSlots;
            }
            if (mEntries[i].first == k)
            {
                return i;
            }
        }
    }
    size_t Insert(const K& k)
    {
        size_t i = Hash(k);
        for (; mUsed[i]; i = (i + 1) & (kSlots - 1))
        {
            if (mEntries[i].first == k)
            {
                return i;
            }
        }
        NET_CHECK(mSize < N, "FixedMap full");
        mUsed[i] = true;
        mEntries[i].first = k;
        mEntries[i].second = V();
        mSize++;
        return i;
    }
    void Remove(size_t at)
    {
        mUsed[at] = false;
        mSize--;
        // Backward shift: each following entry of the run moves into the hole if its home slot doesn't lie between
        // the hole and it
        for (size_t hole = at, i = (at + 1) & (kSlots - 1); mUsed[i]; i = (i + 1) & (kSlots - 1))
        {
            const size_t home = Hash(mEntries[i].first);
            const bool between = hole <= i ? (home > hole && home <= i) : (home > hole || home <= i);
            if (!between)
            {
                mEntries[hole] = mEntries[i];
                mUsed[hole] = true;
                mUsed[i] = false;
                hole = i;
            }
        }
    }

    Entry mEntries[kSlots] = {};
    bool mUsed[kSlots] = {};
    size_t mSize = 0;
};

// Up to N keys, kept inside it: std::unordered_set's (and, where order doesn't matter, std::set's) subset
template <class K, size_t N>
class FixedSet
{
  public:
    size_t size() const
    {
        return mMap.size();
    }
    bool empty() const
    {
        return mMap.empty();
    }
    void clear()
    {
        mMap.clear();
    }
    size_t count(const K& k) const
    {
        return mMap.count(k);
    }
    // {_, whether it is new}, as std::set::insert's second
    std::pair<int, bool> insert(const K& k)
    {
        return {0, mMap.insert({k, Empty{}}).second};
    }
    size_t erase(const K& k)
    {
        return mMap.erase(k);
    }
    template <class F>
    void ForEach(F f) const
    {
        for (const auto& e : mMap)
        {
            f(e.first);
        }
    }

  private:
    struct Empty
    {
    };
    FixedMap<K, Empty, N> mMap;
};

// Up to N keys in order, kept inside it: std::set's subset the netcode uses, iterated in the same order (so code that
// takes the first match finds the same one). Inserts and erases shift the keys after: for sets of a few hundred
template <class K, size_t N>
class SortedSet
{
  public:
    typedef const K* const_iterator;
    size_t size() const
    {
        return mKeys.size();
    }
    bool empty() const
    {
        return mKeys.empty();
    }
    void clear()
    {
        mKeys.clear();
    }
    const K* begin() const
    {
        return mKeys.begin();
    }
    const K* end() const
    {
        return mKeys.end();
    }
    size_t count(const K& k) const
    {
        const K* at = LowerBound(k);
        return at != end() && !(k < *at);
    }
    // {_, whether it is new}, as std::set::insert's second
    std::pair<int, bool> insert(const K& k)
    {
        K* at = LowerBound(k);
        if (at != mKeys.end() && !(k < *at))
        {
            return {0, false};
        }
        const size_t i = (size_t)(at - mKeys.begin());
        mKeys.push_back(k); // the room, NET_CHECKed
        for (size_t j = mKeys.size() - 1; j > i; j--)
        {
            mKeys[j] = mKeys[j - 1];
        }
        mKeys[i] = k;
        return {0, true};
    }
    template <class It>
    void insert(It first, It last)
    {
        for (; first != last; ++first)
        {
            insert(*first);
        }
    }
    // The keys <fill> gives (it calls its argument with each, repeats allowed), in place of these: sorted once, not
    // shifted at each insert
    template <class F>
    void Fill(F fill)
    {
        mKeys.clear();
        fill([this](const K& k) { mKeys.push_back(k); });
        std::sort(mKeys.begin(), mKeys.end());
        mKeys.resize((size_t)(std::unique(mKeys.begin(), mKeys.end()) - mKeys.begin()));
    }
    size_t erase(const K& k)
    {
        K* at = LowerBound(k);
        if (at == mKeys.end() || k < *at)
        {
            return 0;
        }
        mKeys.erase(at);
        return 1;
    }

  private:
    K* LowerBound(const K& k)
    {
        K* lo = mKeys.begin();
        size_t n = mKeys.size();
        while (n)
        {
            const size_t half = n / 2;
            if (lo[half] < k)
            {
                lo += half + 1;
                n -= half + 1;
            }
            else
            {
                n = half;
            }
        }
        return lo;
    }
    const K* LowerBound(const K& k) const
    {
        return const_cast<SortedSet*>(this)->LowerBound(k);
    }
    FixedVector<K, N> mKeys;
};

// Text of at most N - 1 characters, kept inside it: what is longer is cut (a line on the screen, a log's name)
template <size_t N>
class FixedText
{
  public:
    FixedText() = default;
    FixedText(const char* s) // NOLINT(google-explicit-constructor): text from a literal, as std::string takes it
    {
        Set(s);
    }
    void Set(const char* s)
    {
        mLength = 0;
        Append(s);
    }
    void Append(const char* s)
    {
        for (; s && *s && mLength < N - 1; s++)
        {
            mText[mLength++] = *s;
        }
        mText[mLength] = 0;
    }
    // printf-style, appended
    template <class... Args>
    void Format(const char* format, Args... args)
    {
        if (mLength < N - 1)
        {
            const int n = snprintf(mText + mLength, N - mLength, format, args...);
            mLength = n < 0 ? mLength : mLength + (size_t)n < N - 1 ? mLength + (size_t)n : N - 1;
        }
    }
    void Clear()
    {
        Set("");
    }
    static constexpr size_t capacity() // with the terminating 0
    {
        return N;
    }
    const char* c_str() const
    {
        return mText;
    }
    size_t size() const
    {
        return mLength;
    }
    bool empty() const
    {
        return mLength == 0;
    }
    char operator[](size_t i) const
    {
        return i < mLength ? mText[i] : 0;
    }
    bool operator==(const char* s) const
    {
        return strcmp(mText, s ? s : "") == 0;
    }
    template <size_t M>
    bool operator==(const FixedText<M>& o) const
    {
        return strcmp(mText, o.c_str()) == 0;
    }

  private:
    char mText[N] = {};
    size_t mLength = 0;
};
} // namespace net

// port/net core: storage whose size is fixed when it is made, for what runs every frame, and the check that guards its
// bounds. A FixedVector is std::inplace_vector's subset the netcode uses (C++26, not in the toolchains yet): its
// elements live inside it, so filling it never allocates; going past its capacity is a NET_CHECK failure.
#pragma once
#include <stddef.h>
#include <stdio.h>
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

// port/net tests: the fixed-capacity containers (core/fixed.hpp) against the standard ones, over random inserts and
// erases that fill them and wrap their probe runs round the end.
#include "../core/fixed.hpp"
#include "check.hpp"
#include <algorithm>
#include <map>
#include <set>
#include <stdint.h>

int main()
{
    {
        net::FixedVector<int, 4> v;
        CHECK(v.empty() && v.capacity() == 4);
        v.push_back(3);
        v.push_back(1);
        v.push_back(2);
        std::sort(v.begin(), v.end());
        CHECK(v.size() == 3 && v[0] == 1 && v[2] == 3);
        v.erase(v.begin());
        CHECK(v.size() == 2 && v[0] == 2);
        v.resize(4);
        CHECK(v.full() && v[3] == 0 && v[0] == 2);
        v.resize(1);
        CHECK(v.size() == 1 && v[0] == 2);
    }
    {
        net::FixedText<8> t("abc");
        t.Format("%d", 12345); // cut at 7
        CHECK(t == "abc1234" && t.size() == 7);
        t.Clear();
        CHECK(t.empty() && t == "");
    }
    {
        // Keys crowded into few slots' worth of hashes, many erases: the backward shift keeps every key findable
        const size_t kN = 64;
        net::FixedMap<uint32_t, uint32_t, kN> m;
        std::map<uint32_t, uint32_t> ref;
        uint32_t rng = 12345;
        const auto next = [&] { return rng = rng * 1103515245u + 12345u, rng >> 8; };
        for (int step = 0; step < 200000; step++)
        {
            const uint32_t k = next() % 200;
            if (next() % 3 && ref.size() < kN)
            {
                m[k] = (uint32_t)step;
                ref[k] = (uint32_t)step;
            }
            else
            {
                CHECK(m.erase(k) == ref.erase(k));
            }
            CHECK(m.size() == ref.size());
            if (step % 997 == 0)
            {
                for (const auto& e : ref)
                {
                    const auto it = m.find(e.first);
                    CHECK(it != m.end() && it->second == e.second);
                }
                size_t seen = 0;
                for (const auto& e : m)
                {
                    CHECK(ref.count(e.first) && ref[e.first] == e.second);
                    seen++;
                }
                CHECK(seen == ref.size());
                // Every odd key out at once
                m.EraseIf([](const auto& e) { return e.first % 2; });
                for (auto it = ref.begin(); it != ref.end();)
                {
                    it = it->first % 2 ? ref.erase(it) : std::next(it);
                }
                CHECK(m.size() == ref.size());
            }
        }
        CHECK(m.insert({7, 1}).second == !ref.count(7));
    }
    {
        // In std::set's order, through random inserts and erases
        net::SortedSet<uint32_t, 128> s;
        std::set<uint32_t> ref;
        uint32_t rng = 777;
        for (int step = 0; step < 50000; step++)
        {
            rng = rng * 1103515245u + 12345u;
            const uint32_t k = (rng >> 8) % 300;
            if ((rng >> 20) % 2 && ref.size() < 128)
            {
                CHECK(s.insert(k).second == ref.insert(k).second);
            }
            else
            {
                CHECK(s.erase(k) == ref.erase(k));
            }
            CHECK(s.count(k) == ref.count(k));
            CHECK(std::equal(s.begin(), s.end(), ref.begin(), ref.end()));
        }
    }
    {
        net::FixedSet<const void*, 8> s;
        int a, b;
        CHECK(s.insert(&a).second && !s.insert(&a).second && s.insert(&b).second);
        CHECK(s.count(&a) && s.size() == 2);
        CHECK(s.erase(&a) == 1 && !s.count(&a) && s.count(&b));
    }
    printf("test_fixed: OK\n");
    return 0;
}

// reg2client: a client's transport on its own thread (transport.hpp, CreateThreaded). The thread alone touches the
// transport underneath, servicing it continuously, so ENet's acks, resends and pings go out and come in while the game
// thread is busy drawing or simulating; the game thread trades events and sends with it through two bounded lock-free
// rings, one each way, whose packet buffers circulate instead of being allocated.
#include "transport.hpp"
#include "../core/protocol.hpp"
#include <array>
#include <atomic>
#include <chrono>
#include <thread>

namespace
{
long long NowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// One producer thread, one consumer thread; N a power of two
template <class T, size_t N>
class Ring
{
    static_assert((N & (N - 1)) == 0, "a power of two");

  public:
    // The slot to fill, or null when the ring is full
    T* Back()
    {
        const size_t tail = mTail.load(std::memory_order_relaxed);
        return tail - mHead.load(std::memory_order_acquire) < N ? &mSlots[tail & (N - 1)] : nullptr;
    }
    void Push()
    {
        mTail.store(mTail.load(std::memory_order_relaxed) + 1, std::memory_order_release);
    }
    // The oldest slot, or null when the ring is empty
    T* Front()
    {
        const size_t head = mHead.load(std::memory_order_relaxed);
        return head != mTail.load(std::memory_order_acquire) ? &mSlots[head & (N - 1)] : nullptr;
    }
    void Pop()
    {
        mHead.store(mHead.load(std::memory_order_relaxed) + 1, std::memory_order_release);
    }
    T& Slot(size_t i) // before either thread uses the ring
    {
        return mSlots[i];
    }

  private:
    std::array<T, N> mSlots{};
    alignas(64) std::atomic<size_t> mHead{0};
    alignas(64) std::atomic<size_t> mTail{0};
};

struct Outgoing
{
    enum Type
    {
        kSend,
        kFlush,
        kDisconnect,
    };
    Type type = kSend;
    uint32_t peer = 0;
    uint8_t channel = 0;
    bool reliable = false;
    std::vector<uint8_t> data;
};

// A few seconds of a client's traffic each way (a snapshot's parts and a ping per tick in, a command per tick out)
const size_t kRingSize = 256;
// How long the thread waits on the network before it looks for sends again: the most a send waits
const int kServiceMs = 1;

class ThreadedTransport : public net::Transport
{
  public:
    explicit ThreadedTransport(net::Transport* inner) : mInner(inner), mReserved(Reserve()), mThread([this] { Run(); })
    {
    }
    ~ThreadedTransport() override
    {
        mStop.store(true, std::memory_order_relaxed);
        mThread.join();
        Drain(); // a leave's last sends and its disconnect
        delete mInner;
    }

    bool Poll(net::TransportEvent& event) override
    {
        net::TransportEvent* in = mIn.Front();
        if (!in)
        {
            return false;
        }
        event.type = in->type;
        event.peer = in->peer;
        event.channel = in->channel;
        event.receivedMs = in->receivedMs;
        event.data.swap(in->data); // the caller's old buffer goes back round
        mIn.Pop();
        return true;
    }

    bool Send(uint32_t peer, uint8_t channel, const void* data, size_t size, bool reliable) override
    {
        // What the transport underneath refuses (enet_peer_send past the host's packet cap), refused here at once
        if ((!reliable && size > net::MaxPayload()) || size > net::kMaxPacket)
        {
            return false;
        }
        Outgoing* out = mOut.Back();
        if (!out)
        {
            return false;
        }
        out->type = Outgoing::kSend;
        out->peer = peer;
        out->channel = channel;
        out->reliable = reliable;
        out->data.assign((const uint8_t*)data, (const uint8_t*)data + size);
        mOut.Push();
        return true;
    }

    void Flush() override
    {
        Queue(Outgoing::kFlush, 0);
    }

    void Disconnect(uint32_t peer) override
    {
        Queue(Outgoing::kDisconnect, peer);
    }

    uint32_t RoundTripMs(uint32_t) const override
    {
        return mRtt.load(std::memory_order_relaxed);
    }

  private:
    // Every slot's buffer a packet's payload, before the thread starts: the steady traffic (snapshot parts, pings,
    // commands) never grows one; a bigger reliable message grows its buffer once
    bool Reserve()
    {
        for (size_t i = 0; i < kRingSize; i++)
        {
            mIn.Slot(i).data.reserve(net::kMaxPayload);
            mOut.Slot(i).data.reserve(net::kMaxPayload);
        }
        return true;
    }

    void Queue(Outgoing::Type type, uint32_t peer)
    {
        if (Outgoing* out = mOut.Back())
        {
            out->type = type;
            out->peer = peer;
            mOut.Push();
        }
    }

    // On the thread (or once it has stopped): the game thread's sends, in order
    void Drain()
    {
        while (Outgoing* out = mOut.Front())
        {
            switch (out->type)
            {
                case Outgoing::kSend:
                    mInner->Send(out->peer, out->channel, out->data.data(), out->data.size(), out->reliable);
                    break;
                case Outgoing::kFlush:
                    mInner->Flush();
                    break;
                case Outgoing::kDisconnect:
                    mInner->Disconnect(out->peer);
                    break;
            }
            mOut.Pop();
        }
    }

    void Run()
    {
        while (!mStop.load(std::memory_order_relaxed))
        {
            Drain();
            net::TransportEvent* in = mIn.Back();
            if (!in)
            {
                // The game thread is behind: ENet keeps what comes meanwhile
                std::this_thread::sleep_for(std::chrono::milliseconds(kServiceMs));
                continue;
            }
            if (mInner->Wait(*in, kServiceMs))
            {
                in->receivedMs = NowMs();
                mIn.Push();
            }
            mRtt.store(mInner->RoundTripMs(0), std::memory_order_relaxed);
        }
    }

    net::Transport* mInner;
    Ring<net::TransportEvent, kRingSize> mIn;
    Ring<Outgoing, kRingSize> mOut;
    std::atomic<uint32_t> mRtt{0};
    std::atomic<bool> mStop{false};
    bool mReserved;
    std::thread mThread; // last: it starts once the rest is built
};
} // namespace

net::Transport* net::CreateThreaded(Transport* inner)
{
    return inner ? new ThreadedTransport(inner) : nullptr;
}

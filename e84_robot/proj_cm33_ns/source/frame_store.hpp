#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

template <size_t SlotSize, size_t NSlots, typename Lock>
class FrameStore {
    static_assert(NSlots >= 3, "need receiving + ready + processing slots");
public:
    struct Frame { const uint8_t *data; uint32_t len; uint32_t seq; uint32_t t_ms; };
    struct Stats { uint32_t received; uint32_t bytes; uint32_t too_big;
                   uint32_t used; uint32_t dropped; };

    /* RAII hold on one frame. Obtained only through FrameStore::lease(). */
    class Lease {
    public:
        ~Lease() { if (have_) { s_.release(); } }
        Lease(Lease &&o) noexcept : s_(o.s_), f_(o.f_), have_(o.have_) { o.have_ = false; }
        Lease(const Lease &) = delete;
        Lease &operator=(const Lease &) = delete;
        Lease &operator=(Lease &&) = delete;

        explicit operator bool() const { return have_; }
        const Frame &frame() const { return f_; }
    private:
        friend FrameStore;                       /* only the store can create one */
        explicit Lease(FrameStore &s) : s_(s), f_(), have_(s.take(f_)) {}
        FrameStore &s_;
        Frame f_;                                /* before have_: take() fills it first */
        bool have_;
    };

    /* producer side */
    bool push(const uint8_t *src, uint32_t len, uint32_t now_ms)
    {
        ++stats_.received;
        stats_.bytes += len;
        if (len > SlotSize) { ++stats_.too_big; ++stats_.dropped; return false; }

        size_t s;
        { Lock l; s = 0; while (int(s + 1) == ready_ || int(s + 1) == busy_) { ++s; } }

        memcpy(slots_[s].data, src, len);
        slots_[s].len  = len;
        slots_[s].seq  = ++seq_;
        slots_[s].t_ms = now_ms;

        Lock l;
        if (ready_ != 0) { ++stats_.dropped; }
        ready_ = int(s + 1);
        return true;
    }

    /* consumer side: the only way to read a frame; empty if none is ready */
    __attribute__((warn_unused_result)) Lease lease() { return Lease(*this); }

    Stats stats() const { return stats_; }

private:
    bool take(Frame &out)
    {
        Lock l;
        if (ready_ == 0 || busy_ != 0) { return false; }
        busy_  = ready_;
        ready_ = 0;
        const Slot &sl = slots_[busy_ - 1];
        out = Frame{ sl.data, sl.len, sl.seq, sl.t_ms };
        return true;
    }

    void release() { Lock l; busy_ = 0; ++stats_.used; }

    struct Slot { uint32_t len; uint32_t seq; uint32_t t_ms; uint8_t data[SlotSize]; };
    Slot slots_[NSlots];
    volatile int ready_ = 0;
    volatile int busy_  = 0;
    uint32_t seq_ = 0;
    Stats stats_{};
};

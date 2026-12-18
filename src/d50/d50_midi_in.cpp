// SPDX-License-Identifier: GPL-3.0-or-later
#include "d50/d50_midi_in.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <mutex>
#include <vector>

#ifdef D50_HAVE_ALSA
#include "RtMidi.h"
#endif

void D50_MidiQueue::push(const uint8_t* msg, int len, int midi_channel) {
    if (!msg || len < 2) return;
    const uint8_t status = msg[0];
    if ((status & 0xF0) < 0x80 || status >= 0xF0) return;  // channel voice only
    if (channel() != 0 && channel() != midi_channel) return;
    const int type = status & 0xF0;
    const int need = (type == 0xC0 || type == 0xD0) ? 2 : 3;
    if (len < need) return;
    const uint32_t tail = tail_.load(std::memory_order_relaxed);
    if (tail - head_.load(std::memory_order_acquire) >= kCapacity) return;
    D50_MidiEvent& e = ring_[tail & kMask];
    e.status = status;
    e.d1 = msg[1];
    e.d2 = need == 3 ? msg[2] : 0;
    e.len = static_cast<uint8_t>(need);
    tail_.store(tail + 1, std::memory_order_release);
}

bool D50_MidiQueue::pop(D50_MidiEvent& out) {
    const uint32_t head = head_.load(std::memory_order_relaxed);
    if (head == tail_.load(std::memory_order_acquire)) return false;
    out = ring_[head & kMask];
    head_.store(head + 1, std::memory_order_release);
    return true;
}

struct D50_MidiHub::Impl {
    std::mutex mu;
    std::vector<D50_MidiQueue*> sinks;
    bool closing = false;
    D50_MidiHub* owner = nullptr;
#ifdef D50_HAVE_ALSA
    std::unique_ptr<rt::midi::RtMidiIn> in;
    bool open = false;

    static void callback(double, std::vector<unsigned char>* message, void* user) {
        if (!message) return;
        Impl* self = static_cast<Impl*>(user);
        if (!self || message->size() < 2) return;
        const uint8_t* m = message->data();
        const int st = m[0];
        if (st >= 0xF0) return;
        const int ch = (st & 0x0F) + 1;
        const int len = static_cast<int>(message->size());
        std::lock_guard<std::mutex> lk(self->mu);
        if (self->closing) return;
        for (D50_MidiQueue* q : self->sinks)
            if (q) q->push(m, len, ch);
    }
#endif

    ~Impl() { close(); }

    void close() {
#ifdef D50_HAVE_ALSA
        if (in) {
            try { in->closePort(); } catch (...) {}
            in.reset();
        }
        open = false;
#endif
    }
};

namespace {
std::mutex g_hub_mu;
std::weak_ptr<D50_MidiHub> g_hub;
}

D50_MidiHub::D50_MidiHub(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {
#ifdef D50_HAVE_ALSA
    try {
        auto in = std::make_unique<rt::midi::RtMidiIn>();
        in->setClientName("MockbaMod");
        in->ignoreTypes(true, true, true);       // ignore SysEx, timing, sense
        in->setCallback(&Impl::callback, impl_.get());
        in->openVirtualPort("Dee-50+");
        impl_->in = std::move(in);
        impl_->open = true;
    } catch (...) {
        impl_->in.reset();
        impl_->open = false;
    }
#else
    (void)impl_;
#endif
}

D50_MidiHub::~D50_MidiHub() {
    if (!impl_) return;
    {
        std::lock_guard<std::mutex> lk(impl_->mu);
        impl_->closing = true;
        impl_->sinks.clear();
    }
    impl_->close();
}

std::shared_ptr<D50_MidiHub> D50_MidiHub::acquire(bool* created) {
    std::lock_guard<std::mutex> lk(g_hub_mu);
    if (auto h = g_hub.lock()) {
        if (created) *created = false;
        return h;
    }
    std::unique_ptr<D50_MidiHub::Impl> impl(new D50_MidiHub::Impl());
    auto h = std::shared_ptr<D50_MidiHub>(new D50_MidiHub(std::move(impl)));
    impl = nullptr;
    g_hub = h;
    if (created) *created = true;
    return h;
}

void D50_MidiHub::add(D50_MidiQueue* queue) {
    std::lock_guard<std::mutex> lk(impl_->mu);
    if (!queue || impl_->closing) return;
    if (std::find(impl_->sinks.begin(), impl_->sinks.end(), queue) ==
        impl_->sinks.end())
        impl_->sinks.push_back(queue);
}

void D50_MidiHub::remove(D50_MidiQueue* queue) {
    std::lock_guard<std::mutex> lk(impl_->mu);
    auto& v = impl_->sinks;
    v.erase(std::remove(v.begin(), v.end(), queue), v.end());
}

bool D50_MidiHub::is_open() const {
#ifdef D50_HAVE_ALSA
    return impl_ && impl_->open;
#else
    return false;
#endif
}

int D50_MidiHub::sink_count() const {
    if (!impl_) return 0;
    std::lock_guard<std::mutex> lk(impl_->mu);
    return static_cast<int>(impl_->sinks.size());
}

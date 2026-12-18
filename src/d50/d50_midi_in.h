// SPDX-License-Identifier: GPL-3.0-or-later
//
// Shared external MIDI input for all D-50+ instances in one host process.
// The first instance creates the ALSA virtual port "MockbaMod:Dee-50+"; the
// last instance closes it. RtMidi's callback thread only enqueues events into
// a per-instance SPSC ring; the audio thread drains it.
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>

struct D50_MidiEvent {
    uint8_t status = 0;
    uint8_t d1 = 0;
    uint8_t d2 = 0;
    uint8_t len = 0;
};

class D50_MidiQueue {
public:
    static constexpr uint32_t kCapacity = 512;
    static constexpr uint32_t kMask = kCapacity - 1;

    // 0 = All channels, 1..16 = exact MIDI channel (status low nibble + 1).
    void set_channel(int ch) { channel_.store(ch, std::memory_order_relaxed); }
    int channel() const { return channel_.load(std::memory_order_relaxed); }

    // Producer: RtMidi callback thread only.
    void push(const uint8_t* msg, int len, int midi_channel);

    // Consumer: audio thread only.
    bool pop(D50_MidiEvent& out);

private:
    std::atomic<int> channel_{0};
    std::atomic<uint32_t> head_{0};
    std::atomic<uint32_t> tail_{0};
    D50_MidiEvent ring_[kCapacity] = {};
};

class D50_MidiHub {
public:
    static std::shared_ptr<D50_MidiHub> acquire(bool* created = nullptr);
    ~D50_MidiHub();

    void add(D50_MidiQueue* queue);
    void remove(D50_MidiQueue* queue);
    bool is_open() const;
    int sink_count() const;

    D50_MidiHub(const D50_MidiHub&) = delete;
    D50_MidiHub& operator=(const D50_MidiHub&) = delete;

private:
    struct Impl;
    explicit D50_MidiHub(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

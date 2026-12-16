// reG2's sound counters (port/src/net_hooks.hpp): the host's sound and mixer fill them, a client's sound log reads them.
#pragma once
#include "decomp.hpp"

namespace reg2client
{
struct PortSoundStats
{
    enum
    {
        kSprite,
        kWeapon,
        kCollision,
        kOther,
        kReleasing, // AddReleasingSounds: a sound fading out, asked for again
        kKinds
    };
    u32 requests[2][kKinds]; // AddSampleToRequestedQueue
    u32 queueFull[2]; // quieter than the queue's quietest, the queue full
    u32 outOfRange[2]; // beyond its range (CalculateDistance)
    u32 silent[2]; // at volume 0 (VolCalc)
    u32 frames, pausedFrames, noListenerFrames; // ServiceSoundEffects: paused (or the results), no camera entity
    u32 resimTicks, resimPaused, resimOff; // a client's resimulated ticks: with the restored sound paused, or off (no pass)
    u32 started, refused, badSample, noRate; // ProcessActiveQueues' new samples: started, InitSampleForType said no...
    u32 busyMax; // channels playing at a frame's end, the most
    u32 entityAdds, entityFrees, addFails, cameraRefused; // AddSoundObject, FreeSoundEntry: a full table, a second camera
    u32 cryAsked, cryFar, crySilent, cryFull, cryStarted, cryCut; // a player's death cry: asked for, unheard, started, stopped early
};

struct PortMixerStats
{
    u32 starts, emptyStarts; // AIL_start_sample, of them with no data
    u32 callbacks, frames; // the audio device's callbacks and the frames they asked for
    u32 voicesMax; // samples playing in a callback, the most
    u32 streams; // streams playing now
    float peak; // the loudest output sample, before the clamp
    bool open, paused; // the device
    const char* driver;
};
} // namespace reg2client

// The ring between the game, which writes, and the device, which pulls. One thread on each side.
#include "speaker.h"

#include <math.h>
#include <stdatomic.h>

#define RING_FRAMES 16384u
#define RING_MASK (RING_FRAMES - 1u)
// Frames over which sound fades out before the ring runs dry, and back in.
#define FADE_FRAMES 256u
// Frames that must be ready before sound returns, so that a struggling game does not stutter.
#define RESUME_FRAMES 1024u
#define AUDIBLE 0.001f
#define LONGEST_DRAIN_MS 300u
#define DRAIN_STEP_MS 5u

static float ring[RING_FRAMES][SPEAKER_CHANNELS];
static atomic_uint_fast64_t written;
static atomic_uint_fast64_t pulled;
static atomic_uint_fast64_t underruns;
static atomic_bool playing;

// Only the device touches these.
static float gain;
static bool dry = true;

void speaker_pull(float *out, size_t frames) {
    uint_fast64_t at = atomic_load_explicit(&pulled, memory_order_relaxed);
    uint_fast64_t left = atomic_load_explicit(&written, memory_order_acquire) - at;
    const float step = 1.0f / (float)FADE_FRAMES;
    float peak = 0.0f;
    if (left >= RESUME_FRAMES) dry = false;
    for (size_t i = 0; i < frames; i++, out += SPEAKER_CHANNELS) {
        if (dry || left == 0) {
            if (!dry && peak > AUDIBLE) atomic_fetch_add_explicit(&underruns, 1u, memory_order_relaxed);
            dry = true;
            gain = 0.0f;
            out[0] = 0.0f;
            out[1] = 0.0f;
            continue;
        }
        const float most = left < FADE_FRAMES ? (float)left * step : 1.0f;
        gain = fminf(gain + step, most);
        const float *frame = ring[at & RING_MASK];
        peak = fmaxf(fabsf(frame[0]), fabsf(frame[1]));
        out[0] = frame[0] * gain;
        out[1] = frame[1] * gain;
        at++;
        left--;
    }
    atomic_store_explicit(&pulled, at, memory_order_release);
}

void speaker_started(void) {
    atomic_store_explicit(&pulled, atomic_load_explicit(&written, memory_order_acquire), memory_order_release);
    gain = 0.0f;
    dry = true;
    atomic_store_explicit(&playing, true, memory_order_release);
}

void speaker_stopped(void) { atomic_store_explicit(&playing, false, memory_order_release); }

// Called by the game.

void freeski_speaker_open(void) { device_open(); }

uint64_t freeski_speaker_queued(void) {
    return atomic_load_explicit(&written, memory_order_relaxed) - atomic_load_explicit(&pulled, memory_order_acquire);
}

// Lets what is written play out, then lets go of the device.
void freeski_speaker_close(void) {
    for (uint32_t ms = 0; ms < LONGEST_DRAIN_MS && atomic_load_explicit(&playing, memory_order_acquire); ms += DRAIN_STEP_MS) {
        if (freeski_speaker_queued() == 0) break;
        device_rest(DRAIN_STEP_MS);
    }
    device_close();
}

bool freeski_speaker_playing(void) { return atomic_load_explicit(&playing, memory_order_acquire); }

// Adds interleaved samples and drops what does not fit.
void freeski_speaker_write(const float *samples, size_t count) {
    uint_fast64_t at = atomic_load_explicit(&written, memory_order_relaxed);
    const uint64_t room = RING_FRAMES - freeski_speaker_queued();
    uint64_t frames = count / SPEAKER_CHANNELS;
    if (frames > room) frames = room;
    for (uint64_t i = 0; i < frames; i++, at++) {
        ring[at & RING_MASK][0] = samples[i * SPEAKER_CHANNELS];
        ring[at & RING_MASK][1] = samples[i * SPEAKER_CHANNELS + 1];
    }
    atomic_store_explicit(&written, at, memory_order_release);
}

bool freeski_speaker_in_front(void) { return device_in_front(); }

uint64_t freeski_speaker_pulled(void) { return atomic_load_explicit(&pulled, memory_order_relaxed); }

uint64_t freeski_speaker_underruns(void) { return atomic_load_explicit(&underruns, memory_order_relaxed); }

// Stands in for the device in tests; never call it while a device is open.
void freeski_speaker_pull(float *out, size_t count) { speaker_pull(out, count / SPEAKER_CHANNELS); }

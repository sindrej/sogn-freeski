// Sound output shared by the platforms: speaker.c holds the ring between the game and the device,
// and one speaker_*.c or speaker_mac.m per platform holds the device.
#ifndef FREESKI_SPEAKER_H
#define FREESKI_SPEAKER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The device always gets interleaved 32-bit float at this rate; the system converts.
#define SPEAKER_RATE 48000u
#define SPEAKER_CHANNELS 2u

// Called by the device.

// Fills `frames` frames, fading to silence before the ring runs dry. Never waits or allocates.
void speaker_pull(float *out, size_t frames);
// Drops old sound just before a device starts pulling.
void speaker_started(void);
// Tells the game that nothing pulls any more. Call it before stopping the device.
void speaker_stopped(void);

// Provided by each platform; none of them waits for a device.

void device_open(void);
void device_close(void);
bool device_in_front(void);
void device_rest(uint32_t milliseconds);

#endif

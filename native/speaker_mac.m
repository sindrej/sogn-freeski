// macOS: the default output unit, which converts to any sample rate. Everything that can wait for
// the system runs on its own queue, so the game never does.
#include "speaker.h"

#import <AppKit/AppKit.h>
#import <AudioToolbox/AudioToolbox.h>
#import <CoreAudio/CoreAudio.h>
#include <unistd.h>

#define RETRY_SECONDS 2
#define LONGEST_CLOSE_SECONDS 1
// The most frames the system may ask for at once, also when it saves power.
#define MOST_FRAMES 4096u

static dispatch_queue_t queue;

// Only the queue touches these.
static AudioUnit unit;
static bool wanted;
static bool retrying;

static OSStatus render(void *ref, AudioUnitRenderActionFlags *flags, const AudioTimeStamp *time, UInt32 bus, UInt32 frames, AudioBufferList *data) {
    (void)ref;
    (void)flags;
    (void)time;
    (void)bus;
    AudioBuffer *buffer = &data->mBuffers[0];
    const UInt32 room = buffer->mDataByteSize / (SPEAKER_CHANNELS * (UInt32)sizeof(float));
    speaker_pull(buffer->mData, frames < room ? frames : room);
    return noErr;
}

static AudioObjectPropertyAddress global_property(AudioObjectPropertySelector selector) {
    return (AudioObjectPropertyAddress){
        .mSelector = selector,
        .mScope = kAudioObjectPropertyScopeGlobal,
        .mElement = kAudioObjectPropertyElementMain,
    };
}

static bool has_device(void) {
    const AudioObjectPropertyAddress address = global_property(kAudioHardwarePropertyDefaultOutputDevice);
    AudioDeviceID device = kAudioObjectUnknown;
    UInt32 size = sizeof device;
    return AudioObjectGetPropertyData(kAudioObjectSystemObject, &address, 0, NULL, &size, &device) == noErr && device != kAudioObjectUnknown;
}

static void drop_unit(void) {
    if (unit == NULL) return;
    speaker_stopped();
    AudioOutputUnitStop(unit);
    AudioUnitUninitialize(unit);
    AudioComponentInstanceDispose(unit);
    unit = NULL;
}

static bool prepare(AudioUnit fresh) {
    const AudioStreamBasicDescription format = {
        .mSampleRate = SPEAKER_RATE,
        .mFormatID = kAudioFormatLinearPCM,
        .mFormatFlags = kAudioFormatFlagsNativeFloatPacked,
        .mBytesPerPacket = SPEAKER_CHANNELS * sizeof(float),
        .mFramesPerPacket = 1,
        .mBytesPerFrame = SPEAKER_CHANNELS * sizeof(float),
        .mChannelsPerFrame = SPEAKER_CHANNELS,
        .mBitsPerChannel = 8 * sizeof(float),
    };
    const AURenderCallbackStruct callback = { .inputProc = render };
    const UInt32 most = MOST_FRAMES;
    return AudioUnitSetProperty(fresh, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &format, sizeof format) == noErr
        && AudioUnitSetProperty(fresh, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, &most, sizeof most) == noErr
        && AudioUnitSetProperty(fresh, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &callback, sizeof callback) == noErr
        && AudioUnitInitialize(fresh) == noErr;
}

static bool make_unit(void) {
    const AudioComponentDescription description = {
        .componentType = kAudioUnitType_Output,
        .componentSubType = kAudioUnitSubType_DefaultOutput,
        .componentManufacturer = kAudioUnitManufacturer_Apple,
    };
    AudioComponent component = AudioComponentFindNext(NULL, &description);
    AudioUnit fresh = NULL;
    if (component == NULL || AudioComponentInstanceNew(component, &fresh) != noErr) return false;
    if (prepare(fresh)) {
        speaker_started();
        if (AudioOutputUnitStart(fresh) == noErr) {
            unit = fresh;
            return true;
        }
        speaker_stopped();
        AudioUnitUninitialize(fresh);
    }
    AudioComponentInstanceDispose(fresh);
    return false;
}

// Starts afresh on whatever device is the default now, and tries again later if it is not ready.
// Without a device it waits for one to be announced.
static void restart(void) {
    drop_unit();
    if (!wanted || !has_device() || make_unit() || retrying) return;
    retrying = true;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, RETRY_SECONDS * (int64_t)NSEC_PER_SEC), queue, ^{
        retrying = false;
        if (unit == NULL) restart();
    });
}

static void listen_for(AudioObjectPropertySelector selector) {
    const AudioObjectPropertyAddress address = global_property(selector);
    AudioObjectAddPropertyListenerBlock(kAudioObjectSystemObject, &address, queue, ^(UInt32 count, const AudioObjectPropertyAddress *changed) {
        (void)count;
        (void)changed;
        restart();
    });
}

void device_open(void) {
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        queue = dispatch_queue_create("freeski.speaker", DISPATCH_QUEUE_SERIAL);
        dispatch_async(queue, ^{
            listen_for(kAudioHardwarePropertyDefaultOutputDevice);
            listen_for(kAudioHardwarePropertyServiceRestarted);
        });
    });
    dispatch_async(queue, ^{
        if (wanted) return;
        wanted = true;
        restart();
    });
}

void device_close(void) {
    if (queue == nil) return;
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    dispatch_async(queue, ^{
        wanted = false;
        drop_unit();
        dispatch_semaphore_signal(done);
    });
    dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, LONGEST_CLOSE_SECONDS * (int64_t)NSEC_PER_SEC));
}

bool device_in_front(void) { return NSApp == nil || NSApp.active; }

void device_rest(uint32_t milliseconds) { usleep(milliseconds * 1000u); }

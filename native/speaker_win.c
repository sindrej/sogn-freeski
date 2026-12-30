// Windows: shared-mode WASAPI, driven by the device's event on a thread of its own, so the game
// never waits for the system. The system converts to the device's sample rate.
#ifndef COBJMACROS
#define COBJMACROS
#endif
#include "speaker.h"

#include <windows.h>
#include <mmreg.h>
#include <objbase.h>
#include <audioclient.h>
#include <avrt.h>
#include <mmdeviceapi.h>
#include <string.h>

// In units of 100 nanoseconds; the system rounds it up to what the device needs.
#define BUFFER_TIME 200000
#define RETRY_MS 2000u
// A device that asks for nothing this long has stopped working.
#define STALLED_MS 2000u
#define LONGEST_CLOSE_MS 1000u

// The headers only declare these, and which library defines them varies between SDKs.
static const GUID CLASS_ENUMERATOR = { 0xBCDE0395, 0xE52F, 0x467C, { 0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E } };
static const GUID ID_ENUMERATOR = { 0xA95664D2, 0x9614, 0x4F35, { 0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6 } };
static const GUID ID_CLIENT = { 0x1CB9AD4C, 0xDBFA, 0x4C32, { 0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2 } };
static const GUID ID_RENDER = { 0xF294ACFC, 0x3146, 0x4483, { 0xA7, 0xBF, 0xAD, 0xDC, 0xA7, 0xC2, 0x60, 0xE2 } };
static const GUID ID_NOTIFICATION = { 0x7991EEC9, 0x7E89, 0x4D85, { 0x83, 0x90, 0x6C, 0x70, 0x3C, 0xEC, 0x60, 0xC0 } };
static const GUID ID_UNKNOWN = { 0x00000000, 0x0000, 0x0000, { 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };

static HANDLE thread;
// Tells the thread to end, that the default device is another one, and that the device has room.
static HANDLE quit_event;
static HANDLE changed_event;
static HANDLE room_event;

// A listener that lives as long as the program, so counting references is not needed.

static HRESULT STDMETHODCALLTYPE listener_query(IMMNotificationClient *self, REFIID id, void **out) {
    if (out == NULL) return E_POINTER;
    if (IsEqualGUID(id, &ID_UNKNOWN) || IsEqualGUID(id, &ID_NOTIFICATION)) {
        *out = self;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE listener_add_ref(IMMNotificationClient *self) {
    (void)self;
    return 2;
}

static ULONG STDMETHODCALLTYPE listener_release(IMMNotificationClient *self) {
    (void)self;
    return 1;
}

static HRESULT STDMETHODCALLTYPE listener_state(IMMNotificationClient *self, LPCWSTR device, DWORD state) {
    (void)self;
    (void)device;
    (void)state;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE listener_added(IMMNotificationClient *self, LPCWSTR device) {
    (void)self;
    (void)device;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE listener_removed(IMMNotificationClient *self, LPCWSTR device) {
    (void)self;
    (void)device;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE listener_default(IMMNotificationClient *self, EDataFlow flow, ERole role, LPCWSTR device) {
    (void)self;
    (void)device;
    if (flow == eRender && role == eConsole) SetEvent(changed_event);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE listener_property(IMMNotificationClient *self, LPCWSTR device, const PROPERTYKEY key) {
    (void)self;
    (void)device;
    (void)key;
    return S_OK;
}

static IMMNotificationClientVtbl listener_calls = {
    .QueryInterface = listener_query,
    .AddRef = listener_add_ref,
    .Release = listener_release,
    .OnDeviceStateChanged = listener_state,
    .OnDeviceAdded = listener_added,
    .OnDeviceRemoved = listener_removed,
    .OnDefaultDeviceChanged = listener_default,
    .OnPropertyValueChanged = listener_property,
};
static IMMNotificationClient listener = { .lpVtbl = &listener_calls };

typedef struct Output {
    IAudioClient *client;
    IAudioRenderClient *render;
    UINT32 frames;
    bool started;
} Output;

static void output_close(Output *o) {
    speaker_stopped();
    if (o->started) (void)IAudioClient_Stop(o->client);
    if (o->render != NULL) (void)IAudioRenderClient_Release(o->render);
    if (o->client != NULL) (void)IAudioClient_Release(o->client);
    *o = (Output){ 0 };
}

// Fills what the device has room for; false when the device is gone.
static bool output_fill(Output *o) {
    UINT32 queued = 0;
    if (FAILED(IAudioClient_GetCurrentPadding(o->client, &queued))) return false;
    if (queued >= o->frames) return true;
    const UINT32 room = o->frames - queued;
    BYTE *data = NULL;
    if (FAILED(IAudioRenderClient_GetBuffer(o->render, room, &data))) return false;
    speaker_pull((float *)(void *)data, room);
    return SUCCEEDED(IAudioRenderClient_ReleaseBuffer(o->render, room, 0));
}

static bool output_prepare(Output *o) {
    WAVEFORMATEX format = {
        .wFormatTag = WAVE_FORMAT_IEEE_FLOAT,
        .nChannels = SPEAKER_CHANNELS,
        .nSamplesPerSec = SPEAKER_RATE,
        .nAvgBytesPerSec = SPEAKER_RATE * SPEAKER_CHANNELS * (DWORD)sizeof(float),
        .nBlockAlign = (WORD)(SPEAKER_CHANNELS * sizeof(float)),
        .wBitsPerSample = 8 * sizeof(float),
        .cbSize = 0,
    };
    const DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    return SUCCEEDED(IAudioClient_Initialize(o->client, AUDCLNT_SHAREMODE_SHARED, flags, BUFFER_TIME, 0, &format, NULL))
        && SUCCEEDED(IAudioClient_SetEventHandle(o->client, room_event))
        && SUCCEEDED(IAudioClient_GetBufferSize(o->client, &o->frames))
        && SUCCEEDED(IAudioClient_GetService(o->client, &ID_RENDER, (void **)&o->render));
}

static bool output_open(Output *o, IMMDeviceEnumerator *devices) {
    *o = (Output){ 0 };
    IMMDevice *device = NULL;
    if (FAILED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(devices, eRender, eConsole, &device)) || device == NULL) return false;
    const HRESULT made = IMMDevice_Activate(device, &ID_CLIENT, CLSCTX_ALL, NULL, (void **)&o->client);
    (void)IMMDevice_Release(device);
    if (FAILED(made)) o->client = NULL;
    if (o->client != NULL && output_prepare(o)) {
        (void)ResetEvent(room_event);
        speaker_started();
        if (output_fill(o) && SUCCEEDED(IAudioClient_Start(o->client))) {
            o->started = true;
            return true;
        }
    }
    output_close(o);
    return false;
}

// Keeps the device filled until it fails, or until the quit or change event, whose place is returned.
static DWORD output_play(Output *o, const HANDLE events[3]) {
    for (;;) {
        const DWORD happened = WaitForMultipleObjects(3, events, FALSE, STALLED_MS);
        if (happened != WAIT_OBJECT_0 + 2u) return happened;
        if (!output_fill(o)) return WAIT_TIMEOUT;
    }
}

// Plays on the default device and moves on when it changes or fails, until told to end.
static void play(IMMDeviceEnumerator *devices) {
    const HANDLE events[3] = { quit_event, changed_event, room_event };
    for (;;) {
        Output output;
        DWORD happened = WAIT_TIMEOUT;
        if (output_open(&output, devices)) {
            happened = output_play(&output, events);
            output_close(&output);
        }
        if (happened != WAIT_OBJECT_0 && happened != WAIT_OBJECT_0 + 1u) happened = WaitForMultipleObjects(2, events, FALSE, RETRY_MS);
        if (happened == WAIT_OBJECT_0 || happened == WAIT_FAILED) return;
    }
}

static DWORD WINAPI speaker_thread(LPVOID unused) {
    (void)unused;
    if (FAILED(CoInitializeEx(NULL, COINIT_MULTITHREADED))) return 0;
    IMMDeviceEnumerator *devices = NULL;
    if (SUCCEEDED(CoCreateInstance(&CLASS_ENUMERATOR, NULL, CLSCTX_ALL, &ID_ENUMERATOR, (void **)&devices)) && devices != NULL) {
        DWORD task = 0;
        const HANDLE boost = AvSetMmThreadCharacteristicsW(L"Games", &task);
        const HRESULT listening = IMMDeviceEnumerator_RegisterEndpointNotificationCallback(devices, &listener);
        play(devices);
        if (SUCCEEDED(listening)) (void)IMMDeviceEnumerator_UnregisterEndpointNotificationCallback(devices, &listener);
        if (boost != NULL) (void)AvRevertMmThreadCharacteristics(boost);
        (void)IMMDeviceEnumerator_Release(devices);
    }
    CoUninitialize();
    return 0;
}

static void close_event(HANDLE *event) {
    if (*event != NULL) (void)CloseHandle(*event);
    *event = NULL;
}

static void close_events(void) {
    close_event(&quit_event);
    close_event(&changed_event);
    close_event(&room_event);
}

void device_open(void) {
    if (thread != NULL) return;
    quit_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    changed_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    room_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (quit_event != NULL && changed_event != NULL && room_event != NULL) thread = CreateThread(NULL, 0, speaker_thread, NULL, 0, NULL);
    if (thread == NULL) close_events();
}

void device_close(void) {
    if (thread == NULL) return;
    (void)SetEvent(quit_event);
    // A thread stuck in the system keeps its handles; the program is about to end.
    if (WaitForSingleObject(thread, LONGEST_CLOSE_MS) != WAIT_OBJECT_0) return;
    (void)CloseHandle(thread);
    thread = NULL;
    close_events();
}

bool device_in_front(void) {
    DWORD process = 0;
    const HWND window = GetForegroundWindow();
    return window != NULL && GetWindowThreadProcessId(window, &process) != 0 && process == GetCurrentProcessId();
}

void device_rest(uint32_t milliseconds) { Sleep(milliseconds); }

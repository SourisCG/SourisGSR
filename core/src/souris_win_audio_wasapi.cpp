// SourisGSR — WASAPI audio subsystem for Windows 11.
// Supports:
// 1. System Loopback (speakers/headphones output capture)
// 2. Microphone / line-in capture
// 3. Device enumeration (friendly names)
// 4. Exact SoundDevice API implementation for gsr pipeline parity

#ifdef _WIN32

#include "../include/sound.h"
#include "../include/souris_win_audio.h"
#include "../include/log.h"
#include "../include/utils.h"

#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <math.h>

typedef struct {
    IAudioClient *client;
    IAudioCaptureClient *capture;
    HANDLE event;
    WAVEFORMATEX *mix_format;
    bool is_loopback;

    unsigned int target_channels;
    unsigned int target_frame_size;
    gsr_audio_format target_format;

    uint8_t *output_buffer;
    size_t output_buffer_bytes;

    uint8_t *staging_buffer;
    size_t staging_bytes;
    size_t staging_capacity;

    double latency_seconds;
} wasapi_handle;

static int audio_format_bytes(gsr_audio_format format) {
    switch (format) {
        case GSR_AUDIO_FORMAT_S16: return 2;
        case GSR_AUDIO_FORMAT_S32: return 4;
        case GSR_AUDIO_FORMAT_F32: return 4;
        default: return 2;
    }
}

extern "C" {

int souris_win_audio_available(souris_win_audio_kind kind) {
    (void)kind;
    return 0; // WASAPI is supported natively on Windows
}

const char* souris_win_audio_kind_name(souris_win_audio_kind kind) {
    switch (kind) {
        case SOURIS_WIN_AUDIO_SYSTEM_LOOPBACK: return "wasapi_loopback";
        case SOURIS_WIN_AUDIO_MIC: return "wasapi_mic";
        case SOURIS_WIN_AUDIO_APP_LOOPBACK: return "wasapi_app";
        default: return "wasapi_unknown";
    }
}

static void wasapi_free(wasapi_handle *w) {
    if (!w) return;
    if (w->client) {
        w->client->Stop();
        w->client->Release();
    }
    if (w->capture) {
        w->capture->Release();
    }
    if (w->event) {
        CloseHandle(w->event);
    }
    if (w->mix_format) {
        CoTaskMemFree(w->mix_format);
    }
    if (w->output_buffer) {
        free(w->output_buffer);
    }
    if (w->staging_buffer) {
        free(w->staging_buffer);
    }
    free(w);
}

int sound_device_get_by_name(SoundDevice *device, const char *node_name, const char *device_name, const char *description,
                             unsigned int num_channels, unsigned int period_frame_size, gsr_audio_format audio_format) {
    (void)node_name;
    (void)description;
    if (!device) return -1;
    device->handle = NULL;
    device->frames = 0;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);

    wasapi_handle *w = (wasapi_handle*)calloc(1, sizeof(wasapi_handle));
    if (!w) return -1;

    w->target_channels = num_channels ? num_channels : 2;
    w->target_frame_size = period_frame_size ? period_frame_size : 1024;
    w->target_format = audio_format;

    bool is_mic = false;
    if (device_name && (strcmp(device_name, "default_input") == 0 ||
                        strstr(device_name, "input") ||
                        strstr(device_name, "mic") ||
                        strstr(device_name, "Microphone"))) {
        is_mic = true;
    }
    w->is_loopback = !is_mic;

    IMMDeviceEnumerator *enumerator = NULL;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), NULL, CLSCTX_ALL,
                                  __uuidof(IMMDeviceEnumerator), (void**)&enumerator);
    if (FAILED(hr)) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "sound_device_get_by_name: MMDeviceEnumerator creation failed: 0x%08X", (unsigned int)hr);
        wasapi_free(w);
        return -1;
    }

    IMMDevice *mm_device = NULL;
    if (device_name && strcmp(device_name, "default_output") != 0 && strcmp(device_name, "default_input") != 0 && strlen(device_name) > 0) {
        // Try opening specific device ID
        wchar_t wdev[256];
        MultiByteToWideChar(CP_UTF8, 0, device_name, -1, wdev, 256);
        hr = enumerator->GetDevice(wdev, &mm_device);
    }

    if (!mm_device) {
        EDataFlow flow = w->is_loopback ? eRender : eCapture;
        hr = enumerator->GetDefaultAudioEndpoint(flow, eConsole, &mm_device);
    }
    enumerator->Release();

    if (FAILED(hr) || !mm_device) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "sound_device_get_by_name: failed to get audio endpoint: 0x%08X", (unsigned int)hr);
        wasapi_free(w);
        return -1;
    }

    hr = mm_device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, NULL, (void**)&w->client);
    mm_device->Release();
    if (FAILED(hr)) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "sound_device_get_by_name: IAudioClient activation failed: 0x%08X", (unsigned int)hr);
        wasapi_free(w);
        return -1;
    }

    hr = w->client->GetMixFormat(&w->mix_format);
    if (FAILED(hr)) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "sound_device_get_by_name: GetMixFormat failed: 0x%08X", (unsigned int)hr);
        wasapi_free(w);
        return -1;
    }

    DWORD stream_flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK;
    if (w->is_loopback) {
        stream_flags |= AUDCLNT_STREAMFLAGS_LOOPBACK;
    }

    w->event = CreateEvent(NULL, FALSE, FALSE, NULL);
    hr = w->client->Initialize(AUDCLNT_SHAREMODE_SHARED, stream_flags, 100 * 10000, 0, w->mix_format, NULL);
    if (FAILED(hr)) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "sound_device_get_by_name: IAudioClient::Initialize failed: 0x%08X", (unsigned int)hr);
        wasapi_free(w);
        return -1;
    }

    hr = w->client->SetEventHandle(w->event);
    if (FAILED(hr)) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "sound_device_get_by_name: SetEventHandle failed: 0x%08X", (unsigned int)hr);
        wasapi_free(w);
        return -1;
    }

    hr = w->client->GetService(__uuidof(IAudioCaptureClient), (void**)&w->capture);
    if (FAILED(hr)) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "sound_device_get_by_name: GetService IAudioCaptureClient failed: 0x%08X", (unsigned int)hr);
        wasapi_free(w);
        return -1;
    }

    int bytes_per_sample = audio_format_bytes(w->target_format);
    w->output_buffer_bytes = (size_t)w->target_frame_size * w->target_channels * bytes_per_sample;
    w->output_buffer = (uint8_t*)malloc(w->output_buffer_bytes);
    if (!w->output_buffer) {
        wasapi_free(w);
        return -1;
    }

    w->staging_capacity = w->output_buffer_bytes * 4;
    w->staging_buffer = (uint8_t*)malloc(w->staging_capacity);
    w->staging_bytes = 0;

    hr = w->client->Start();
    if (FAILED(hr)) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "sound_device_get_by_name: IAudioClient::Start failed: 0x%08X", (unsigned int)hr);
        wasapi_free(w);
        return -1;
    }

    device->handle = w;
    device->frames = w->target_frame_size;
    gsr_log(GSR_LOG_LEVEL_INFO, "WASAPI audio started (%s, %u Hz, %u channels)",
            w->is_loopback ? "system loopback" : "microphone",
            (unsigned int)w->mix_format->nSamplesPerSec, (unsigned int)w->mix_format->nChannels);
    return 0;
}

void sound_device_close(SoundDevice *device) {
    if (device && device->handle) {
        wasapi_free((wasapi_handle*)device->handle);
        device->handle = NULL;
    }
}

void sound_device_flush(SoundDevice *device) {
    if (!device || !device->handle) return;
    wasapi_handle *w = (wasapi_handle*)device->handle;
    w->staging_bytes = 0;

    UINT32 packet_length = 0;
    while (SUCCEEDED(w->capture->GetNextPacketSize(&packet_length)) && packet_length > 0) {
        BYTE *data = NULL;
        UINT32 frames = 0;
        DWORD flags = 0;
        if (SUCCEEDED(w->capture->GetBuffer(&data, &frames, &flags, NULL, NULL))) {
            w->capture->ReleaseBuffer(frames);
        } else {
            break;
        }
    }
}

int sound_device_read_next_chunk(SoundDevice *device, void **buffer, double timeout_sec, double *latency_seconds) {
    if (!device || !device->handle || !buffer) return -1;
    wasapi_handle *w = (wasapi_handle*)device->handle;

    DWORD timeout_ms = (DWORD)(timeout_sec * 1000.0);
    if (timeout_ms == 0) timeout_ms = 50;

    int bytes_per_target_frame = w->target_channels * audio_format_bytes(w->target_format);
    size_t needed_bytes = (size_t)w->target_frame_size * bytes_per_target_frame;

    while (w->staging_bytes < needed_bytes) {
        DWORD wait_res = WaitForSingleObject(w->event, timeout_ms);
        if (wait_res != WAIT_OBJECT_0) {
            break; // Timeout or error, fill remainder with silence
        }

        UINT32 packet_length = 0;
        while (SUCCEEDED(w->capture->GetNextPacketSize(&packet_length)) && packet_length > 0) {
            BYTE *data = NULL;
            UINT32 frames = 0;
            DWORD flags = 0;
            UINT64 dev_pos = 0;
            UINT64 qpc_pos = 0;

            HRESULT hr = w->capture->GetBuffer(&data, &frames, &flags, &dev_pos, &qpc_pos);
            if (FAILED(hr)) break;

            int mix_frame_bytes = w->mix_format->nBlockAlign;
            size_t bytes_to_copy = frames * mix_frame_bytes;

            if (w->staging_bytes + bytes_to_copy > w->staging_capacity) {
                size_t new_cap = (w->staging_bytes + bytes_to_copy) * 2;
                uint8_t *new_buf = (uint8_t*)realloc(w->staging_buffer, new_cap);
                if (new_buf) {
                    w->staging_buffer = new_buf;
                    w->staging_capacity = new_cap;
                } else {
                    w->capture->ReleaseBuffer(frames);
                    break;
                }
            }

            if (flags & AUDCLNT_BUFFERFLAGS_SILENT) {
                memset(w->staging_buffer + w->staging_bytes, 0, bytes_to_copy);
            } else {
                memcpy(w->staging_buffer + w->staging_bytes, data, bytes_to_copy);
            }
            w->staging_bytes += bytes_to_copy;

            w->capture->ReleaseBuffer(frames);
        }
    }

    if (w->staging_bytes >= needed_bytes) {
        memcpy(w->output_buffer, w->staging_buffer, needed_bytes);
        w->staging_bytes -= needed_bytes;
        if (w->staging_bytes > 0) {
            memmove(w->staging_buffer, w->staging_buffer + needed_bytes, w->staging_bytes);
        }
    } else {
        // Not enough data arrived: copy available, pad remainder with silence
        if (w->staging_bytes > 0) {
            memcpy(w->output_buffer, w->staging_buffer, w->staging_bytes);
        }
        memset(w->output_buffer + w->staging_bytes, 0, needed_bytes - w->staging_bytes);
        w->staging_bytes = 0;
    }

    *buffer = w->output_buffer;
    if (latency_seconds) {
        *latency_seconds = (double)w->target_frame_size / (double)(w->mix_format ? w->mix_format->nSamplesPerSec : 48000);
    }
    return w->target_frame_size;
}

void get_pulseaudio_inputs(gsr_audio_devices *audio_devices) {
    if (!audio_devices) return;
    memset(audio_devices, 0, sizeof(*audio_devices));

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    IMMDeviceEnumerator *enumerator = NULL;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), NULL, CLSCTX_ALL,
                                __uuidof(IMMDeviceEnumerator), (void**)&enumerator))) {
        return;
    }

    // Default output & input
    IMMDevice *default_render = NULL;
    if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &default_render))) {
        snprintf(audio_devices->default_output, sizeof(audio_devices->default_output), "default_output");
        default_render->Release();
    }

    IMMDevice *default_capture = NULL;
    if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eCapture, eConsole, &default_capture))) {
        snprintf(audio_devices->default_input, sizeof(audio_devices->default_input), "default_input");
        default_capture->Release();
    }

    IMMDeviceCollection *collection = NULL;
    if (SUCCEEDED(enumerator->EnumAudioEndpoints(eAll, DEVICE_STATE_ACTIVE, &collection))) {
        UINT count = 0;
        collection->GetCount(&count);

        for (UINT i = 0; i < count; ++i) {
            IMMDevice *device = NULL;
            if (FAILED(collection->Item(i, &device))) continue;

            LPWSTR dev_id = NULL;
            device->GetId(&dev_id);

            IPropertyStore *props = NULL;
            PROPVARIANT var_name;
            PropVariantInit(&var_name);

            char friendly_name[256] = {0};
            if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &props))) {
                if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &var_name))) {
                    if (var_name.pwszVal) {
                        WideCharToMultiByte(CP_UTF8, 0, var_name.pwszVal, -1, friendly_name, sizeof(friendly_name), NULL, NULL);
                    }
                }
                PropVariantClear(&var_name);
                props->Release();
            }

            if (!gsr_array_ensure_capacity((void**)&audio_devices->items, audio_devices->num_items, &audio_devices->capacity_items, sizeof(gsr_audio_device))) {
                if (dev_id) CoTaskMemFree(dev_id);
                device->Release();
                continue;
            }

            gsr_audio_device *item = &audio_devices->items[audio_devices->num_items];
            if (dev_id) {
                WideCharToMultiByte(CP_UTF8, 0, dev_id, -1, item->name, sizeof(item->name), NULL, NULL);
                CoTaskMemFree(dev_id);
            }
            snprintf(item->description, sizeof(item->description), "%s", friendly_name[0] ? friendly_name : item->name);
            ++audio_devices->num_items;

            device->Release();
        }
        collection->Release();
    }

    enumerator->Release();
}

void gsr_audio_devices_deinit(gsr_audio_devices *self) {
    if (!self) return;
    if (self->items) {
        free(self->items);
        self->items = NULL;
    }
    self->num_items = 0;
    self->capacity_items = 0;
    self->default_output[0] = '\0';
    self->default_input[0] = '\0';
}

bool pulseaudio_server_is_pipewire(void) {
    return false; // Windows native WASAPI
}

} // extern "C"

#endif // _WIN32

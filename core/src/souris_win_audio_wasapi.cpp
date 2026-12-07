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
#include <audioclientactivationparams.h>
#include <functiondiscoverykeys_devpkey.h>
#include <ksmedia.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <math.h>
#include <atomic>

extern "C" {
#include <libswresample/swresample.h>
#include <libavutil/opt.h>
#include <libavutil/channel_layout.h>
#include <libavutil/samplefmt.h>
}

#ifndef VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK
#define VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK L"VAD\\Process_Loopback"
#endif

/* Matches CoInitializeEx with CoUninitialize on every path (including early
   returns) and leaves the thread's existing apartment untouched on failure. */
class CoInitGuard {
public:
    CoInitGuard() : hr_(CoInitializeEx(NULL, COINIT_MULTITHREADED)) {}
    ~CoInitGuard() {
        if (SUCCEEDED(hr_))
            CoUninitialize();
    }
    CoInitGuard(const CoInitGuard&) = delete;
    CoInitGuard& operator=(const CoInitGuard&) = delete;
    HRESULT hr() const { return hr_; }
private:
    HRESULT hr_;
};

typedef struct {
    IAudioClient *client;
    IAudioCaptureClient *capture;
    HANDLE event;
    WAVEFORMATEX *mix_format;
    bool is_loopback;
    bool is_process_loopback;

    SwrContext *swr;
    enum AVSampleFormat in_sample_fmt;
    enum AVSampleFormat out_sample_fmt;
    unsigned int target_sample_rate;

    unsigned int target_channels;
    unsigned int target_frame_size;
    gsr_audio_format target_format;

    uint8_t *output_buffer;
    size_t output_buffer_bytes;

    uint8_t *staging_buffer;
    size_t staging_bytes;
    size_t staging_capacity;

    uint8_t *resample_scratch;
    size_t resample_scratch_bytes;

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

static enum AVSampleFormat gsr_format_to_av(gsr_audio_format format) {
    switch (format) {
        case GSR_AUDIO_FORMAT_S16: return AV_SAMPLE_FMT_S16;
        case GSR_AUDIO_FORMAT_S32: return AV_SAMPLE_FMT_S32;
        case GSR_AUDIO_FORMAT_F32: return AV_SAMPLE_FMT_FLT;
        default: return AV_SAMPLE_FMT_S16;
    }
}

static enum AVSampleFormat waveformat_to_av(const WAVEFORMATEX *wf) {
    if (!wf) return AV_SAMPLE_FMT_FLT;
    if (wf->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) {
        return AV_SAMPLE_FMT_FLT;
    }
    if (wf->wFormatTag == WAVE_FORMAT_PCM) {
        if (wf->wBitsPerSample == 16) return AV_SAMPLE_FMT_S16;
        if (wf->wBitsPerSample == 32) return AV_SAMPLE_FMT_S32;
    }
    if (wf->wFormatTag == WAVE_FORMAT_EXTENSIBLE && wf->cbSize >= 22) {
        const WAVEFORMATEXTENSIBLE *wfe = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(wf);
        if (IsEqualGUID(wfe->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT)) {
            return AV_SAMPLE_FMT_FLT;
        }
        if (IsEqualGUID(wfe->SubFormat, KSDATAFORMAT_SUBTYPE_PCM)) {
            if (wf->wBitsPerSample == 16) return AV_SAMPLE_FMT_S16;
            if (wf->wBitsPerSample == 32) return AV_SAMPLE_FMT_S32;
        }
    }
    return AV_SAMPLE_FMT_FLT;
}

class ProcessLoopbackCompletionHandler : public IActivateAudioInterfaceCompletionHandler, public IAgileObject {
public:
    ProcessLoopbackCompletionHandler() : ref_count_(1), done_event_(CreateEvent(NULL, TRUE, FALSE, NULL)) {}
    ~ProcessLoopbackCompletionHandler() {
        if (done_event_) CloseHandle(done_event_);
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IActivateAudioInterfaceCompletionHandler)) {
            *ppv = static_cast<IActivateAudioInterfaceCompletionHandler*>(this);
            AddRef();
            return S_OK;
        }
        if (riid == __uuidof(IAgileObject)) {
            *ppv = static_cast<IAgileObject*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return ++ref_count_;
    }

    ULONG STDMETHODCALLTYPE Release() override {
        ULONG rc = --ref_count_;
        if (rc == 0) delete this;
        return rc;
    }

    HRESULT STDMETHODCALLTYPE ActivateCompleted(IActivateAudioInterfaceAsyncOperation *op) override {
        HRESULT hr_act = E_FAIL;
        IUnknown *punk = nullptr;
        if (op && SUCCEEDED(op->GetActivateResult(&hr_act, &punk))) {
            activate_hr_ = hr_act;
            if (SUCCEEDED(hr_act) && punk) {
                punk->QueryInterface(__uuidof(IAudioClient), (void**)&client_);
                punk->Release();
            }
        } else {
            activate_hr_ = hr_act;
        }
        if (done_event_) SetEvent(done_event_);
        /* The waiter timed out and kept this handler alive for us. */
        if (abandoned_.exchange(false))
            Release();
        return S_OK;
    }

    /* Called when Wait() timed out: hold an extra reference until the async
       activation completes, otherwise COM may call into freed memory. */
    void Abandon() {
        abandoned_.store(true);
        AddRef();
    }

    bool Wait(DWORD timeout_ms) {
        return done_event_ && WaitForSingleObject(done_event_, timeout_ms) == WAIT_OBJECT_0;
    }

    IAudioClient* DetachClient() {
        IAudioClient *c = client_;
        client_ = nullptr;
        return c;
    }

    HRESULT ActivateResult() const { return activate_hr_; }

private:
    std::atomic<ULONG> ref_count_;
    std::atomic<bool> abandoned_{false};
    HANDLE done_event_;
    IAudioClient *client_ = nullptr;
    HRESULT activate_hr_ = E_FAIL;
};

static bool process_exe_name_matches(const char *exe_name, const char *target) {
    if (!exe_name || !target || !exe_name[0] || !target[0])
        return false;
    if (_stricmp(exe_name, target) == 0)
        return true;

    /* Accept the name with or without the ".exe" suffix. */
    const size_t exe_len = strlen(exe_name);
    if (exe_len > 4 && _stricmp(exe_name + exe_len - 4, ".exe") == 0) {
        if (_stricmp(exe_name, target) == 0)
            return true;
        if (strlen(target) == exe_len - 4 && _strnicmp(exe_name, target, exe_len - 4) == 0)
            return true;
    } else {
        char with_exe[64];
        snprintf(with_exe, sizeof(with_exe), "%s.exe", exe_name);
        if (_stricmp(with_exe, target) == 0)
            return true;
    }
    return false;
}

static DWORD resolve_process_pid(const char *target) {
    if (!target || !target[0])
        return 0;

    char *endp = nullptr;
    unsigned long pid = strtoul(target, &endp, 10);
    if (endp != target && *endp == '\0' && pid > 0)
        return (DWORD)pid;

    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return 0;

    DWORD found_pid = 0;
    PROCESSENTRY32W entry;
    memset(&entry, 0, sizeof(entry));
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry)) {
        do {
            char exe_utf8[MAX_PATH] = {0};
            WideCharToMultiByte(CP_UTF8, 0, entry.szExeFile, -1, exe_utf8, sizeof(exe_utf8), NULL, NULL);
            if (process_exe_name_matches(exe_utf8, target)) {
                found_pid = entry.th32ProcessID;
                break;
            }
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return found_pid;
}

/* Parses "app:<pid|exe>", "app-inverse:<pid|exe>" and "pid:<pid>".
   Returns 1 on success (sets |pid|/|exclude|), 0 when |name| isn't an app
   target, and -1 when it is an app target but the process can't be resolved. */
static int parse_app_loopback_target(const char *name, DWORD *pid, bool *exclude) {
    if (!name || !name[0])
        return 0;

    const char *target = nullptr;
    bool inverted = false;
    if (strncmp(name, "app-inverse:", 12) == 0) {
        target = name + 12;
        inverted = true;
    } else if (strncmp(name, "app:", 4) == 0) {
        target = name + 4;
    } else if (strncmp(name, "pid:", 4) == 0) {
        target = name + 4;
    } else {
        return 0;
    }

    if (!target || !target[0])
        return -1;

    const DWORD resolved_pid = resolve_process_pid(target);
    if (resolved_pid == 0) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "sound_device_get_by_name: failed to resolve process \"%s\" to a pid", target);
        return -1;
    }

    *pid = resolved_pid;
    *exclude = inverted;
    return 1;
}

static IAudioClient* activate_process_loopback_client(DWORD pid, bool exclude) {
    AUDIOCLIENT_ACTIVATION_PARAMS params = {};
    params.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
    params.ProcessLoopbackParams.TargetProcessId = pid;
    params.ProcessLoopbackParams.ProcessLoopbackMode = exclude
        ? PROCESS_LOOPBACK_MODE_EXCLUDE_TARGET_PROCESS_TREE
        : PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE;

    PROPVARIANT activate_params = {};
    activate_params.vt = VT_BLOB;
    activate_params.blob.cbSize = sizeof(params);
    activate_params.blob.pBlobData = reinterpret_cast<BYTE*>(&params);

    auto *handler = new (std::nothrow) ProcessLoopbackCompletionHandler();
    if (!handler) return nullptr;

    IActivateAudioInterfaceAsyncOperation *async_op = nullptr;
    HRESULT hr = ActivateAudioInterfaceAsync(
        VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK,
        __uuidof(IAudioClient),
        &activate_params,
        handler,
        &async_op);

    IAudioClient *client = nullptr;
    if (SUCCEEDED(hr)) {
        const bool completed = handler->Wait(5000);
        if (completed && SUCCEEDED(handler->ActivateResult()))
            client = handler->DetachClient();
        else if (!completed)
            handler->Abandon(); /* keep alive until ActivateCompleted runs */
        if (async_op) async_op->Release();
    } else {
        gsr_log(GSR_LOG_LEVEL_ERROR, "ActivateAudioInterfaceAsync(PROCESS_LOOPBACK, pid=%lu) failed: 0x%08X",
                (unsigned long)pid, (unsigned int)hr);
    }

    handler->Release();
    return client;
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
    if (w->swr) {
        swr_free(&w->swr);
    }
    if (w->resample_scratch) {
        free(w->resample_scratch);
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
    (void)description;
    if (!device) return -1;
    device->handle = NULL;
    device->frames = 0;

    CoInitGuard co_init;
    (void)co_init;

    wasapi_handle *w = (wasapi_handle*)calloc(1, sizeof(wasapi_handle));
    if (!w) return -1;

    w->target_channels = num_channels ? num_channels : 2;
    w->target_frame_size = period_frame_size ? period_frame_size : 1024;
    w->target_format = audio_format;
    w->target_sample_rate = 48000;

    DWORD target_pid = 0;
    bool exclude_process_tree = false;
    int app_target = parse_app_loopback_target(device_name, &target_pid, &exclude_process_tree);
    if (app_target == 0 && node_name && (!device_name || strcmp(node_name, device_name) != 0))
        app_target = parse_app_loopback_target(node_name, &target_pid, &exclude_process_tree);

    HRESULT hr = S_OK;
    if (app_target < 0) {
        wasapi_free(w);
        return -1;
    } else if (app_target > 0) {
        w->is_loopback = true;
        w->is_process_loopback = true;
        w->client = activate_process_loopback_client(target_pid, exclude_process_tree);
        if (!w->client) {
            gsr_log(GSR_LOG_LEVEL_ERROR, "sound_device_get_by_name: process loopback activation failed for pid %lu",
                    (unsigned long)target_pid);
            wasapi_free(w);
            return -1;
        }
        /* Process loopback does not support GetMixFormat; specify desired capture format */
        w->mix_format = (WAVEFORMATEX*)CoTaskMemAlloc(sizeof(WAVEFORMATEX));
        if (!w->mix_format) {
            wasapi_free(w);
            return -1;
        }
        memset(w->mix_format, 0, sizeof(WAVEFORMATEX));
        w->mix_format->wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
        w->mix_format->nChannels = (WORD)w->target_channels;
        w->mix_format->nSamplesPerSec = w->target_sample_rate;
        w->mix_format->wBitsPerSample = 32;
        w->mix_format->nBlockAlign = (WORD)(w->mix_format->nChannels * (w->mix_format->wBitsPerSample / 8));
        w->mix_format->nAvgBytesPerSec = w->mix_format->nSamplesPerSec * w->mix_format->nBlockAlign;
    } else {
        const bool is_default_input = device_name && strcmp(device_name, "default_input") == 0;
        const bool is_default_output = device_name && strcmp(device_name, "default_output") == 0;
        const bool has_named_device = device_name && device_name[0] && !is_default_input && !is_default_output;
        w->is_loopback = !is_default_input;

        IMMDeviceEnumerator *enumerator = NULL;
        hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), NULL, CLSCTX_ALL,
                              __uuidof(IMMDeviceEnumerator), (void**)&enumerator);
        if (FAILED(hr)) {
            gsr_log(GSR_LOG_LEVEL_ERROR, "sound_device_get_by_name: MMDeviceEnumerator creation failed: 0x%08X", (unsigned int)hr);
            wasapi_free(w);
            return -1;
        }

        IMMDevice *mm_device = NULL;
        if (has_named_device) {
            wchar_t wdev[256];
            MultiByteToWideChar(CP_UTF8, 0, device_name, -1, wdev, 256);
            hr = enumerator->GetDevice(wdev, &mm_device);
        }

        if (!mm_device) {
            EDataFlow flow = is_default_input ? eCapture : eRender;
            hr = enumerator->GetDefaultAudioEndpoint(flow, eConsole, &mm_device);
        }
        enumerator->Release();

        if (FAILED(hr) || !mm_device) {
            gsr_log(GSR_LOG_LEVEL_ERROR, "sound_device_get_by_name: failed to get audio endpoint: 0x%08X", (unsigned int)hr);
            wasapi_free(w);
            return -1;
        }

        /* For a specific endpoint id the data flow is authoritative:
           eCapture = microphone, eRender = system output loopback. Never
           guess from substrings in the endpoint name/id. */
        if (has_named_device) {
            IMMEndpoint *endpoint = NULL;
            if (SUCCEEDED(mm_device->QueryInterface(__uuidof(IMMEndpoint), (void**)&endpoint)) && endpoint) {
                EDataFlow flow = eRender;
                if (SUCCEEDED(endpoint->GetDataFlow(&flow)))
                    w->is_loopback = (flow == eRender);
                endpoint->Release();
            }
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
    }

    DWORD stream_flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK;
    if (w->is_loopback) {
        stream_flags |= AUDCLNT_STREAMFLAGS_LOOPBACK;
    }

    w->event = CreateEvent(NULL, FALSE, FALSE, NULL);
    /* ~20 ms shared-mode buffer keeps latency low without fighting the
       engine period. Some drivers reject an explicit duration; fall back to
       the default engine period (0) in that case. */
    hr = w->client->Initialize(AUDCLNT_SHAREMODE_SHARED, stream_flags, 20 * 10000, 0, w->mix_format, NULL);
    if (FAILED(hr)) {
        hr = w->client->Initialize(AUDCLNT_SHAREMODE_SHARED, stream_flags, 0, 0, w->mix_format, NULL);
    }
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

    /* Setup libswresample to convert WASAPI mix format -> recorder target format/channels/rate */
    w->in_sample_fmt = waveformat_to_av(w->mix_format);
    w->out_sample_fmt = gsr_format_to_av(w->target_format);

    AVChannelLayout in_ch_layout = {};
    AVChannelLayout out_ch_layout = {};
    av_channel_layout_default(&in_ch_layout, w->mix_format->nChannels ? w->mix_format->nChannels : 2);
    av_channel_layout_default(&out_ch_layout, (int)w->target_channels);

    if (swr_alloc_set_opts2(&w->swr,
                            &out_ch_layout, w->out_sample_fmt, (int)w->target_sample_rate,
                            &in_ch_layout, w->in_sample_fmt, (int)w->mix_format->nSamplesPerSec,
                            0, NULL) < 0 || !w->swr || swr_init(w->swr) < 0) {
        av_channel_layout_uninit(&in_ch_layout);
        av_channel_layout_uninit(&out_ch_layout);
        gsr_log(GSR_LOG_LEVEL_ERROR, "sound_device_get_by_name: libswresample init failed");
        wasapi_free(w);
        return -1;
    }
    av_channel_layout_uninit(&in_ch_layout);
    av_channel_layout_uninit(&out_ch_layout);

    int bytes_per_sample = audio_format_bytes(w->target_format);
    w->output_buffer_bytes = (size_t)w->target_frame_size * w->target_channels * bytes_per_sample;
    w->output_buffer = (uint8_t*)malloc(w->output_buffer_bytes);
    if (!w->output_buffer) {
        wasapi_free(w);
        return -1;
    }

    w->staging_capacity = w->output_buffer_bytes * 8;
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
    gsr_log(GSR_LOG_LEVEL_INFO, "WASAPI audio started (%s, %u Hz %u ch -> %u Hz %u ch)",
            w->is_process_loopback ? "per-app process loopback" : (w->is_loopback ? "system loopback" : "microphone"),
            (unsigned int)w->mix_format->nSamplesPerSec, (unsigned int)w->mix_format->nChannels,
            w->target_sample_rate, w->target_channels);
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
            break; // Timeout or error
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

            if (frames > 0) {
                int max_out_frames = swr_get_out_samples(w->swr, (int)frames);
                if (max_out_frames < (int)frames) max_out_frames = (int)frames;
                size_t needed_scratch = (size_t)max_out_frames * bytes_per_target_frame;

                if (needed_scratch > w->resample_scratch_bytes) {
                    uint8_t *new_scratch = (uint8_t*)realloc(w->resample_scratch, needed_scratch);
                    if (!new_scratch) {
                        w->capture->ReleaseBuffer(frames);
                        break;
                    }
                    w->resample_scratch = new_scratch;
                    w->resample_scratch_bytes = needed_scratch;
                }

                int converted_frames = 0;
                if (flags & AUDCLNT_BUFFERFLAGS_SILENT) {
                    /* Feed silence or zero-fill resampled output directly */
                    converted_frames = (int)((uint64_t)frames * w->target_sample_rate /
                                             (w->mix_format->nSamplesPerSec ? w->mix_format->nSamplesPerSec : 48000));
                    if (converted_frames <= 0) converted_frames = (int)frames;
                    if (converted_frames > max_out_frames) converted_frames = max_out_frames;
                    memset(w->resample_scratch, 0, (size_t)converted_frames * bytes_per_target_frame);
                } else {
                    const uint8_t *in_planes[1] = { data };
                    uint8_t *out_planes[1] = { w->resample_scratch };
                    converted_frames = swr_convert(w->swr, out_planes, max_out_frames, in_planes, (int)frames);
                }

                if (converted_frames > 0) {
                    size_t bytes_to_copy = (size_t)converted_frames * bytes_per_target_frame;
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
                    memcpy(w->staging_buffer + w->staging_bytes, w->resample_scratch, bytes_to_copy);
                    w->staging_bytes += bytes_to_copy;
                }
            }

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
        /* The caller expects a full frame. Only the remainder is padded; a
           packet that never arrived is still exposed as its real duration via
           the recorder's missing-frame compensation. */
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

    CoInitGuard co_init;
    (void)co_init;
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

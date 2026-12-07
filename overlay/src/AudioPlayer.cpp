#include "../include/AudioPlayer.hpp"

#include <stdio.h>
#include <string.h>

#ifdef _WIN32

#include "../include/Win32Compat.hpp"
#include <objbase.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <fcntl.h>
#include <algorithm>

#define BUFSIZE 4096

namespace gsr {
    AudioPlayer::~AudioPlayer() {
        if(thread.joinable()) {
            stop_playing_audio = true;
            thread.join();
        }

        if(audio_file_fd > 0)
            close(audio_file_fd);
    }

    bool AudioPlayer::play(const char *filepath) {
        if(thread.joinable()) {
            stop_playing_audio = true;
            thread.join();
        }

        stop_playing_audio = false;
        audio_file_fd = open(filepath, O_RDONLY | O_BINARY);
        if(audio_file_fd == -1)
            return false;

        thread = std::thread([this]() {
            const HRESULT com_result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            const bool owns_com = SUCCEEDED(com_result);

            IMMDeviceEnumerator *enumerator = nullptr;
            IMMDevice *device = nullptr;
            IAudioClient *client = nullptr;
            IAudioRenderClient *render_client = nullptr;

            WAVEFORMATEX format{};
            format.wFormatTag = WAVE_FORMAT_PCM;
            format.nChannels = 2;
            format.nSamplesPerSec = 48000;
            format.wBitsPerSample = 16;
            format.nBlockAlign = (WORD)(format.nChannels * format.wBitsPerSample / 8);
            format.nAvgBytesPerSec = format.nSamplesPerSec * format.nBlockAlign;

            HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&enumerator);
            if(SUCCEEDED(hr))
                hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
            if(SUCCEEDED(hr))
                hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&client);
            if(SUCCEEDED(hr))
                hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                    AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                    1000000, 0, &format, nullptr);
            if(SUCCEEDED(hr))
                hr = client->GetService(__uuidof(IAudioRenderClient), (void**)&render_client);
            if(SUCCEEDED(hr))
                hr = client->Start();

            if(FAILED(hr)) {
                fprintf(stderr, "sgsr-ui error: WASAPI playback initialization failed, error: 0x%lx\n", (unsigned long)hr);
                if(render_client) render_client->Release();
                if(client) client->Release();
                if(device) device->Release();
                if(enumerator) enumerator->Release();
                if(owns_com) CoUninitialize();
                close(audio_file_fd);
                audio_file_fd = -1;
                return;
            }

            UINT32 buffer_frames = 0;
            client->GetBufferSize(&buffer_frames);

            uint8_t buffer[BUFSIZE];
            for(;;) {
                if(stop_playing_audio)
                    break;

                const int bytes_read = read(audio_file_fd, buffer, sizeof(buffer));
                if(bytes_read <= 0)
                    break;

                const int remainder = bytes_read % format.nBlockAlign;
                const int usable_bytes = bytes_read - remainder;
                UINT32 frames = (UINT32)(usable_bytes / format.nBlockAlign);
                size_t offset = 0;
                while(offset < (size_t)usable_bytes && !stop_playing_audio) {
                    UINT32 padding = 0;
                    client->GetCurrentPadding(&padding);
                    const UINT32 available = buffer_frames > padding ? buffer_frames - padding : 0;
                    if(available == 0) {
                        Sleep(2);
                        continue;
                    }

                    const UINT32 frames_to_write = (UINT32)std::min<size_t>(available, (usable_bytes - offset) / format.nBlockAlign);
                    BYTE *dest = nullptr;
                    if(FAILED(render_client->GetBuffer(frames_to_write, &dest)))
                        break;
                    memcpy(dest, buffer + offset, (size_t)frames_to_write * format.nBlockAlign);
                    render_client->ReleaseBuffer(frames_to_write, 0);
                    offset += (size_t)frames_to_write * format.nBlockAlign;
                }
            }

            Sleep(50);
            client->Stop();
            render_client->Release();
            client->Release();
            device->Release();
            enumerator->Release();
            if(owns_com)
                CoUninitialize();

            close(audio_file_fd);
            audio_file_fd = -1;
        });

        return true;
    }
}

#else // !_WIN32

#include <unistd.h>
#include <fcntl.h>

#include <pulse/simple.h>
#include <pulse/error.h>

#define BUFSIZE 4096

namespace gsr {
    AudioPlayer::~AudioPlayer() {
        if(thread.joinable()) {
            stop_playing_audio = true;
            thread.join();
        }

        if(audio_file_fd > 0)
            close(audio_file_fd);
    }

    bool AudioPlayer::play(const char *filepath) {
        if(thread.joinable()) {
            stop_playing_audio = true;
            thread.join();
        }

        stop_playing_audio = false;
        audio_file_fd = open(filepath, O_RDONLY);
        if(audio_file_fd == -1)
            return false;

        thread = std::thread([this]() {
            pa_sample_spec ss;
            ss.format = PA_SAMPLE_S16LE;
            ss.rate = 48000;
            ss.channels = 2;

            pa_simple *s = NULL;
            int error;

            if(!(s = pa_simple_new(NULL, "sgsr-ui-audio-playback", PA_STREAM_PLAYBACK, NULL, "playback", &ss, NULL, NULL, &error))) {
                fprintf(stderr, __FILE__": pa_simple_new() failed: %s\n", pa_strerror(error));
                goto finish;
            }

            uint8_t buf[BUFSIZE];
            for(;;) {
                ssize_t r;

                if(stop_playing_audio)
                    goto finish;

                if((r = read(audio_file_fd, buf, sizeof(buf))) <= 0) {
                    if(r == 0)
                        break;

                    fprintf(stderr, __FILE__": read() failed: %s\n", strerror(errno));
                    goto finish;
                }

                if(pa_simple_write(s, buf, (size_t) r, &error) < 0) {
                    fprintf(stderr, __FILE__": pa_simple_write() failed: %s\n", pa_strerror(error));
                    goto finish;
                }
            }

            if(pa_simple_drain(s, &error) < 0) {
                fprintf(stderr, __FILE__": pa_simple_drain() failed: %s\n", pa_strerror(error));
                goto finish;
            }

            finish:
            if(s)
                pa_simple_free(s);

            close(audio_file_fd);
            audio_file_fd = -1;
        });

        return true;
    }
}

#endif

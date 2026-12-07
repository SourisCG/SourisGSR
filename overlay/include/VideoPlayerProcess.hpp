#pragma once

#include "VideoSection.hpp"

#include <mglpp/graphics/Texture.hpp>

#include <chrono>
#include <deque>
#include <functional>
#include <stdint.h>
#include <string>
#include <vector>
#ifdef _WIN32
#include "Win32Compat.hpp"
#else
#include <sys/types.h>
#endif

namespace gsr {
    typedef void (*FUNC_glEGLImageTargetTexture2DOES)(unsigned int target, void *image);
    struct egl_functions {
        int32_t (*eglGetError)(void) = nullptr;
        void* (*eglCreateImage)(void *dpy, void *ctx, unsigned int target, void *buffer, const intptr_t *attrib_list) = nullptr;
        unsigned int (*eglDestroyImage)(void *dpy, void *image) = nullptr;
        FUNC_glEGLImageTargetTexture2DOES glEGLImageTargetTexture2DOES = nullptr;
        unsigned int (*eglQueryDisplayAttribEXT)(void *dpy, int32_t attribute, intptr_t *value) = nullptr;
        const char* (*eglQueryDeviceStringEXT)(void *device, int32_t name) = nullptr;
    };

    struct VideoPlayerContext {
        std::string program_path;
        void *egl_display = nullptr;
        egl_functions egl_funcs;
    };

    enum class SeekMode {
        EXACT,
        FAST
    };

    struct PlaybackProgress {
        double position_seconds = 0.0;
        double duration_seconds = 0.0;
        bool paused = false;
    };

    struct PlayerAudioTrack {
        int stream_index = -1;
        std::string name;
    };

    struct VideoDmabuf;

    class VideoPlayerProcess {
    public:
        VideoPlayerProcess(VideoPlayerContext context);
        VideoPlayerProcess(const VideoPlayerProcess&) = delete;
        VideoPlayerProcess& operator=(const VideoPlayerProcess&) = delete;
        ~VideoPlayerProcess();

        bool start(std::string &error);
        void play(const std::string &filepath, double start_position_seconds);
        void set_paused(bool paused);
        void set_volume(double volume);
        void set_play_ranges(const std::vector<VideoSection> &ranges);
        void request_sections_size(const std::vector<VideoSection> &sections);
        void request_audio_tracks();
        void set_audio_tracks(const std::vector<bool> &enabled);
        void set_audio_track_volumes(const std::vector<double> &volumes);
        void seek(double position_seconds, SeekMode mode);
        void seek_relative(double seconds, SeekMode mode);
        void step_frames(int num_frames);
        void stop();

        void process_events();
        bool is_running() const;
        bool is_playing() const;
        bool is_seeking() const;

        mgl::Texture* get_video_texture();
        PlaybackProgress get_playback_progress() const;

        std::function<void()> on_play_started;
        std::function<void(std::vector<PlayerAudioTrack> tracks)> on_audio_tracks_received;
        std::function<void(int64_t size_bytes)> on_sections_size_received;
        std::function<void(const std::string &error)> on_error;
    private:
        enum class RequestType {
            PLAY,
            GET_AUDIO_TRACKS,
            GET_SECTIONS_SIZE,
            SEEK,
            SET_PAUSED,
            OTHER
        };

        struct PendingRequest {
            RequestType type = RequestType::OTHER;
            std::chrono::steady_clock::time_point sent_time;
        };

        struct Connection {
            pid_t process_id = -1;
            intptr_t socket_fd = -1;
            std::string send_buffer;
            std::string receive_buffer;
            std::deque<int> received_fds;
            std::deque<PendingRequest> pending_requests;
            std::chrono::steady_clock::time_point last_response_time;
        };

        void send_request(RequestType type, const std::string &command);
        bool flush_send_buffer();
        bool read_available_data();
        bool pop_line(std::string &line);
        void handle_line(const std::string &line);
        void handle_event(const std::string &line);
        void handle_response(RequestType type, const std::string &response);
        void handle_play_response(const std::string &response, int dmabuf_fd);
        void handle_audio_tracks_response(const std::string &response);
        void handle_sections_size_response(const std::string &response);
        bool has_pending_request(RequestType type) const;
        bool has_stalled_request() const;
        int pop_received_fd();
        void report_error(const std::string &error);
        void report_request_error(RequestType type, const std::string &error);
        void terminate_process(bool kill_immediately);
        bool import_video_texture(const VideoDmabuf &dmabuf);
        void release_video_texture();
#ifdef _WIN32
        void upload_shared_frame();
        std::string socket_path;
        void *shared_mapping = nullptr;
        void *shared_view = nullptr;
        int shared_width = 0;
        int shared_height = 0;
        uint64_t last_frame_seq = 0;
#endif
    private:
        VideoPlayerContext context;
        Connection connection;
        bool playing = false;
        unsigned int video_texture_id = 0;
        mgl::Texture video_texture;
        PlaybackProgress playback_progress;
    };
}

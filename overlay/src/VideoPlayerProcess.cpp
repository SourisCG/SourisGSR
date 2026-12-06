#include "../include/VideoPlayerProcess.hpp"
#include "../include/Process.hpp"
#include "../include/Utils.hpp"

extern "C" {
#include <mgl/mgl.h>
}

#include <drm_fourcc.h>

#include <algorithm>
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define EGL_NONE                           0x3038
#define EGL_WIDTH                          0x3057
#define EGL_HEIGHT                         0x3056
#define EGL_LINUX_DMA_BUF_EXT              0x3270
#define EGL_LINUX_DRM_FOURCC_EXT           0x3271
#define EGL_DMA_BUF_PLANE0_FD_EXT          0x3272
#define EGL_DMA_BUF_PLANE0_OFFSET_EXT      0x3273
#define EGL_DMA_BUF_PLANE0_PITCH_EXT       0x3274
#define EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT 0x3443
#define EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT 0x3444
#define EGL_DEVICE_EXT                     0x322C
#define EGL_DRM_DEVICE_FILE_EXT            0x3233
#define EGL_DRM_RENDER_NODE_FILE_EXT       0x3377

namespace gsr {
    struct VideoDmabuf {
        int width = 0;
        int height = 0;
        uint32_t fourcc = 0;
        int32_t stride = 0;
        int32_t offset = 0;
        uint64_t modifier = 0;
        int fd = -1;
    };

    static const auto response_timeout = std::chrono::seconds(5);
    static const auto play_response_timeout = std::chrono::seconds(30);
    static const size_t max_play_ranges = 256;
    static const int process_exit_timeout_ms = 1000;

    static ssize_t receive_without_blocking(int socket_fd, char *buffer, size_t buffer_size, std::deque<int> &received_fds) {
        union {
            char buffer[CMSG_SPACE(sizeof(int))];
            struct cmsghdr align;
        } control;
        memset(&control, 0, sizeof(control));

        struct iovec iov = { buffer, buffer_size };
        struct msghdr msg = {};
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        msg.msg_control = control.buffer;
        msg.msg_controllen = sizeof(control.buffer);

        const ssize_t received = recvmsg(socket_fd, &msg, MSG_CMSG_CLOEXEC | MSG_DONTWAIT);
        if(received <= 0)
            return received;

        for(struct cmsghdr *cmsg = CMSG_FIRSTHDR(&msg); cmsg; cmsg = CMSG_NXTHDR(&msg, cmsg)) {
            if(cmsg->cmsg_level != SOL_SOCKET || cmsg->cmsg_type != SCM_RIGHTS)
                continue;

            int fd = -1;
            memcpy(&fd, CMSG_DATA(cmsg), sizeof(int));
            received_fds.push_back(fd);
        }
        return received;
    }

    static bool parse_play_response(const std::string &response, VideoDmabuf &dmabuf, double &duration_seconds) {
        return sscanf(response.c_str(), "ok %d %d %" SCNu32 " %" SCNd32 " %" SCNd32 " %" SCNu64 " %lf",
            &dmabuf.width, &dmabuf.height, &dmabuf.fourcc, &dmabuf.stride, &dmabuf.offset, &dmabuf.modifier, &duration_seconds) == 7
            && dmabuf.width > 0 && dmabuf.height > 0;
    }

    static bool parse_audio_track(const std::string &str, PlayerAudioTrack &track) {
        const size_t space = str.find(' ');
        if(space == std::string::npos || sscanf(str.c_str(), "%d", &track.stream_index) != 1)
            return false;

        track.name = str.substr(space + 1);
        return true;
    }

    static bool parse_audio_tracks_response(const std::string &response, std::vector<PlayerAudioTrack> &tracks) {
        int num_tracks = 0;
        if(sscanf(response.c_str(), "ok %d", &num_tracks) != 1 || num_tracks < 0)
            return false;

        size_t separator = response.find('\t');
        while(separator != std::string::npos && (int)tracks.size() < num_tracks) {
            const size_t next_separator = response.find('\t', separator + 1);
            const size_t track_length = next_separator == std::string::npos ? std::string::npos : next_separator - separator - 1;
            PlayerAudioTrack track;
            if(!parse_audio_track(response.substr(separator + 1, track_length), track))
                return false;

            tracks.push_back(std::move(track));
            separator = next_separator;
        }
        return true;
    }

    static std::string get_egl_display_gpu_device_path(void *egl_display, const egl_functions &egl_funcs) {
        if(!egl_funcs.eglQueryDisplayAttribEXT || !egl_funcs.eglQueryDeviceStringEXT)
            return "";

        intptr_t device = 0;
        if(!egl_funcs.eglQueryDisplayAttribEXT(egl_display, EGL_DEVICE_EXT, &device) || !device)
            return "";

        const char *card_path = egl_funcs.eglQueryDeviceStringEXT((void*)device, EGL_DRM_DEVICE_FILE_EXT);
        if(card_path)
            return card_path;

        const char *render_node_path = egl_funcs.eglQueryDeviceStringEXT((void*)device, EGL_DRM_RENDER_NODE_FILE_EXT);
        return render_node_path ? render_node_path : "";
    }

    VideoPlayerProcess::VideoPlayerProcess(VideoPlayerContext context) : context(std::move(context)) {}

    VideoPlayerProcess::~VideoPlayerProcess() {
        release_video_texture();
        terminate_process(false);
    }

    bool VideoPlayerProcess::start(std::string &error) {
        terminate_process(false);

        const std::string gpu_device_path = get_egl_display_gpu_device_path(context.egl_display, context.egl_funcs);
        if(gpu_device_path.empty()) {
            error = "failed to find the gpu that the ui runs on";
            return false;
        }

        int sockets[2];
        if(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == -1) {
            error = std::string("failed to create socket: ") + strerror(errno);
            return false;
        }

        const std::string child_socket_fd = std::to_string(sockets[1]);
        const char *args[] = { context.program_path.c_str(), child_socket_fd.c_str(), gpu_device_path.c_str(), nullptr };
        connection.process_id = exec_program_with_inherited_fd(args, sockets[1]);
        close(sockets[1]);

        if(connection.process_id == -1) {
            close(sockets[0]);
            error = "failed to launch " + context.program_path;
            return false;
        }

        connection.socket_fd = sockets[0];
        return true;
    }

    void VideoPlayerProcess::play(const std::string &filepath, double start_position_seconds) {
        if(filepath.find('\n') != std::string::npos) {
            report_error("invalid file path");
            return;
        }

        char start_position[64];
        snprintf(start_position, sizeof(start_position), "%.6f", std::max(0.0, start_position_seconds));

        playing = false;
        playback_progress.position_seconds = std::max(0.0, start_position_seconds);
        send_request(RequestType::PLAY, std::string("play ") + start_position + " " + filepath);
    }

    void VideoPlayerProcess::set_paused(bool paused) {
        playback_progress.paused = paused;
        send_request(RequestType::SET_PAUSED, paused ? "set_paused true" : "set_paused false");
    }

    void VideoPlayerProcess::set_volume(double volume) {
        char command[64];
        snprintf(command, sizeof(command), "set_volume %.3f", std::clamp(volume, 0.0, 1.0));
        send_request(RequestType::OTHER, command);
    }

    static std::string ranges_to_argument(const std::vector<VideoSection> &ranges) {
        std::string argument;
        const size_t num_ranges = std::min(ranges.size(), max_play_ranges);
        for(size_t i = 0; i < num_ranges; ++i) {
            char range[64];
            snprintf(range, sizeof(range), "%c%.3f-%.3f", i == 0 ? ' ' : ';', ranges[i].start_seconds, ranges[i].end_seconds);
            argument += range;
        }
        return argument;
    }

    void VideoPlayerProcess::set_play_ranges(const std::vector<VideoSection> &ranges) {
        send_request(RequestType::OTHER, "set_play_ranges" + ranges_to_argument(ranges));
    }

    void VideoPlayerProcess::request_sections_size(const std::vector<VideoSection> &sections) {
        send_request(RequestType::GET_SECTIONS_SIZE, "get_sections_size" + ranges_to_argument(sections));
    }

    void VideoPlayerProcess::request_audio_tracks() {
        send_request(RequestType::GET_AUDIO_TRACKS, "get_audio_tracks");
    }

    void VideoPlayerProcess::set_audio_tracks(const std::vector<bool> &enabled) {
        std::string command = "set_audio_tracks ";
        for(size_t i = 0; i < enabled.size(); ++i) {
            if(i > 0)
                command += ',';
            command += enabled[i] ? '1' : '0';
        }
        send_request(RequestType::OTHER, command);
    }

    void VideoPlayerProcess::set_audio_track_volumes(const std::vector<double> &volumes) {
        std::string command = "set_audio_track_volumes ";
        for(size_t i = 0; i < volumes.size(); ++i) {
            char volume[32];
            snprintf(volume, sizeof(volume), "%s%.3f", i == 0 ? "" : ",", std::clamp(volumes[i], 0.0, 1.0));
            command += volume;
        }
        send_request(RequestType::OTHER, command);
    }

    void VideoPlayerProcess::seek(double position_seconds, SeekMode mode) {
        position_seconds = std::clamp(position_seconds, 0.0, playback_progress.duration_seconds);
        char command[64];
        snprintf(command, sizeof(command), "%s %.6f", mode == SeekMode::FAST ? "seek_fast" : "seek", position_seconds);

        playback_progress.position_seconds = position_seconds;
        send_request(RequestType::SEEK, command);
    }

    void VideoPlayerProcess::seek_relative(double seconds, SeekMode mode) {
        char command[64];
        snprintf(command, sizeof(command), "%s %.6f", mode == SeekMode::FAST ? "seek_relative_keyframe" : "seek_relative", seconds);
        send_request(RequestType::OTHER, command);
    }

    void VideoPlayerProcess::step_frames(int num_frames) {
        playback_progress.paused = true;
        send_request(RequestType::OTHER, "step_frames " + std::to_string(num_frames));
    }

    void VideoPlayerProcess::stop() {
        playing = false;
        send_request(RequestType::OTHER, "stop");
    }

    void VideoPlayerProcess::process_events() {
        if(connection.socket_fd == -1)
            return;

        const bool connected = flush_send_buffer() && read_available_data();

        std::string line;
        while(connection.socket_fd != -1 && pop_line(line)) {
            handle_line(line);
        }

        if(connection.socket_fd == -1)
            return;

        if(!connected) {
            terminate_process(false);
            report_error("the video player stopped unexpectedly");
        } else if(has_stalled_request()) {
            terminate_process(true);
            report_error("the video player stopped responding");
        }
    }

    bool VideoPlayerProcess::is_running() const {
        return connection.socket_fd != -1;
    }

    bool VideoPlayerProcess::is_playing() const {
        return playing;
    }

    bool VideoPlayerProcess::is_seeking() const {
        return has_pending_request(RequestType::SEEK);
    }

    mgl::Texture* VideoPlayerProcess::get_video_texture() {
        return video_texture_id ? &video_texture : nullptr;
    }

    PlaybackProgress VideoPlayerProcess::get_playback_progress() const {
        return playback_progress;
    }

    void VideoPlayerProcess::send_request(RequestType type, const std::string &command) {
        if(connection.socket_fd == -1)
            return;

        connection.send_buffer += command;
        connection.send_buffer += '\n';
        connection.pending_requests.push_back({ type, std::chrono::steady_clock::now() });
        if(!flush_send_buffer()) {
            terminate_process(false);
            report_error("the video player stopped unexpectedly");
        }
    }

    bool VideoPlayerProcess::flush_send_buffer() {
        while(!connection.send_buffer.empty()) {
            const ssize_t sent = send(connection.socket_fd, connection.send_buffer.data(), connection.send_buffer.size(), MSG_NOSIGNAL | MSG_DONTWAIT);
            if(sent < 0) {
                if(errno == EINTR)
                    continue;
                return errno == EAGAIN || errno == EWOULDBLOCK;
            }
            connection.send_buffer.erase(0, (size_t)sent);
        }
        return true;
    }

    bool VideoPlayerProcess::read_available_data() {
        for(;;) {
            char buffer[512];
            const ssize_t received = receive_without_blocking(connection.socket_fd, buffer, sizeof(buffer), connection.received_fds);
            if(received > 0) {
                connection.receive_buffer.append(buffer, (size_t)received);
                continue;
            }

            if(received == 0)
                return false;
            return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
        }
    }

    bool VideoPlayerProcess::pop_line(std::string &line) {
        const size_t newline_index = connection.receive_buffer.find('\n');
        if(newline_index == std::string::npos)
            return false;

        line = connection.receive_buffer.substr(0, newline_index);
        connection.receive_buffer.erase(0, newline_index + 1);
        return true;
    }

    void VideoPlayerProcess::handle_line(const std::string &line) {
        if(starts_with(line, "event ")) {
            handle_event(line);
            return;
        }

        if(connection.pending_requests.empty()) {
            fprintf(stderr, "gsr-ui warning: unexpected message from the video player: %s\n", line.c_str());
            return;
        }

        const RequestType type = connection.pending_requests.front().type;
        connection.pending_requests.pop_front();
        handle_response(type, line);
    }

    void VideoPlayerProcess::handle_event(const std::string &line) {
        if(has_pending_request(RequestType::SEEK) || has_pending_request(RequestType::SET_PAUSED))
            return;

        PlaybackProgress progress;
        int paused = 0;
        if(sscanf(line.c_str(), "event playback-progress %lf %lf %d", &progress.position_seconds, &progress.duration_seconds, &paused) == 3) {
            progress.paused = paused != 0;
            playback_progress = progress;
        }
    }

    void VideoPlayerProcess::handle_response(RequestType type, const std::string &response) {
        connection.last_response_time = std::chrono::steady_clock::now();
        const int received_fd = type == RequestType::PLAY ? pop_received_fd() : -1;
        if(starts_with(response, "error "))
            report_request_error(type, response.substr(6));
        else if(response != "ok" && !starts_with(response, "ok "))
            report_request_error(type, "invalid response from the video player: " + response);
        else if(type == RequestType::PLAY)
            handle_play_response(response, received_fd);
        else if(type == RequestType::GET_AUDIO_TRACKS)
            handle_audio_tracks_response(response);
        else if(type == RequestType::GET_SECTIONS_SIZE)
            handle_sections_size_response(response);

        if(received_fd != -1)
            close(received_fd);
    }

    void VideoPlayerProcess::handle_play_response(const std::string &response, int dmabuf_fd) {
        VideoDmabuf dmabuf;
        dmabuf.fd = dmabuf_fd;
        double duration_seconds = 0.0;
        if(!parse_play_response(response, dmabuf, duration_seconds) || dmabuf.fd == -1) {
            report_error("invalid response from the video player: " + response);
            return;
        }

        if(!import_video_texture(dmabuf)) {
            report_error("failed to import the video texture");
            return;
        }

        playback_progress = { std::min(playback_progress.position_seconds, duration_seconds), duration_seconds, false };
        playing = true;
        if(on_play_started)
            on_play_started();
    }

    void VideoPlayerProcess::handle_sections_size_response(const std::string &response) {
        long long size_bytes = 0;
        if(sscanf(response.c_str(), "ok %lld", &size_bytes) != 1 || size_bytes < 0) {
            report_request_error(RequestType::GET_SECTIONS_SIZE, "invalid response from the video player: " + response);
            return;
        }

        if(on_sections_size_received)
            on_sections_size_received(size_bytes);
    }

    void VideoPlayerProcess::handle_audio_tracks_response(const std::string &response) {
        std::vector<PlayerAudioTrack> tracks;
        if(!parse_audio_tracks_response(response, tracks)) {
            report_request_error(RequestType::GET_AUDIO_TRACKS, "invalid response from the video player: " + response);
            return;
        }

        if(on_audio_tracks_received)
            on_audio_tracks_received(std::move(tracks));
    }

    bool VideoPlayerProcess::has_pending_request(RequestType type) const {
        return std::any_of(connection.pending_requests.begin(), connection.pending_requests.end(), [type](const PendingRequest &request) {
            return request.type == type;
        });
    }

    bool VideoPlayerProcess::has_stalled_request() const {
        if(connection.pending_requests.empty())
            return false;

        const PendingRequest &request = connection.pending_requests.front();
        const auto waiting_since = std::max(request.sent_time, connection.last_response_time);
        const auto timeout = request.type == RequestType::PLAY ? play_response_timeout : response_timeout;
        return std::chrono::steady_clock::now() - waiting_since >= timeout;
    }

    int VideoPlayerProcess::pop_received_fd() {
        if(connection.received_fds.empty())
            return -1;

        const int fd = connection.received_fds.front();
        connection.received_fds.pop_front();
        return fd;
    }

    void VideoPlayerProcess::report_error(const std::string &error) {
        if(on_error)
            on_error(error);
    }

    void VideoPlayerProcess::report_request_error(RequestType type, const std::string &error) {
        if(type == RequestType::PLAY)
            report_error(error);
        else
            fprintf(stderr, "gsr-ui warning: video player request failed: %s\n", error.c_str());
    }

    void VideoPlayerProcess::terminate_process(bool kill_immediately) {
        if(connection.socket_fd != -1)
            close(connection.socket_fd);

        for(int fd : connection.received_fds) {
            close(fd);
        }

        if(connection.process_id > 0)
            kill_process_after_timeout(connection.process_id, kill_immediately ? 0 : process_exit_timeout_ms);

        connection = Connection();
        playing = false;
    }

    bool VideoPlayerProcess::import_video_texture(const VideoDmabuf &dmabuf) {
        release_video_texture();

        intptr_t attribs[32];
        int n = 0;
        attribs[n++] = EGL_WIDTH;                     attribs[n++] = dmabuf.width;
        attribs[n++] = EGL_HEIGHT;                    attribs[n++] = dmabuf.height;
        attribs[n++] = EGL_LINUX_DRM_FOURCC_EXT;      attribs[n++] = dmabuf.fourcc;
        attribs[n++] = EGL_DMA_BUF_PLANE0_FD_EXT;     attribs[n++] = dmabuf.fd;
        attribs[n++] = EGL_DMA_BUF_PLANE0_OFFSET_EXT; attribs[n++] = dmabuf.offset;
        attribs[n++] = EGL_DMA_BUF_PLANE0_PITCH_EXT;  attribs[n++] = dmabuf.stride;
        if(dmabuf.modifier != DRM_FORMAT_MOD_INVALID) {
            attribs[n++] = EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT; attribs[n++] = (intptr_t)(dmabuf.modifier & 0xFFFFFFFFULL);
            attribs[n++] = EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT; attribs[n++] = (intptr_t)(dmabuf.modifier >> 32ULL);
        }
        attribs[n++] = EGL_NONE;

        void *image = context.egl_funcs.eglCreateImage(context.egl_display, nullptr, EGL_LINUX_DMA_BUF_EXT, nullptr, attribs);
        if(!image) {
            fprintf(stderr, "gsr-ui error: eglCreateImage failed for the video texture, error: 0x%x\n", context.egl_funcs.eglGetError());
            return false;
        }

        mgl_context *mgl = mgl_get_context();
        mgl->gl.glGenTextures(1, &video_texture_id);
        mgl->gl.glBindTexture(GL_TEXTURE_2D, video_texture_id);
        context.egl_funcs.glEGLImageTargetTexture2DOES(GL_TEXTURE_2D, image);
        mgl->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        mgl->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        mgl->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        mgl->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        mgl->gl.glBindTexture(GL_TEXTURE_2D, 0);
        context.egl_funcs.eglDestroyImage(context.egl_display, image);

        video_texture = mgl::Texture(video_texture_id, MGL_TEXTURE_FORMAT_RGBA);
        return true;
    }

    void VideoPlayerProcess::release_video_texture() {
        video_texture = mgl::Texture();
        if(video_texture_id) {
            mgl_get_context()->gl.glDeleteTextures(1, &video_texture_id);
            video_texture_id = 0;
        }
    }
}

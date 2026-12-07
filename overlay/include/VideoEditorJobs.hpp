#pragma once

#include "VideoSection.hpp"
#include "RecordedVideos.hpp"

#include <mglpp/system/vec.hpp>

#include <chrono>
#include <functional>
#include <optional>
#include <stdint.h>
#include <string>
#include <vector>
#ifdef _WIN32
#include "Win32Compat.hpp"
#else
#include <sys/types.h>
#endif

namespace gsr {
    struct VideoEditorAudioStream {
        int stream_index = -1;
        double volume = 1.0;
    };

    struct VideoEditorAudio {
        std::vector<VideoEditorAudioStream> streams;
        bool merge = false;
    };

    struct VideoEditorVideo {
        std::optional<std::string> codec;
        std::optional<double> target_size_mib;
        std::optional<mgl::vec2i> resolution;
        bool tonemap = false;
        bool yuv420 = false;
    };

    struct VideoEditorGpu {
        std::string id;
        std::string name;
    };

    struct VideoEditorOptions {
        bool precise = true;
        std::optional<std::string> device;
        std::optional<VideoEditorAudio> audio;
        std::optional<std::string> audio_codec;
        VideoEditorVideo video;
    };

    struct VideoEditorJobInfo {
        uint64_t id = 0;
        std::string input_filepath;
        std::string output_filepath;
        std::string game_title;
        std::optional<double> duration_seconds;
        VideoEditorOptions options;
    };

    struct VideoEditorJobProgress {
        int percentage = 0;
        int64_t output_size_bytes = 0;
    };

    struct VideoEditorFinishedJob {
        std::string output_filepath;
        std::string game_title;
        bool success = false;
    };

    class VideoEditorJobs {
    public:
        VideoEditorJobs(std::string editor_program_path, double taking_long_timeout_seconds);
        VideoEditorJobs(const VideoEditorJobs&) = delete;
        VideoEditorJobs& operator=(const VideoEditorJobs&) = delete;
        ~VideoEditorJobs();

        const std::vector<VideoEditorGpu>& get_gpus();
        bool start(const RecordedVideo &input_video, const std::string &output_filepath, const std::vector<VideoSection> &sections, const VideoEditorOptions &options);
        void update();
        void cancel(uint64_t id);
        void cancel_all();

        std::vector<VideoEditorJobInfo> get_active_jobs() const;
        bool is_rendering_to(const std::string &output_filepath) const;
        uint64_t get_active_jobs_change_counter() const;
        VideoEditorJobProgress get_progress(uint64_t id) const;

        std::function<void(const std::string &output_filepath)> on_taking_long;
        std::function<void(const VideoEditorFinishedJob &finished_job)> on_finished;
    private:
        struct ProgressPipe {
            int fd = -1;
            std::string buffer;
            VideoEditorJobProgress progress;
        };

        struct Job {
            VideoEditorJobInfo info;
            pid_t pid = -1;
            ProgressPipe progress_pipe;
            std::chrono::steady_clock::time_point start_time;
            std::chrono::steady_clock::time_point cancel_time;
            bool reported_taking_long = false;
            bool cancelled = false;
        };

        static void read_progress(ProgressPipe &progress_pipe);
        void cancel_job(Job &job);
        void poll_jobs();
        void run_callbacks();
    private:
        std::string editor_program_path;
        double taking_long_timeout_seconds = 0.0;
        std::optional<std::vector<VideoEditorGpu>> gpus;
        std::vector<Job> jobs;
        uint64_t next_job_id = 1;
        uint64_t active_jobs_change_counter = 0;
        std::vector<std::string> taking_long_job_outputs;
        std::vector<VideoEditorFinishedJob> finished_jobs;
    };
}

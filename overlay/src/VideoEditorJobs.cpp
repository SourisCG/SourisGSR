#include "../include/VideoEditorJobs.hpp"
#include "../include/Process.hpp"
#include "../include/Utils.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#ifdef _WIN32
#include "../include/Win32Compat.hpp"
#else
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace gsr {
    static std::string seconds_to_string(double seconds) {
        const long long milliseconds = std::llround(seconds * 1000.0);
        char str[64];
        snprintf(str, sizeof(str), "%lld.%03lld", milliseconds / 1000, milliseconds % 1000);
        return str;
    }

    static std::string sections_to_argument(const std::vector<VideoSection> &sections) {
        std::string argument;
        for(const VideoSection &section : sections) {
            if(!argument.empty())
                argument += ';';
            argument += seconds_to_string(section.start_seconds) + "-" + seconds_to_string(section.end_seconds);
        }
        return argument;
    }

#ifndef _WIN32
    static bool process_exited_successfully(int status) {
        return WIFEXITED(status) && WEXITSTATUS(status) == 0;
    }
#endif

    static const auto cancel_timeout = std::chrono::seconds(2);

    static bool has_taken_longer_than(std::chrono::steady_clock::time_point start_time, double seconds) {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - start_time).count() >= seconds;
    }

    VideoEditorJobs::VideoEditorJobs(std::string editor_program_path, double taking_long_timeout_seconds) :
        editor_program_path(std::move(editor_program_path)),
        taking_long_timeout_seconds(taking_long_timeout_seconds)
    {
    }

    VideoEditorJobs::~VideoEditorJobs() {
        for(Job &job : jobs) {
            cancel_job(job);
        }

        const auto kill_deadline = std::chrono::steady_clock::now() + cancel_timeout;
        for(const Job &job : jobs) {
            const auto time_left = std::chrono::duration_cast<std::chrono::milliseconds>(kill_deadline - std::chrono::steady_clock::now());
            kill_process_after_timeout(job.pid, std::max(0, (int)time_left.count()));
            close_program_pipe(job.progress_pipe.fd);
        }
    }

    static std::optional<double> get_output_duration_seconds(const RecordedVideo &input_video, const std::vector<VideoSection> &sections) {
        if(sections.empty())
            return input_video.duration_seconds;
        return get_sections_duration_seconds(sections);
    }

    static void parse_progress_line(std::string_view line, VideoEditorJobProgress &progress) {
        const char *end = line.data() + line.size();
        int percentage = 0;
        const std::from_chars_result percentage_result = std::from_chars(line.data(), end, percentage);
        if(percentage_result.ec != std::errc() || percentage_result.ptr == end || *percentage_result.ptr != ' ')
            return;

        int64_t output_size_bytes = 0;
        const std::from_chars_result size_result = std::from_chars(percentage_result.ptr + 1, end, output_size_bytes);
        if(size_result.ec != std::errc() || size_result.ptr != end)
            return;

        progress.percentage = std::clamp(percentage, 0, 100);
        progress.output_size_bytes = std::max<int64_t>(0, output_size_bytes);
    }

    void VideoEditorJobs::read_progress(ProgressPipe &progress_pipe) {
        char buffer[256];
        for(;;) {
            const ssize_t bytes_read = read(progress_pipe.fd, buffer, sizeof(buffer));
            if(bytes_read > 0)
                progress_pipe.buffer.append(buffer, bytes_read);
            else if(bytes_read == 0 || errno != EINTR)
                break;
        }

        const size_t last_newline = progress_pipe.buffer.rfind('\n');
        if(last_newline == std::string::npos)
            return;

        string_split_char(std::string_view(progress_pipe.buffer).substr(0, last_newline), '\n', [&progress_pipe](std::string_view line) {
            parse_progress_line(line, progress_pipe.progress);
            return true;
        });
        progress_pipe.buffer.erase(0, last_newline + 1);
    }

    static std::string audio_streams_to_argument(const std::vector<VideoEditorAudioStream> &streams) {
        std::string argument;
        for(const VideoEditorAudioStream &stream : streams) {
            char stream_argument[64];
            snprintf(stream_argument, sizeof(stream_argument), "%s%d:%.3f", argument.empty() ? "" : ",", stream.stream_index, stream.volume);
            argument += stream_argument;
        }
        return argument;
    }

    static std::string resolution_to_argument(mgl::vec2i resolution) {
        return std::to_string(resolution.x) + "x" + std::to_string(resolution.y);
    }

    static std::vector<VideoEditorGpu> parse_gpus(std::string_view output) {
        std::vector<VideoEditorGpu> gpus;
        string_split_char(output, '\n', [&gpus](std::string_view line) {
            const size_t separator = line.find('|');
            if(separator != std::string_view::npos)
                gpus.push_back({ std::string(line.substr(0, separator)), std::string(line.substr(separator + 1)) });
            return true;
        });
        return gpus;
    }

    const std::vector<VideoEditorGpu>& VideoEditorJobs::get_gpus() {
        if(gpus)
            return *gpus;

        const char *args[] = { editor_program_path.c_str(), "--list-gpus", nullptr };
        std::string output;
        if(exec_program_get_stdout(args, output) == 0)
            gpus = parse_gpus(output);
        else
            gpus.emplace();
        return *gpus;
    }

    bool VideoEditorJobs::start(const RecordedVideo &input_video, const std::string &output_filepath, const std::vector<VideoSection> &sections, const VideoEditorOptions &options) {
        const std::optional<VideoEditorAudio> &audio = options.audio;
        const VideoEditorVideo &video = options.video;
        const std::string sections_argument = sections_to_argument(sections);
        const std::string audio_streams_argument = audio ? audio_streams_to_argument(audio->streams) : "";
        const std::string target_size_argument = video.target_size_mib ? format_decimal_number(*video.target_size_mib, 6) : "";
        const std::string resolution_argument = video.resolution ? resolution_to_argument(*video.resolution) : "";

        std::vector<const char*> args = { editor_program_path.c_str(), "--progress" };
        if(options.precise)
            args.push_back("--precise");
        if(audio)
            args.insert(args.end(), { "--audio-streams", audio_streams_argument.c_str() });
        if(audio && audio->merge)
            args.push_back("--merge-audio");
        if(options.audio_codec)
            args.insert(args.end(), { "--audio-codec", options.audio_codec->c_str() });
        if(video.codec)
            args.insert(args.end(), { "--video-codec", video.codec->c_str() });
        if(video.target_size_mib)
            args.insert(args.end(), { "--target-size", target_size_argument.c_str() });
        if(video.resolution)
            args.insert(args.end(), { "--resolution", resolution_argument.c_str() });
        if(video.tonemap)
            args.push_back("--tonemap");
        if(video.yuv420)
            args.push_back("--yuv420");
        if(options.device)
            args.insert(args.end(), { "--device", options.device->c_str() });
        if(!sections.empty())
            args.insert(args.end(), { "--sections", sections_argument.c_str() });
        args.insert(args.end(), { input_video.filepath.c_str(), output_filepath.c_str(), nullptr });

        int progress_fd = -1;
        const pid_t pid = exec_program(args.data(), &progress_fd);
        if(pid == -1)
            return false;

        set_program_pipe_nonblocking(progress_fd);

        Job job;
        job.info = { next_job_id++, input_video.filepath, output_filepath, input_video.game_title, get_output_duration_seconds(input_video, sections), options };
        job.pid = pid;
        job.progress_pipe.fd = progress_fd;
        job.start_time = std::chrono::steady_clock::now();
        jobs.push_back(std::move(job));
        ++active_jobs_change_counter;
        return true;
    }

    void VideoEditorJobs::cancel_job(Job &job) {
        if(job.cancelled)
            return;

        terminate_process(job.pid);
        job.cancelled = true;
        job.cancel_time = std::chrono::steady_clock::now();
        ++active_jobs_change_counter;
    }

    void VideoEditorJobs::cancel(uint64_t id) {
        for(Job &job : jobs) {
            if(job.info.id == id)
                cancel_job(job);
        }
    }

    void VideoEditorJobs::cancel_all() {
        for(Job &job : jobs) {
            cancel_job(job);
        }
    }

    std::vector<VideoEditorJobInfo> VideoEditorJobs::get_active_jobs() const {
        std::vector<VideoEditorJobInfo> active_jobs;
        for(const Job &job : jobs) {
            if(!job.cancelled)
                active_jobs.push_back(job.info);
        }
        return active_jobs;
    }

    bool VideoEditorJobs::is_rendering_to(const std::string &output_filepath) const {
        return std::any_of(jobs.begin(), jobs.end(), [&output_filepath](const Job &job) {
            return !job.cancelled && job.info.output_filepath == output_filepath;
        });
    }

    uint64_t VideoEditorJobs::get_active_jobs_change_counter() const {
        return active_jobs_change_counter;
    }

    VideoEditorJobProgress VideoEditorJobs::get_progress(uint64_t id) const {
        for(const Job &job : jobs) {
            if(job.info.id == id)
                return job.progress_pipe.progress;
        }
        return {};
    }

    void VideoEditorJobs::update() {
        taking_long_job_outputs.clear();
        finished_jobs.clear();
        poll_jobs();
        run_callbacks();
    }

    void VideoEditorJobs::poll_jobs() {
        for(auto it = jobs.begin(); it != jobs.end();) {
            read_progress(it->progress_pipe);

#ifdef _WIN32
            const bool still_running = process_is_running(it->pid);
            if(still_running) {
                if(it->cancelled && std::chrono::steady_clock::now() - it->cancel_time >= cancel_timeout)
                    kill_process(it->pid);

                if(!it->cancelled && !it->reported_taking_long && has_taken_longer_than(it->start_time, taking_long_timeout_seconds)) {
                    it->reported_taking_long = true;
                    taking_long_job_outputs.push_back(it->info.output_filepath);
                }
                ++it;
                continue;
            }

            const int exit_code = process_get_exit_code(it->pid);
            const bool success = exit_code == 0;
#else
            int status = 0;
            const pid_t result = waitpid(it->pid, &status, WNOHANG);
            if(result == 0 || (result == -1 && errno == EINTR)) {
                if(it->cancelled && std::chrono::steady_clock::now() - it->cancel_time >= cancel_timeout)
                    kill(it->pid, SIGKILL);

                if(!it->cancelled && !it->reported_taking_long && has_taken_longer_than(it->start_time, taking_long_timeout_seconds)) {
                    it->reported_taking_long = true;
                    taking_long_job_outputs.push_back(it->info.output_filepath);
                }
                ++it;
                continue;
            }

            const bool success = result == it->pid && process_exited_successfully(status);
#endif
            if(!it->cancelled || success) {
                finished_jobs.push_back({std::move(it->info.output_filepath), std::move(it->info.game_title), success});
                ++active_jobs_change_counter;
            }
            close_program_pipe(it->progress_pipe.fd);
            it = jobs.erase(it);
        }
    }

    void VideoEditorJobs::run_callbacks() {
        if(on_taking_long) {
            for(const std::string &output_filepath : taking_long_job_outputs) {
                on_taking_long(output_filepath);
            }
        }

        if(on_finished) {
            for(const VideoEditorFinishedJob &finished_job : finished_jobs) {
                on_finished(finished_job);
            }
        }
    }
}

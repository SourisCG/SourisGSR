#include "../include/VideoThumbnails.hpp"
#include "../include/Process.hpp"
#include "../include/RecordedVideos.hpp"
#include "../include/Utils.hpp"

#include <algorithm>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>

namespace gsr {
    static const time_t stale_temp_thumbnail_seconds = 60;

    static bool wait_until_process_exits(pid_t pid) {
        siginfo_t info;
        while(waitid(P_PID, pid, &info, WEXITED | WNOWAIT) == -1) {
            if(errno != EINTR)
                return false;
        }
        return true;
    }

    static bool reap_process(pid_t pid) {
        int status = 0;
        while(waitpid(pid, &status, 0) == -1) {
            if(errno != EINTR)
                return false;
        }
        return WIFEXITED(status) && WEXITSTATUS(status) == 0;
    }

    static std::string get_thumbnails_dir() {
        return get_cache_dir() + "/thumbnails";
    }

    static std::string get_thumbnail_filepath(const std::string &video_filepath) {
        return get_thumbnails_dir() + "/" + get_recorded_video_cache_name(video_filepath) + ".jpg";
    }

    void remove_video_thumbnail(const std::string &video_filepath) {
        unlink(get_thumbnail_filepath(video_filepath).c_str());
    }

    VideoThumbnails::VideoThumbnails(std::string thumbnailer_program_path) :
        thumbnailer_program_path(std::move(thumbnailer_program_path)),
        thumbnails_dir(get_thumbnails_dir())
    {
        worker.thread = std::thread(&VideoThumbnails::worker_main, this);
    }

    VideoThumbnails::~VideoThumbnails() {
        {
            std::lock_guard<std::mutex> lock(worker.mutex);
            worker.stop = true;
            if(worker.thumbnailer_pid != -1)
                kill(worker.thumbnailer_pid, SIGKILL);
        }
        worker.wakeup.notify_one();
        worker.thread.join();
    }

    void VideoThumbnails::set_wanted_thumbnails(const std::vector<std::string> &video_filepaths_in_load_order) {
        wanted_video_filepaths.clear();
        wanted_video_filepaths.insert(video_filepaths_in_load_order.begin(), video_filepaths_in_load_order.end());
        for(auto it = textures.begin(); it != textures.end();) {
            if(wanted_video_filepaths.count(it->first) == 0)
                it = textures.erase(it);
            else
                ++it;
        }

        {
            std::lock_guard<std::mutex> lock(worker.mutex);
            received_images.swap(worker.loaded_images);
            worker.queue.clear();
            for(const std::string &video_filepath : video_filepaths_in_load_order) {
                if(should_load_thumbnail(video_filepath))
                    worker.queue.push_back(video_filepath);
            }
        }
        worker.wakeup.notify_one();
        create_textures_from_received_images();
    }

    void VideoThumbnails::update() {
        {
            std::lock_guard<std::mutex> lock(worker.mutex);
            received_images.swap(worker.loaded_images);
        }
        create_textures_from_received_images();
    }

    mgl::Texture* VideoThumbnails::get_thumbnail(const std::string &video_filepath) {
        auto it = textures.find(video_filepath);
        return it == textures.end() ? nullptr : &it->second;
    }

    bool VideoThumbnails::should_load_thumbnail(const std::string &video_filepath) const {
        const bool is_received = std::any_of(received_images.begin(), received_images.end(), [&video_filepath](const LoadedImage &loaded_image) {
            return loaded_image.video_filepath == video_filepath;
        });
        return !is_received && video_filepath != worker.current_video_filepath && textures.count(video_filepath) == 0
            && failed_video_filepaths.count(video_filepath) == 0;
    }

    void VideoThumbnails::create_textures_from_received_images() {
        for(LoadedImage &loaded_image : received_images) {
            if(!loaded_image.image) {
                failed_video_filepaths.insert(loaded_image.video_filepath);
                continue;
            }

            if(wanted_video_filepaths.count(loaded_image.video_filepath) == 0)
                continue;

            mgl::Texture texture;
            if(texture.load_from_image(*loaded_image.image))
                textures.emplace(std::move(loaded_image.video_filepath), std::move(texture));
            else
                failed_video_filepaths.insert(std::move(loaded_image.video_filepath));
        }
        received_images.clear();
    }

    static void remove_stale_temp_thumbnails(const std::string &thumbnails_dir) {
        DIR *dir = opendir(thumbnails_dir.c_str());
        if(!dir)
            return;

        const time_t now = time(nullptr);
        while(struct dirent *entry = readdir(dir)) {
            if(!strstr(entry->d_name, ".jpg."))
                continue;

            const std::string filepath = thumbnails_dir + "/" + entry->d_name;
            struct stat st;
            if(stat(filepath.c_str(), &st) == 0 && now - st.st_mtime >= stale_temp_thumbnail_seconds)
                unlink(filepath.c_str());
        }
        closedir(dir);
    }

    void VideoThumbnails::worker_main() {
        create_directory_recursive(thumbnails_dir.data());
        remove_stale_temp_thumbnails(thumbnails_dir);
        for(;;) {
            std::string video_filepath;
            {
                std::unique_lock<std::mutex> lock(worker.mutex);
                worker.wakeup.wait(lock, [this] { return worker.stop || !worker.queue.empty(); });
                if(worker.stop)
                    return;

                video_filepath = std::move(worker.queue.front());
                worker.queue.erase(worker.queue.begin());
                worker.current_video_filepath = video_filepath;
            }

            std::unique_ptr<mgl::Image> image = load_thumbnail_image(video_filepath);

            std::lock_guard<std::mutex> lock(worker.mutex);
            worker.current_video_filepath.clear();
            worker.loaded_images.push_back({std::move(video_filepath), std::move(image)});
        }
    }

    std::unique_ptr<mgl::Image> VideoThumbnails::load_thumbnail_image(const std::string &video_filepath) {
        const std::string thumbnail_filepath = get_thumbnail_filepath(video_filepath);
        if(access(thumbnail_filepath.c_str(), F_OK) != 0 && !generate_thumbnail(video_filepath, thumbnail_filepath))
            return nullptr;

        auto image = std::make_unique<mgl::Image>();
        if(!image->load_from_file(thumbnail_filepath.c_str())) {
            fprintf(stderr, "gsr-ui error: failed to load thumbnail %s, removing it\n", thumbnail_filepath.c_str());
            unlink(thumbnail_filepath.c_str());
            return nullptr;
        }
        return image;
    }

    bool VideoThumbnails::generate_thumbnail(const std::string &video_filepath, const std::string &thumbnail_filepath) {
        const char *args[] = { thumbnailer_program_path.c_str(), video_filepath.c_str(), thumbnail_filepath.c_str(), nullptr };
        pid_t pid = -1;
        {
            std::lock_guard<std::mutex> lock(worker.mutex);
            if(worker.stop)
                return false;

            pid = exec_program(args, nullptr, false);
            worker.thumbnailer_pid = pid;
        }

        if(pid == -1)
            return false;

        wait_until_process_exits(pid);

        std::lock_guard<std::mutex> lock(worker.mutex);
        worker.thumbnailer_pid = -1;
        return reap_process(pid);
    }
}

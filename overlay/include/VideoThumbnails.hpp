#pragma once

#include <mglpp/graphics/Image.hpp>
#include <mglpp/graphics/Texture.hpp>

#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#ifdef _WIN32
#include "Win32Compat.hpp"
#else
#include <sys/types.h>
#endif

namespace gsr {
    static const float thumbnail_height_to_width_ratio = 9.0f / 16.0f;

    void remove_video_thumbnail(const std::string &video_filepath);

    class VideoThumbnails {
    public:
        VideoThumbnails(std::string thumbnailer_program_path);
        VideoThumbnails(const VideoThumbnails&) = delete;
        VideoThumbnails& operator=(const VideoThumbnails&) = delete;
        ~VideoThumbnails();

        void set_wanted_thumbnails(const std::vector<std::string> &video_filepaths_in_load_order);
        void update();
        mgl::Texture* get_thumbnail(const std::string &video_filepath);
    private:
        struct LoadedImage {
            std::string video_filepath;
            std::unique_ptr<mgl::Image> image;
        };

        struct Worker {
            std::mutex mutex;
            std::condition_variable wakeup;
            std::vector<std::string> queue;
            std::string current_video_filepath;
            std::vector<LoadedImage> loaded_images;
            pid_t thumbnailer_pid = -1;
            bool stop = false;
            std::thread thread;
        };

        void worker_main();
        std::unique_ptr<mgl::Image> load_thumbnail_image(const std::string &video_filepath);
        bool generate_thumbnail(const std::string &video_filepath, const std::string &thumbnail_filepath);
        bool should_load_thumbnail(const std::string &video_filepath) const;
        void create_textures_from_received_images();
    private:
        std::string thumbnailer_program_path;
        std::string thumbnails_dir;
        std::unordered_set<std::string> wanted_video_filepaths;
        std::unordered_set<std::string> failed_video_filepaths;
        std::unordered_map<std::string, mgl::Texture> textures;
        std::vector<LoadedImage> received_images;
        Worker worker;
    };
}

#include "../include/VideoMetadata.hpp"
#include "../include/Process.hpp"
#include "../include/Utils.hpp"

#include <cmath>
#include <stdio.h>
#include <stdlib.h>

namespace gsr {
    static std::optional<double> parse_duration(const std::string &value) {
        char *end = nullptr;
        const double duration = strtod(value.c_str(), &end);
        if(value.empty() || *end != '\0' || !std::isfinite(duration) || duration < 0.0)
            return std::nullopt;
        return duration;
    }

    VideoMetadata get_video_metadata(const std::string &metadata_program_path, const std::string &video_filepath) {
        VideoMetadata metadata;
        std::string output;
        const char *args[] = { metadata_program_path.c_str(), video_filepath.c_str(), nullptr };
        if(exec_program_get_stdout(args, output) != 0) {
            fprintf(stderr, "gsr-ui error: failed to get the metadata of %s\n", video_filepath.c_str());
            return metadata;
        }

        string_split_char(output, '\n', [&metadata](std::string_view line) {
            const size_t separator = line.find('=');
            if(separator != std::string_view::npos && line.substr(0, separator) == "duration")
                metadata.duration_seconds = parse_duration(std::string(line.substr(separator + 1)));
            return true;
        });
        return metadata;
    }
}

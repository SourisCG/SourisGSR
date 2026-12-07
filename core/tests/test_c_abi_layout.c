/* Compile-time ABI layout checks shared by the C core and the Rust SDK.
   These catch accidental field reordering/size changes that would silently
   corrupt the sgsr_config passed across the FFI boundary. */
#include "../../include/souris_gsr.h"
#include <stddef.h>
#include <stdio.h>

_Static_assert(SGSR_API_VERSION == 3, "bump SGSR_API_VERSION intentionally");
_Static_assert(offsetof(sgsr_config, video_source) == 0, "video_source must be first");
_Static_assert(offsetof(sgsr_config, fps) == sizeof(sgsr_source),
               "fps must directly follow video_source");
_Static_assert(offsetof(sgsr_config, output_path) >
                   offsetof(sgsr_config, container),
               "string pointer order changed");
_Static_assert(offsetof(sgsr_config, audio_limiter) >
                   offsetof(sgsr_config, separate_audio_tracks),
               "v2 fields reordered");
_Static_assert(offsetof(sgsr_config, pixel_format) >
                   offsetof(sgsr_config, tune),
               "v3 fields reordered");
_Static_assert(sizeof(((sgsr_config*)0)->video_source.id) == 256, "source id size");
_Static_assert(sizeof(((sgsr_event*)0)->message) == 512, "event message size");
_Static_assert(sizeof(sgsr_channel_levels) == 8 * sizeof(float), "levels layout");

int main(void) {
    printf("C ABI layout: config=%zu source=%zu event=%zu\n",
           sizeof(sgsr_config), sizeof(sgsr_source), sizeof(sgsr_event));
    printf("offsets: fps=%zu output=%zu audio_limiter=%zu bitrate_mode=%zu\n",
           offsetof(sgsr_config, fps), offsetof(sgsr_config, output_path),
           offsetof(sgsr_config, audio_limiter), offsetof(sgsr_config, bitrate_mode));
    /* Start_ex minimum prefix must be within the struct. */
    if(offsetof(sgsr_config, resolution_preset) >= sizeof(sgsr_config))
        return 1;
    return 0;
}

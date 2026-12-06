#include "volume.h"

float volume_to_gain(float volume) {
    if (volume <= 0.0f)
        return 0.0f;
    if (volume >= 1.0f)
        return 1.0f;
    return volume * volume * volume;
}

#include "driver_setup.h"

#ifdef _WIN32

#include <stdlib.h>

static void set_environment_variable(const char *name, const char *value) {
    _putenv_s(name, value);
}

void set_environment_variables(void) {
    /* Same goals as the Linux version: avoid the nvidia p2 power state, stop
       driver frame buffering and don't force a specific hardware driver. */
    set_environment_variable("CUDA_DISABLE_PERF_BOOST", "1");
    set_environment_variable("__GL_MaxFramesAllowed", "1");
    set_environment_variable("__GL_THREADED_OPTIMIZATIONS", "0");
    /* Empty value removes the variable, matching unsetenv on POSIX. */
    set_environment_variable("LIBVA_DRIVER_NAME", "");
    set_environment_variable("__GL_SYNC_TO_VBLANK", "");
    set_environment_variable("vblank_mode", "");
    set_environment_variable("AMD_DEBUG", "");
}

void install_cuda_no_stable_perf_limit(const char *program_name) {
    /* This installs a Linux nvidia application profile; nothing to do on Windows. */
    (void)program_name;
}

#else

#define _GNU_SOURCE

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

static int create_directory_recursive(char *path) {
    int path_len = strlen(path);
    char *p = path;
    char *end = path + path_len;
    for(;;) {
        char *slash_p = strchr(p, '/');

        if(slash_p == path) {
            ++p;
            continue;
        }

        if(!slash_p)
            slash_p = end;

        char prev_char = *slash_p;
        *slash_p = '\0';
        int err = mkdir(path, S_IRWXU);
        *slash_p = prev_char;

        if(err == -1 && errno != EEXIST)
            return err;

        if(slash_p == end)
            break;
        else
            p = slash_p + 1;
    }
    return 0;
}

void set_environment_variables(void) {
    /* Linux nvidia driver 580.105.08 added the environment variable CUDA_DISABLE_PERF_BOOST to disable the p2 power level issue,
       where running cuda (which includes nvenc) causes the gpu to be forcefully set to p2 power level which on many nvidia gpus
       decreases gpu performance in games. On my GTX 1080 it decreased game performance by 10% for absolutely no reason. */
    setenv("CUDA_DISABLE_PERF_BOOST", "1", true);
    /* Stop nvidia driver from buffering frames */
    setenv("__GL_MaxFramesAllowed", "1", true);
    /* If this is set to 1 then cuGraphicsGLRegisterImage will fail for egl context with error: invalid OpenGL or DirectX context,
       so we overwrite it */
    setenv("__GL_THREADED_OPTIMIZATIONS", "0", true);
    /* Some people set this to nvidia (for nvdec) or vdpau (for nvidia vdpau), which breaks gpu screen recorder since
       nvidia doesn't support vaapi and nvidia-vaapi-driver doesn't support encoding yet.
       Let vaapi find the right vaapi driver instead of forcing a specific one. */
    unsetenv("LIBVA_DRIVER_NAME");
    /* Some people set this to force all applications to vsync on nvidia, but this makes eglSwapBuffers never return. */
    unsetenv("__GL_SYNC_TO_VBLANK");
    /* Same as above, but for amd/intel */
    unsetenv("vblank_mode");
    /* Faster vaapi decoding when multiple vaapi instances are running */
    setenv("AMD_DEBUG", "lowlatencydec", true);
    setenv("AMD_DEBUG", "lowlatencyenc", true);
}

void install_cuda_no_stable_perf_limit(const char *program_name) {
    if(access("/proc/driver/nvidia/version", F_OK) != 0)
        return;

    const char *home = getenv("HOME");
    if(!home) {
        fprintf(stderr, "%s warning: install_cuda_no_stable_perf_limit: $HOME not set\n", program_name);
        return;
    }

    char nv_profiles_path[4096];
    snprintf(nv_profiles_path, sizeof(nv_profiles_path), "%s/.nv/nvidia-application-profiles-rc.d", home);

    if(create_directory_recursive(nv_profiles_path) != 0) {
        fprintf(stderr, "%s warning: install_cuda_no_stable_perf_limit: failed to create directory: %s\n", program_name, nv_profiles_path);
        return;
    }

    snprintf(nv_profiles_path, sizeof(nv_profiles_path), "%s/.nv/nvidia-application-profiles-rc.d/10-%s-cuda-no-stable-perf-limit", home, program_name);

    FILE *f = fopen(nv_profiles_path, "wb");
    if(!f) {
        fprintf(stderr, "%s warning: install_cuda_no_stable_perf_limit: failed to create file: %s\n", program_name, nv_profiles_path);
        return;
    }

    fprintf(f,
        "{\n"
        "    \"profiles\": [\n"
        "        {\n"
        "            \"name\": \"CudaNoStablePerfLimit\",\n"
        "            \"settings\": [\"0x166c5e\", 0]\n"
        "        }\n"
        "    ],\n"
        "    \"rules\": [\n"
        "        { \"pattern\": \"%s\", \"profile\": \"CudaNoStablePerfLimit\" }\n"
        "    ]\n"
        "}\n", program_name);
    fclose(f);
}

#endif

![](https://dec05eba.com/images/gpu_screen_recorder_logo_small.png)

# GPU Screen Recorder UI
A fullscreen overlay UI for [GPU Screen Recorder](https://git.dec05eba.com/gpu-screen-recorder/about/) in the style of ShadowPlay.\
The application is currently primarly designed for X11 but it can run on Wayland as well through XWayland on some platforms and native Wayland on others, with some caveats because of Wayland limitations.

# Installation
If you are running an Arch Linux based distro then you can find gpu screen recorder ui in the official repositories under the name sgsr-ui (`sudo pacman -S sgsr-ui`).\
If you are running another distro then you can run `sudo ./install.sh`, but you need to manually install the dependencies, as described below.\
You can also install gpu screen recorder from [flathub](https://flathub.org/apps/details/com.dec05eba.gpu_screen_recorder) which includes this UI.

Note that the program (or more specifically `gsr-global-hotkeys`) has to be installed to a location that is mounted without `nosuid`.

# Usage
Start the program by running `sgsr-ui` or clicking on `GPU Screen Recorder` on your desktop or in your application launcher.
Press `Left Alt+Z` to show/hide the UI. Go into the settings (the icon on the right) to view all of the different hotkeys configured.

If you want the program to start on system startup and have it running in the background where it can be controlled with the hotkeys at any time
then open the UI and go into the settings (the icon on the right) and enable "Start program on system startup?".
The application will be added to `~/.config/autostart/sgsr-ui.desktop`. This will be launched automatically when you use a desktop environment,
but if you use a minimal window manager then you need to use a XDG autostart program such as `dex` (for example run `dex -a -s ~/.config/autostart` at startup),
or launch the program manually from your window manager startup script.

A program called `sgsr-ui-cli` is also installed when installing this software. This can be used to remotely control the UI. Run `sgsr-ui-cli --help` to list the available commands.

## Running a command on saved files
The screenshot settings have the option "Command to open the screenshot with" and the replay and recording settings have the option "Command to run on the saved video".
The command is run in the background with `/bin/sh -c` after the file has been saved, and after it has been moved and renamed by the "Organize ... into folders" and "Name the ... file after the captured application" options.
These arguments are added to the end of the command:
* Screenshot: `$1` is the absolute path to the screenshot.
* Replay and recording: `$1` is the absolute path to the video and `$2` is `replay` for replays and `regular` for recordings. Recordings in a replay or streaming session are also `regular`.

For example this script, set as the command `/home/user/on_video_saved.sh`, moves replays to another directory:
```sh
#!/bin/sh
if [ "$2" = "replay" ]; then
    mv "$1" /home/user/Replays/
fi
```
On flatpak the command is run on the host system.

## Video editor
The video editor has these keyboard shortcuts:
* `Insert`: Insert a section at the current position, the same as the "Insert section" button. If the current position is inside a section then the section is split into two at the current position.
* `Home`: Set the start of a section at the current position, the same as the "Set start" button.
* `End`: Set the end of a section at the current position, the same as the "Set end" button.
* `Delete`: Remove the section at the current position, the same as the "Remove section" button.
* `Space`: Pause or resume the video.
* `F`: Toggle fullscreen.
* `.`: Pause and step one frame forward.
* `,`: Pause and step one frame backward.
* `Right`: Seek 5 seconds forward.
* `Left`: Seek 5 seconds backward.

`.`, `,`, `Right` and `Left` repeat while held down. When "Only play sections" is enabled, frame stepping and seeking skip the parts of the video that are outside of the sections.

The sections are shown in the playback bar. Click or drag in the playback bar to seek.
Right click and drag in the playback bar to create a section between where the drag starts and ends. A section the drag starts or ends in is cut there, and the part of it that the drag covers is removed. Sections inside the dragged range are removed.
Left click and drag the edge of a section to move it. Other sections that it then covers are cut or removed in the same way.

Edited videos are rendered with the lowest cpu priority (`SCHED_IDLE`). Rendering uses all of the cpu when nothing else needs it, but games and other programs always run first,
so rendering takes longer while they keep the cpu busy. This only affects the cpu, video decoding and encoding on the gpu run as usual.

# Dependencies
GPU Screen Recorder UI uses meson build system so you need to install `meson` to build GPU Screen Recorder UI.

## Build dependencies
These are the dependencies needed to build GPU Screen Recorder UI:

* x11 (libx11, libxrandr, libxrender, libxcomposite, libxfixes, libxext, libxi, libxcursor)
* wayland (wayland-client, wayland-egl, wayland-scanner)
* libxkbcommon
* libglvnd (which provides libgl, libglx and libegl)
* linux-api-headers
* libpulse (libpulse-simple)
* libdrm
* libdbus
* libpango (pangoft2)
* setcap (libcap)
* ffmpeg (libavcodec, libavformat, libavfilter, libavutil, libswresample, libswscale)
* libva

If GPU Screen Recorder was built with the `-Dffmpeg_shared=true -Dffmpeg_decoding=true` meson options and installed to the same prefix then GPU Screen Recorder UI uses that ffmpeg build instead of the system ffmpeg.

## Runtime dependencies
There are also additional dependencies needed at runtime:

* [GPU Screen Recorder](https://git.dec05eba.com/gpu-screen-recorder/) (version 5.0.0 or later)
* [GPU Screen Recorder Notification](https://git.dec05eba.com/gpu-screen-recorder-notification/)

The video editor decodes videos with the GPU when possible and falls back to decoding on the CPU otherwise.
GPU decoding on AMD and Intel requires a VA-API driver (mesa for AMD, intel-media-driver for Intel) and on NVIDIA it requires the proprietary NVIDIA driver.

## Translation guide
GPU Screen Recorder UI uses its own translation system for it. See the `translations/template.txt` file for the translation template.
Each translation is in its own file based on the locale name, such as `translations/ja.txt` for the japanese translation.

You can translate the program without building it from source code by copying the translation file to `/usr/share/sgsr-ui/translations/` folder (if installed as a system package) or to `/var/lib/flatpak/app/com.dec05eba.gpu_screen_recorder/current/active/files/share/sgsr-ui/translations/` (if installed as a flatpak).

You can test the translation by using the `LANG` environment variable, for example `LANG=ja sgsr-ui`.

It's ok to machine-translate text for new features until somebody replaces it with human-translated text. There aren't translators available at hand at any time so we shouldn't block progress because of that.

## Program behavior notes
By default this program has to grab all keyboards and creates a virtual keyboard (`sgsr-ui virtual keyboard`) to make global hotkeys work on all Wayland compositors.\
This might cause issues for you if you use keyboard remapping software. To workaround this you can go into settings and select "Yes, but only grab virtual devices" or "Yes, but don't grab devices".\
If you use keyboard remapping software such as keyd then make sure to make it ignore "sgsr-ui virtual keyboard" (dec0:5eba device id), otherwise your keyboard can get locked
as gpu screen recorder tries to grab keys and keyd grabs gpu screen recorder, leading to a lock.\
If you are stuck in such a lock where you cant press and keyboard keys you can press (left) ctrl+shift+alt+esc to close gpu screen recorder and remove it from system startup.

# License
This software is licensed under GPL-3.0-only, see the LICENSE file for more information.\
`external/picojson.h` is an external library licensed under 2-clause BSD license, see `external_licenses/LICENSE-picojson`.\
`images/default.cur` it part of the [Adwaita icon theme](https://gitlab.gnome.org/GNOME/adwaita-icon-theme/-/tree/master) which is licensed under `CC BY-SA 3.0`, see `external_licenses/LICENSE-Adwaita-icon-theme`.\
The controller buttons under `images/` were created by [Julio Cacko](https://juliocacko.itch.io/free-input-prompts) and they are licensed under `CC0 1.0 Universal`, see `external_licenses/LICENSE-Free-Input-Prompts`.\
The PlayStation logo under `images/` was created by [ArksDigital](https://arks.itch.io/ps4-buttons) and it's licensed under `CC BY 4.0`, see `external_licenses/LICENSE-PS4-Buttons`.\
The Xbox guide button (`images/xbox_guide.png`) is based on [Kenney's input prompts](https://kenney.nl/assets/input-prompts) and it's licensed under `CC0 1.0 Universal`, see `external_licenses/LICENSE-Kenney-Input-Prompts`.\
The generic controller buttons (`images/generic_*.png`) are from the [Gamepad Prompt Asset Pack](https://github.com/AL2009man/Gamepad-Prompt-Asset-Pack) by Al. Lopez and they are licensed under `MIT`, see `external_licenses/LICENSE-Gamepad-Prompt-Asset-Pack`.\
`tools/gsr-game-tracker` builds a native non-steam games list from the [ananicy-rules](https://github.com/CachyOS/ananicy-rules) project which is licensed under `GPL-3.0`, see `external_licenses/LICENSE-ananicy-rules`.\
The Wayland protocol files under `protocol/` and `depends/mglpp/depends/mgl/protocol/` are licensed under `MIT` and `HPND`, see `external_licenses/LICENSE-wayland-protocols`.\
`depends/mglpp` is licensed under `MIT`, see `external_licenses/LICENSE-mglpp`.\
`depends/mglpp/depends/mgl` is licensed under `MIT`, see `external_licenses/LICENSE-mgl`.\
`depends/mglpp/depends/mgl/external/stb_image.h` is licensed under `MIT` or public domain, see `external_licenses/LICENSE-stb_image`.

# Reporting bugs, contributing patches, questions or donation
See [https://git.dec05eba.com/?p=about](https://git.dec05eba.com/?p=about).\
I'm looking for somebody that can create sound effects for the notifications.

# Demo
[![Click here to watch a demo video on youtube](https://img.youtube.com/vi/SOqXusCTXXA/0.jpg)](https://www.youtube.com/watch?v=SOqXusCTXXA)

# Screenshots
![](https://dec05eba.com/images/front_page.jpg)
![](https://dec05eba.com/images/settings_page.jpg)

# Known issues
* The background of the UI is black when opening the UI while a Wayland application is focused on COSMIC. This is an issue with COSMIC.
* When the program is first installed and launched on GNOME the game name (folder) is just "Desktop" instead of the actual game name (window title). To fix this you have to logout and login once after the initial install, to load the gnome extension that is installed on the system.

# FAQ
## I use a non-qwerty keyboard layout and I have an issue with incorrect keys registered in the software
This is a KDE Plasma Wayland issue. Use `setxkbmap <language>` command, for example `setxkbmap se` to make sure X11 applications (such as this one) gets updated to use your languages keyboard layout.
## "Save to clipboard" option doesn't work for screenshots
Some Wayland compositors don't support copying images on the clipboard between X11 and Wayland applications. GPU Screen Recorder UI is an X11 application. It can't be done properly on Wayland
since Wayland doesn't support a non-focused application from setting the clipboard, so it can't work with GPU Screen Recorder hotkey usage. Use X11 if you want a functioning desktop.
## The controller hotkey and steam overlap (home button brings up steam overlay)
You can either disable the steam overlay or in steam click Steam->Settings->Controller and then click "Begin Test" under "Test Device Inputs". Click on "Setup Device Inputs" and configure controller buttons there and when you get to the home button press X to unbind it from steam.
## The UI looks messed up on my Wayland system
Wayland doesn't support GPU Screen Recorder UI properly. Some Wayland environments can display GPU Screen Recorder UI pretty well (such as KDE Plasma and Gnome) while others can't.
This is an issue in Wayland and it may be the case that it will never be fixed. Use X11 if you experience issues.

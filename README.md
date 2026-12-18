<!--
Copyright (C) 2019 Casper Meijn <casper@meijn.net>

SPDX-License-Identifier: GPL-3.0-or-later
-->

# ONVIFViewer

**ONVIF and XMEye/Sofia IP camera viewer for the Linux desktop, Plasma Mobile and Windows**

The goal of this project is to replace the proprietary app that was needed to configure and view my IP camera. The ONVIF protocol can be used to view and configure many types of camera's and is a open standard that can be implemented using standard SOAP libraries. Using Qt6 for the back-end and Kirigami UI framework makes this application a cross-platform solution. The primary focus is Plasma mobile and the Linux desktop, but an Android build is also available. 

This project was started as part of the [ONVIF Open Source Spotlight Challange](https://onvif-spotlight.bemyapp.com/#/projects/5ae0bbf7f98fde00047f0605) and the application finished in [fourth place](https://www.onvif.org/blog/2018/07/onvif-challenge-announces-top-10/) (out of 37 submissions). 
Before this project started, there was no open-source application for viewing ONVIF cameras for Plasma Mobile and Linux desktop. Neither is there a simple to use open-source C++ library to communicate with ONVIF cameras. The communication with the camera is implemented from scratch (using KDSoap) and modular designed, so that it can be separated into a reusable library at a later stage.

> **Note:** This repository is a fork maintained by Romário Andrade. It ports the
> application to Qt6/KF6 and fixes issues with cameras that don't fully comply
> with the ONVIF specification. All credit for the original application goes to
> Casper Meijn — the upstream project lives at
> <https://gitlab.com/caspermeijn/onvifviewer>.


## Current state

This fork is under active development. The application has been ported to Qt6
and KDE Frameworks 6 (KF6), and the focus is on making the viewer work with
real-world IP cameras — including the many models that don't fully comply with
the ONVIF specification.

Features added in this fork include:

- **Cameras:** automatic discovery on the LAN; ONVIF cameras and native
  support for XMEye/Sofia (DVRIP) cameras that have no working ONVIF;
  automatic reconnection when a camera drops off the network.
- **Viewing:** a single-screen UI with a camera sidebar and a grid view;
  per-camera stream transport and video profile selection; rotation and
  horizontal/vertical mirroring for sideways or upside-down cameras;
  remembered digital zoom and pan (wheel/drag or toolbar); an audio preview
  with a mute toggle; snapshot download.
- **PTZ:** press-and-hold pan, tilt and zoom, and a home position.
- **Recording:** record ONVIF camera streams to disk, optionally split into
  time-based segments or from the lower-resolution substream; a gallery of the
  recordings with thumbnails and a built-in player.
- **SD card:** browse, play back and download the recordings stored on a
  camera's SD card, for cameras that support ONVIF Profile G.
- **Diagnostics:** a camera information dialog and a diagnostic report, with
  passwords and addresses removed, to attach to bug reports.

The original author, Casper Meijn, stopped development on the upstream project;
this fork picks it back up. Contributions are welcome — feel free to open an
issue or send a merge/pull request.

## Translations
You can help translating this application using [Weblate](https://hosted.weblate.org/engage/onvifviewer/). You can login on the website and translate the texts to your language. The translations will be included in the next release.

[<img src="https://hosted.weblate.org/widgets/onvifviewer/-/287x66-grey.png" alt="Vertalingsstatus" />](https://hosted.weblate.org/engage/onvifviewer/?utm_source=widget)

## Building from source
It is also possible to build the application yourself. This requires Qt6, KDE Frameworks 6 (KF6), Kirigami and KDSoap to be installed.

### Dependencies

On Debian/Ubuntu based distributions you can install the build dependencies with:

    sudo apt install \
        build-essential cmake extra-cmake-modules gettext \
        qt6-base-dev qt6-declarative-dev qt6-svg-dev qt6-multimedia-dev \
        libkf6coreaddons-dev libkf6i18n-dev libkf6xmlgui-dev libkirigami-dev \
        libkdsoap-dev libkdsoapwsdiscoveryclient-dev libmpv-dev

To run the application you also need these QML runtime modules and the icon theme:

    sudo apt install \
        qml6-module-org-kde-kirigami qml6-module-org-kde-desktop \
        qml6-module-qtquick-controls qml6-module-qtquick-layouts \
        qml6-module-qtquick-window qml6-module-qtquick-templates \
        qml6-module-qtqml-models qml6-module-qtmultimedia \
        breeze-icon-theme ffmpeg

The `ffmpeg` command is used for recording, for the thumbnails and durations
in the recordings gallery and for downloading from a camera's SD card; the
rest of the application works without it.

On other distributions install the equivalent packages. The optional
`KDSoapWSDiscoveryClient` library enables automatic discovery of cameras on the
local network. The optional `libmpv` library enables the low-latency video
renderer used for all cameras (it streams RTSP over TCP). If either optional
library is unavailable, the rest of the application still builds; video falls
back to Qt Multimedia when libmpv is absent.

### Windows

A native Windows build is supported with Qt 6 and KDE Frameworks 6. See
[the Windows build guide](windows/README.md) for dependencies, PowerShell build
and deployment instructions.

### Build

Then build ONVIFViewer using CMake, in a `build-onvifviewer` folder inside the
source tree (git ignores it):

    git clone https://github.com/RomarioAndrade/onvifviewer.git
    cd onvifviewer
    mkdir build-onvifviewer
    cd build-onvifviewer
    cmake -DCMAKE_BUILD_TYPE=Release ..
    make -j$(nproc)
    cd ..

The commands below are run from the `onvifviewer` folder. To rebuild after
changing the code, run `make -j$(nproc)` in `build-onvifviewer` again.

To run the unit tests afterwards:

    cd build-onvifviewer
    ctest
    cd ..

### Run

Run the freshly built binary directly:

    ./build-onvifviewer/bin/onvifviewer

### Install

Optionally install it system-wide:

    cd build-onvifviewer
    sudo make install
    cd ..

## Troubleshooting

### The app crashes (segfault) when viewing an H.265 camera

This concerns the Qt Multimedia fallback, used when ONVIFViewer is built
without `libmpv`. Some GPU/driver combinations crash inside the Qt FFmpeg
backend when hardware-accelerated H.265 (HEVC) decoding fails — it tries to
map an invalid GPU surface and segfaults. To avoid this, the fallback defaults
to **software decoding**. (With `libmpv`, mpv uses hardware decoding only where
it is known to be safe and falls back to software by itself.)

If you know your GPU handles HEVC reliably and want hardware decoding back in
the fallback, set the environment variable to your device type (for example
`vaapi` or `vdpau`):

    QT_FFMPEG_DECODING_HW_DEVICE_TYPES=vaapi ./build-onvifviewer/bin/onvifviewer

### Stuttering, or green/grey blocks in the video

This is caused by packet loss on the RTSP stream, which corrupts the decoder's
reference frames (you will see `RTP: missed N packets` in the terminal). It
happens with UDP transport. When built with `libmpv`, ONVIFViewer plays every
camera through mpv and fetches RTSP over TCP, which retransmits lost packets.
The camera's **Stream transport** setting picks the transport (Automatic means
TCP); if a camera does not accept TCP, try **RTSP over HTTP**.

Without `libmpv` the Qt Multimedia fallback is used. Its FFmpeg backend always
sets up RTSP over UDP, whatever **Stream transport** says, so install
`libmpv-dev` and rebuild if you see this.

### The SD card button does not appear in the recordings gallery

The button only shows for connected cameras that offer the ONVIF Search and
Replay services (Profile G). Many cameras, including most XMEye/Sofia models
(ONVIF on port 8899), have an SD card but do not offer these services, so
their recordings cannot be reached this way yet.

### Recording or SD card downloads do not start

Both run the `ffmpeg` command. Install it (see Dependencies) and make sure it is
on the `PATH`, or put it beside the `onvifviewer` executable (on Windows,
`ffmpeg.exe` beside `onvifviewer.exe`, which is where `windows/build.ps1
-FfmpegExecutable` copies it).

## Attribution 
Google Play and the Google Play logo are trademarks of Google LLC.


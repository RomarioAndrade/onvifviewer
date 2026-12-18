# Building ONVIFViewer on Windows

ONVIFViewer supports a native 64-bit Windows build. The recommended environment
is KDE Craft because it provides Qt 6, KDE Frameworks 6, Kirigami, ECM and
KDSoap built with a compatible toolchain.

## Dependencies

- CMake 3.21 or newer
- Ninja
- a C++17 compiler (MSVC or MinGW)
- Qt 6.4 or newer: Core, Network, SVG, QML, Quick and Quick Controls 2
- ECM, KF6 CoreAddons, I18n, XmlGui and Kirigami
- KDSoap for Qt 6
- Gettext
- optional: KDSoapWSDiscoveryClient
- optional at runtime: `ffmpeg.exe` for recording, gallery thumbnails and SD
  card downloads

All libraries in one build must use the same compiler and architecture. Do not
mix MSVC and MinGW binaries.

## Build

Open a PowerShell prompt in which the selected Qt/KDE environment is active,
then run from the repository root:

```powershell
.\windows\build.ps1 -Configuration Release
```

To include recording support in the distributable directory:

```powershell
.\windows\build.ps1 -Configuration Release `
    -FfmpegExecutable C:\tools\ffmpeg\bin\ffmpeg.exe
```

The script configures, builds and installs the application, then runs
`windeployqt` to collect Qt plugins and QML modules. Copy the runtime DLLs for
KF6, Kirigami and KDSoap from the same KDE Craft environment beside
`onvifviewer.exe`. Their exact names depend on the compiler and dependency
versions used.

Windows Firewall may ask for network access the first time the application is
started. Allow access on private networks so ONVIF multicast and Sofia/XMEye
UDP discovery can find cameras on the LAN.

## Smoke test

From the deployed application directory:

```powershell
.\onvifviewer.exe --test startup
```

Then start normally, add a camera, and verify discovery, live video, snapshot,
PTZ and recording. Recording requires `ffmpeg.exe` either beside the
application or available through `PATH`.

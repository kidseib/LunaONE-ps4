# LunaONE for PS4

This is an unofficial native Amazon Luna client for a PS4 that already runs homebrew. It connects directly to Amazon over the console's network. The first build uses software H.264 decoding and a 720p display buffer.

Install the release package with the console's homebrew package installer. Open LunaONE, pick the country of your Amazon account, and enter the displayed sign-in code on the Amazon page using your phone. Use Left and Right to choose a game and Cross to launch. Hold L3, R3, and R1 together to return to the game list.

## Build on Linux

Install Clang/LLVM, CMake 3.25 or newer, Ninja, Make, GCC, ImageMagick 7, curl, OpenSSL 1.1 for the SDK package tool, and OpenOrbis. Use the Linux `toolchain-llvm-18.tar.gz` archive from [OpenOrbis v0.5.4](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/releases/tag/v0.5.4). Its SHA-256 is `3c7cd5bb593ca74fa1c13fd59f3938dc0fc07985167f7275063019e63abe4526`. Set `OO_PS4_TOOLCHAIN` to the extracted `OpenOrbis/PS4Toolchain` directory.

`PkgTool.Core` runs on Linux and needs OpenSSL 1.1 on the build host. On systems without it, point `LD_LIBRARY_PATH` at a private directory with compatible host libraries from the distribution. The app's HTTPS implementation uses the separately built PS4 Mbed TLS library.

From the repository root, run the following commands.

```sh
app/ps4/build-https-deps.sh build/ps4-https
app/ps4/build-video-deps.sh build/ps4-video
cmake -S . -B build/ps4 -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=cmake/PS4-openorbis.cmake \
  -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF \
  "-DLUNAONE_PS4_DEPENDENCIES=$PWD/build/ps4-https/stage;$PWD/build/ps4-video/stage"
cmake --build build/ps4 --target lunaone_ps4
curl --fail --location https://curl.se/ca/cacert.pem --output build/ps4/cacert.pem
app/ps4/package.sh build/ps4/lunaone_ps4 build/ps4/cacert.pem build/ps4
```

The output is `build/ps4/LunaONE-PS4-alpha.5.pkg`. The build script records the exact source versions and SHA-256 hashes of [curl](https://curl.se/download/curl-8.23.0.tar.xz), [FFmpeg](https://ffmpeg.org/releases/ffmpeg-7.1.3.tar.xz), and the vendored TLS dependencies. FFmpeg is built with its default LGPL licensing. The 8×8 bitmap font is public-domain [font8x8](https://github.com/dhepper/font8x8).

## Console validation

If the package opens, check that it displays an Amazon activation code, lists games after activation, and shows live video and plays audio when a game starts. Verify that DualShock 4 input reaches the game and that the return chord ends the stream. These checks require a PS4 and a Luna account with a playable game.

## Diagnostics

After reproducing an issue, open a PS4 homebrew file manager and copy
`/data/lunaone/ps4-runtime.log` to USB. If it exists, also copy
`/data/lunaone/ps4-runtime.log.previous`. The current log is appended across launches
and rotated at 512 KiB. The log records stage names, transport codes and media
counters. Share only these two log files. A failure before the private storage
folder opens can be reported using the on-screen error.

## Alpha 5 verification status

- Physical PS4 testing reached the storage permission error on alpha 2 and
  reached HTTPS initialization on alpha 3. Alpha 4 addresses the PS4 entropy
  request limit implicated in the HTTPS startup error.
- Alpha 5 adds stage and media diagnostics, uses a 720p30 software-decoding
  profile, and sets native socket address lengths for WebRTC.
- The catalog's Triangle button saves the audio setting. On startup, Cross
  uses the saved sign-in and Triangle starts an account sign-in.
- The current package still needs console confirmation of device-code
  activation, catalog loading, persisted login and settings, stream startup,
  sustained video/audio/input, and clean exit.
- After the first successful stream, test a return to the game list, a
  second launch, and recovery from a temporary network disconnect. The quality
  ceiling should be revisited after obtaining frame and packet counters
  from a physical PS4.

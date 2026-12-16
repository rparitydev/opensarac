# Linux build environment for OpenSARAC (Ubuntu 24.04): the dependencies of the build and of the SDL3 / Game-
# NetworkingSockets source builds (both are fetched by CMake when not installed).
#
#   docker build -t opensarac-linux -f tools/docker/linux-build.Dockerfile tools/docker
#   docker run --rm -v "$PWD":/src:ro opensarac-linux \
#     sh -c 'cmake -S /src -B /build -G Ninja && cmake --build /build && cd /build && ctest --output-on-failure'
# With the game data mounted as well (-v <game dir>:/data:ro -e OPENSARAC_DATA=/data) the full self test runs.
FROM ubuntu:24.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
      build-essential cmake ninja-build git ca-certificates pkg-config python3 \
      libsqlite3-dev libssl-dev libprotobuf-dev protobuf-compiler \
      libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxss-dev libxtst-dev libxkbcommon-dev \
      libwayland-dev wayland-protocols libegl-dev libgl-dev libgles-dev libdrm-dev libgbm-dev \
      libasound2-dev libpulse-dev libdbus-1-dev libudev-dev \
    && rm -rf /var/lib/apt/lists/*

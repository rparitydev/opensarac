# Window test environment on top of linux-build.Dockerfile: virtual display, window manager, sound server and the tools
# of tools/docker/linux-window-test.sh (see there).
FROM opensarac-linux
RUN apt-get update && apt-get install -y --no-install-recommends \
      xvfb xauth x11-utils x11-apps imagemagick xdotool openbox pulseaudio pulseaudio-utils \
    && rm -rf /var/lib/apt/lists/*

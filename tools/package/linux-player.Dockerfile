FROM ubuntu:22.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
    clang-15 g++-12 cmake ninja-build python3.11 pkg-config \
    squashfs-tools file desktop-file-utils librsvg2-bin \
    libasound2-dev libpulse-dev libudev-dev libdbus-1-dev \
    libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev \
    libxfixes-dev libxss-dev libxtst-dev libwayland-dev libxkbcommon-dev \
    libegl1-mesa-dev libgl1-mesa-dev libgl1-mesa-dri libdrm-dev libgbm-dev \
    xvfb xauth python3-pil && rm -rf /var/lib/apt/lists/*
ENV CC=clang-15 CXX=clang++-15

# Copyright 2026 Josef H.B. Schneider <git@netpage.dk>
FROM debian:trixie-slim
RUN dpkg --add-architecture arm64 && apt-get update && \
    apt-get install -y --no-install-recommends cmake make g++-aarch64-linux-gnu g++ pkg-config ca-certificates nlohmann-json3-dev \
      libasound2-dev:arm64 libpulse-dev:arm64 librtlsdr-dev:arm64 libfreetype-dev:arm64 libglib2.0-dev:arm64 \
      libfftw3-dev:arm64 libfaad-dev:arm64 libmpg123-dev:arm64 libusb-1.0-0-dev:arm64 && \
    rm -rf /var/lib/apt/lists/*

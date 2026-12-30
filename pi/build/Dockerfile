# Compiles for the Pi on the server, so the Pi needs no compiler and does no work
FROM debian:trixie
RUN dpkg --add-architecture arm64 && apt-get update -qq && apt-get install -y -qq --no-install-recommends g++-aarch64-linux-gnu libasound2-dev:arm64 >/dev/null

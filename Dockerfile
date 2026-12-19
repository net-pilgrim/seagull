# syntax=docker/dockerfile:1
#
# Seagull multi-protocol traffic generator -- portable container image.
#
# Multi-stage: the builder compiles from source with the CMake build; the
# runtime image carries only the binaries, the dlopen'able plugin libraries,
# and the bundled example environments. The Dockerfile is architecture-neutral,
# so it builds for both linux/amd64 and linux/arm64 via buildx:
#
#   docker build -t seagull .
#   docker buildx build --platform linux/amd64,linux/arm64 -t seagull .

# ---------------------------------------------------------------------------
# Stage 1: build
# ---------------------------------------------------------------------------
FROM ubuntu:24.04 AS builder

# libssl-dev: headers for libtrans_iptls.so (TLS transport) and lib_crypto.so.
# libyaml-dev: headers for YAML scenario/config support (SEAGULL_WITH_YAML).
RUN apt-get update && apt-get install -y --no-install-recommends \
        g++ make cmake flex bison libssl-dev libyaml-dev \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /src
COPY . .

RUN cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DSEAGULL_WITH_YAML=ON \
    && cmake --build build -j "$(nproc)"

# ---------------------------------------------------------------------------
# Stage 2: runtime
# ---------------------------------------------------------------------------
FROM ubuntu:24.04 AS runtime

# libstdc++6: seagull's core runtime dependency.
# libssl3: needed by the libtrans_iptls.so / lib_crypto.so plugins.
# libyaml-0-2: needed by YAML scenario/config support.
# (bash, needed by the bundled example run/*.sh scripts, is already in the base.)
RUN apt-get update && apt-get install -y --no-install-recommends \
        libstdc++6 libssl3 libyaml-0-2 \
    && rm -rf /var/lib/apt/lists/* \
    && useradd --create-home --uid 10001 seagull

# Layout mirrors the project's historical install layout:
#   binaries + plugin .so  -> /usr/local/bin
#   example environments   -> /opt/seagull/<proto>-env
#   default remote-ctrl dico -> /opt/seagull/config
COPY --from=builder /src/build/bin/ /usr/local/bin/
COPY --from=builder /src/exe-env/ /opt/seagull/
COPY --from=builder /src/generator-control/remote-ctrl.* /opt/seagull/config/

# The example configs write stats/logs to ../logs (relative to each env's run/
# dir). Create those dirs and make the tree writable by the non-root user so
# the bundled scenarios run out of the box.
RUN for d in /opt/seagull/*-env; do mkdir -p "$d/logs"; done \
    && chown -R seagull:seagull /opt/seagull

# Plugins are dlopen'ed by file name; the example scripts also expect this path.
ENV LD_LIBRARY_PATH=/usr/local/bin

USER seagull
WORKDIR /opt/seagull

# `docker run seagull -conf ... -scen ... -dico ...` runs the tool directly;
# with no args it prints the command syntax.
ENTRYPOINT ["seagull"]
CMD ["-help"]

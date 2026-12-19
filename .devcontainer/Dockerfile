FROM ubuntu:24.04

RUN apt-get update && apt-get install -y --no-install-recommends \
        g++ clang make cmake flex bison libssl-dev libyaml-dev gdb git ca-certificates \
    && rm -rf /var/lib/apt/lists/*

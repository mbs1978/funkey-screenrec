FROM --platform=linux/amd64 ubuntu:20.04

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && \
    apt-get install -y --no-install-recommends \
        bash \
        ca-certificates \
        file \
        make \
        pkg-config \
        squashfs-tools \
    && rm -rf /var/lib/apt/lists/*

COPY FunKey-sdk-2.3.0.tar.gz /tmp/FunKey-sdk-2.3.0.tar.gz

RUN mkdir -p /opt/funkey-sdk && \
    tar -xzf /tmp/FunKey-sdk-2.3.0.tar.gz --strip-components=1 -C /opt/funkey-sdk && \
    rm -f /tmp/FunKey-sdk-2.3.0.tar.gz && \
    /opt/funkey-sdk/relocate-sdk.sh

ENV FUNKEY_SDK=/opt/funkey-sdk
WORKDIR /workspace

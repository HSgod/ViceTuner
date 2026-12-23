FROM --platform=linux/amd64 ubuntu:24.04

RUN apt-get update \
 && apt-get install -y --no-install-recommends \
        clang-18 lld-18 llvm-18 llvm-18-dev make wget unzip ca-certificates \
 && rm -rf /var/lib/apt/lists/*

ARG SDK_VERSION=v0.50
ARG SDK_SHA256=2993a69e52fea04a32bf1753318fc60b3f918ab635bdf946870e7d1849557bb2
ARG SDK_CRT_REV=dfcd88c5b30c6afd60a8ee771e46fef23e6a6aa0
ARG SDK_CRT_SHA256=f7c0c8f221c4634355576b4e12d83bda072df0f0614e77147828bc43c6cb1955
RUN wget -q -O /tmp/sdk.zip \
        https://github.com/ps5-payload-dev/sdk/releases/download/${SDK_VERSION}/ps5-payload-sdk.zip \
 && echo "${SDK_SHA256}  /tmp/sdk.zip" | sha256sum -c - \
 && unzip -q -d /opt /tmp/sdk.zip \
 && wget -q -O /tmp/sdk-crt.tar.gz \
        https://github.com/ps5-payload-dev/sdk/archive/${SDK_CRT_REV}.tar.gz \
 && echo "${SDK_CRT_SHA256}  /tmp/sdk-crt.tar.gz" | sha256sum -c - \
 && tar -xzf /tmp/sdk-crt.tar.gz -C /tmp "sdk-${SDK_CRT_REV}/Makefile.inc" "sdk-${SDK_CRT_REV}/crt" \
 && make -C "/tmp/sdk-${SDK_CRT_REV}/crt" install DESTDIR=/opt/ps5-payload-sdk LLVM_CONFIG=/usr/bin/llvm-config-18 \
 && rm -rf /tmp/sdk.zip /tmp/sdk-crt.tar.gz "/tmp/sdk-${SDK_CRT_REV}"

ENV LLVM_CONFIG=/usr/bin/llvm-config-18 \
    PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk

WORKDIR /work

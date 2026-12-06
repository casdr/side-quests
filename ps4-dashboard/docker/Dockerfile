# OpenOrbis PS4 toolchain with clang 18, for ./build.sh. amd64 only:
# PkgTool.Core and create-fself are x86-64 Linux binaries.
FROM ubuntu:24.04

ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && \
    apt-get install -y --no-install-recommends \
      ca-certificates curl make clang-18 lld-18 libicu74 && \
    ln -s /usr/bin/clang-18 /usr/local/bin/clang && \
    ln -s /usr/bin/ld.lld-18 /usr/local/bin/ld.lld && \
    rm -rf /var/lib/apt/lists/*

# PkgTool.Core's .NET runtime wants OpenSSL 1.1, which 24.04 no longer has:
# take it from 20.04.
RUN curl -sSL -o /tmp/libssl.deb \
      http://archive.ubuntu.com/ubuntu/pool/main/o/openssl/libssl1.1_1.1.1f-1ubuntu2.24_amd64.deb && \
    dpkg -i /tmp/libssl.deb && rm /tmp/libssl.deb

ARG OO_VERSION=v0.5.4
ARG OO_SHA256=3c7cd5bb593ca74fa1c13fd59f3938dc0fc07985167f7275063019e63abe4526
ENV OO_PS4_TOOLCHAIN=/opt/OpenOrbis/PS4Toolchain
RUN curl -sSL -o /tmp/tc.tar.gz \
      https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/releases/download/$OO_VERSION/toolchain-llvm-18.tar.gz && \
    echo "$OO_SHA256  /tmp/tc.tar.gz" | sha256sum -c - && \
    tar xzf /tmp/tc.tar.gz -C /opt && \
    rm -rf /tmp/tc.tar.gz $OO_PS4_TOOLCHAIN/extra $OO_PS4_TOOLCHAIN/src && \
    chmod +x $OO_PS4_TOOLCHAIN/bin/linux/*
ENV PATH=$OO_PS4_TOOLCHAIN/bin/linux:$PATH
# PkgTool.Core is .NET; it needs a writable home for its cache.
ENV DOTNET_CLI_HOME=/tmp HOME=/tmp
# Its .NET runtime predates Ubuntu's ICU; it needs no locale data anyway.
ENV DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1

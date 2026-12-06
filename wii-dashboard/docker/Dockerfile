# devkitPPC (libogc, powerpc-eabi-gcc, elf2dol) plus nightly Rust with
# rust-src for -Z build-std, and clang for ogc-sys' bindgen.
FROM devkitpro/devkitppc:latest

RUN apt-get update \
 && apt-get install -y --no-install-recommends clang libclang-dev curl ca-certificates \
 && rm -rf /var/lib/apt/lists/*

ENV RUSTUP_HOME=/opt/rustup \
    CARGO_HOME=/opt/cargo \
    PATH=/opt/cargo/bin:/opt/devkitpro/devkitPPC/bin:/opt/devkitpro/tools/bin:$PATH

RUN curl -sSf https://sh.rustup.rs | sh -s -- -y --profile minimal \
        --default-toolchain nightly --component rust-src \
 && chmod -R a+w /opt/cargo /opt/rustup

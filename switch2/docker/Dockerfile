# Switch 2 (kaiHEN) build image for the port.
# Base: ounce-devkit (devkitA64 + libounce + OunceVK + libkaihen), built from
# github.com/ouncebrew/ounce-devkit with `docker build -t ounce-devkit .`.
# Adds the port's pinned LLVM (22.1.8: the PPU lift relies on clang's musttail) at /opt/llvm,
# plus cmake / ninja / python for the engine build.
#   docker build -t inf2-switch2 switch2/docker
ARG DEVKIT_IMAGE=ounce-devkit:latest
FROM ${DEVKIT_IMAGE}

RUN apt-get update && \
    apt-get install -y --no-install-recommends wget ca-certificates xz-utils zstd \
        cmake ninja-build python3 python3-pip git file && \
    rm -rf /var/lib/apt/lists/*

ARG LLVM_TOP=LLVM-22.1.8-Linux-X64
RUN wget -q -O /tmp/llvm.tar.xz \
        https://github.com/llvm/llvm-project/releases/download/llvmorg-22.1.8/${LLVM_TOP}.tar.xz && \
    echo "df0e1ecf16caf3489a272a5eea4eec9b0d82878f6477fa309504f918a0006384  /tmp/llvm.tar.xz" | sha256sum -c - && \
    tar -xJf /tmp/llvm.tar.xz -C /opt --wildcards "${LLVM_TOP}/bin/clang*" "${LLVM_TOP}/bin/lld" \
        "${LLVM_TOP}/bin/ld.lld" "${LLVM_TOP}/bin/llvm-ar" "${LLVM_TOP}/bin/llvm-ranlib" \
        "${LLVM_TOP}/bin/llvm-profdata" "${LLVM_TOP}/bin/llvm-objdump" "${LLVM_TOP}/bin/llvm-nm" \
        "${LLVM_TOP}/bin/llvm-symbolizer" "${LLVM_TOP}/lib/clang/*" && \
    mv /opt/${LLVM_TOP} /opt/llvm && rm /tmp/llvm.tar.xz && \
    (/opt/llvm/bin/ld.lld --version || true) && /opt/llvm/bin/clang --version | head -1

# The lifter's Python packages (engine/requirements.txt), in their own environment.
RUN apt-get update && apt-get install -y --no-install-recommends python3-venv && rm -rf /var/lib/apt/lists/* && \
    python3 -m venv /opt/venv && \
    /opt/venv/bin/pip install --no-cache-dir -q "pycryptodome>=3.19" "capstone>=5.0" "construct>=2.10" \
        "tabulate>=0.9" "tqdm>=4.65"

ENV DEVKITPRO=/opt/devkitpro \
    PORT_LLVM=/opt/llvm \
    PATH="/opt/devkitpro/devkitA64/bin:/opt/devkitpro/tools/bin:/opt/llvm/bin:${PATH}"

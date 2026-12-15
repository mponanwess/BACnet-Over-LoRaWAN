# Unit tests of the bridge library, with Unity, AddressSanitizer and UBSan.
# Base image passed by compose.yaml, pinned by digest.
ARG DEBIAN_BUILD

FROM ${DEBIAN_BUILD}
RUN apt-get update \
    && apt-get install -y --no-install-recommends build-essential cmake \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY CMakeLists.txt CMakeLists.txt
COPY lib/bridge lib/bridge
COPY tests/bridge tests/bridge
COPY third_party/unity third_party/unity
RUN cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug \
    && cmake --build build -j"$(nproc)"

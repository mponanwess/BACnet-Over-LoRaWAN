# lora-sim: plays lora-modem over MQTT, for development without a radio.
# Base images are passed by compose.yaml, pinned by digest.
ARG DEBIAN_BUILD
ARG DEBIAN_RUNTIME

FROM ${DEBIAN_BUILD} AS build
RUN apt-get update \
    && apt-get install -y --no-install-recommends \
        build-essential cmake pkg-config libmosquitto-dev libcjson-dev \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY lib/bridge lib/bridge
COPY dev/lora-sim dev/lora-sim
RUN cmake -S dev/lora-sim -B build -DCMAKE_BUILD_TYPE=Release \
    && cmake --build build -j"$(nproc)"

FROM ${DEBIAN_RUNTIME}
RUN apt-get update \
    && apt-get install -y --no-install-recommends libmosquitto1 libcjson1 \
    && rm -rf /var/lib/apt/lists/* \
    && useradd --system --no-create-home lorasim
COPY --from=build /src/build/lora-sim /usr/local/bin/
USER lorasim
ENTRYPOINT ["lora-sim"]

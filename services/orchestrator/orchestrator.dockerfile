# orchestrator: builds the LoRaWAN frames within the airtime budget.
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
COPY services/orchestrator services/orchestrator
RUN cmake -S services/orchestrator -B build -DCMAKE_BUILD_TYPE=Release \
    && cmake --build build -j"$(nproc)"

FROM ${DEBIAN_RUNTIME}
# /var/lib/bridge holds the state file: the volume mounted on it inherits
# its owner, the bridge user
RUN apt-get update \
    && apt-get install -y --no-install-recommends libmosquitto1 libcjson1 \
    && rm -rf /var/lib/apt/lists/* \
    && useradd --system --no-create-home bridge \
    && mkdir -p /var/lib/bridge && chown bridge /var/lib/bridge
COPY --from=build /src/build/orchestrator /usr/local/bin/
USER bridge
ENTRYPOINT ["orchestrator"]

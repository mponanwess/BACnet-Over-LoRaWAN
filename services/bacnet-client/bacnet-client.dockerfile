# bacnet-client: reads a BACnet controller and publishes its values on MQTT.
# Base images are passed by compose.yaml, pinned by digest.
ARG DEBIAN_BUILD
ARG DEBIAN_RUNTIME

FROM ${DEBIAN_BUILD} AS build
RUN apt-get update \
    && apt-get install -y --no-install-recommends \
        build-essential cmake pkg-config libmosquitto-dev libcjson-dev \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY third_party/bacnet-stack third_party/bacnet-stack
COPY services/bacnet-client services/bacnet-client
RUN cmake -S services/bacnet-client -B build -DCMAKE_BUILD_TYPE=Release \
    && cmake --build build -j"$(nproc)"

FROM ${DEBIAN_RUNTIME}
RUN apt-get update \
    && apt-get install -y --no-install-recommends libmosquitto1 libcjson1 \
    && rm -rf /var/lib/apt/lists/* \
    && useradd --system --no-create-home bridge
COPY --from=build /src/build/bacnet-client /usr/local/bin/
USER bridge
ENTRYPOINT ["bacnet-client"]

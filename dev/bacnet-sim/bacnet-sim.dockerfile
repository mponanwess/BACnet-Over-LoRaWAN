# Simulated BACnet controller for development, built from the pinned bacnet-stack.
# Base images are passed by compose.yaml, pinned by digest.
ARG DEBIAN_BUILD
ARG DEBIAN_RUNTIME

FROM ${DEBIAN_BUILD} AS build
RUN apt-get update \
    && apt-get install -y --no-install-recommends build-essential cmake \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY third_party/bacnet-stack bacnet-stack
# Only BACnet/IP is needed: build the server and the command-line tools.
# Routing must be off: with a single datalink, bacnet-stack 1.8.0 calls an
# undeclared function when routing is on, which gcc 14 treats as an error.
RUN cmake -S bacnet-stack -B build -DCMAKE_BUILD_TYPE=Release \
        -DBACDL_BIP6=OFF -DBACDL_ZIGBEE=OFF -DBAC_ROUTING=OFF \
    && cmake --build build -j"$(nproc)" \
        --target server readprop writeprop epics whois \
                 create-object delete-object

FROM ${DEBIAN_RUNTIME}
COPY --from=build /src/build/bacserv /src/build/bacrp /src/build/bacwp \
                  /src/build/bacepics /src/build/bacwi \
                  /src/build/bacco /src/build/bacdo /usr/local/bin/
# The server stores its File objects in 'files', relative to its working
# directory: bacnet-stack refuses absolute paths. The directory belongs to
# the bacnet user, so the volume mounted on it inherits that ownership.
RUN useradd --system --no-create-home bacnet \
    && mkdir -p /var/lib/bacnet-sim/files \
    && chown -R bacnet /var/lib/bacnet-sim
WORKDIR /var/lib/bacnet-sim
USER bacnet
ENTRYPOINT ["bacserv"]

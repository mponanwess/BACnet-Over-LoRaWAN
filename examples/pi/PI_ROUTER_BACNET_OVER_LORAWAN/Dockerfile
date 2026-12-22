# Routeur BACnet/IP <-> BACnet Over LoRaWAN : compilé dans une première
# image, puis une image qui ne contient que le programme
FROM debian:trixie@sha256:3cda3ca472ce45507a5109c6a3907093e24d9ae67d55954c9a07a45665dafba2 AS build
RUN apt-get update \
    && apt-get install -y --no-install-recommends gcc libc6-dev \
        libmosquitto-dev libcjson-dev \
    && rm -rf /var/lib/apt/lists/*
# Construit depuis la racine du dépôt (compose.yaml) : l'exemple, puis la
# partie routeur de la librairie
COPY examples/pi/PI_ROUTER_BACNET_OVER_LORAWAN/BACnetOverLoRaWAN /src
COPY lib/hub.c lib/hub.h lib/blll.h lib/trame.c lib/schc.c lib/schc.h /src/
WORKDIR /src
RUN gcc -Os -ffunction-sections -fdata-sections -Wl,--gc-sections -I. \
        -DBACDL_NONE -DMAX_APDU=1476 -DBACNET_PROTOCOL_REVISION=22 \
        -DPRINT_ENABLED=1 -DDEBUG_ENABLED=1 -DBBMD_ENABLED=0 -DNDEBUG \
        -o routeur $(find . -name '*.c') -lmosquitto -lcjson

FROM debian:trixie-slim@sha256:8aa5a7bf5a1955bddbe7d74fcdd0b91ab30e74362a8b73af672b0481b35b44a0
RUN apt-get update \
    && apt-get install -y --no-install-recommends libmosquitto1 libcjson1 \
        ca-certificates \
    && rm -rf /var/lib/apt/lists/* \
    && useradd --system --no-create-home routeur
COPY --from=build /src/routeur /usr/local/bin/
USER routeur
ENTRYPOINT ["routeur"]

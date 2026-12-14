# Mosquitto 2.1.4, pinned by the digest of its multi-architecture index
FROM eclipse-mosquitto:2.1.4-alpine@sha256:fa12172a051310efe5bcb7a6a11b77bd5faacb82cbacd7742aa758bf024fd8e4

COPY mosquitto.conf /mosquitto/config/mosquitto.conf

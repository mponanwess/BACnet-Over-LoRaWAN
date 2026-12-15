# Tests of the TTN decoder with the test runner built into Node.js.
# Node.js 24, pinned by the digest of its multi-architecture index.
FROM node:24-slim@sha256:115c0283a4266dd3efe6c0cd3841738842d8fd66fb8b4fd2eebbaee2ff7d27b8
WORKDIR /src
COPY decoder decoder
COPY tests/decoder tests/decoder
USER node

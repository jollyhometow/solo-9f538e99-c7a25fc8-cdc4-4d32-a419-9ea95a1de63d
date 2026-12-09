# Dockerfile for the membrane contact calculation service.
#
# Multi-stage: build a fully static C++ binary (no runtime shared-library
# dependencies) with g++ + make, then run it from an empty scratch image.
# The solver process RSS is ~5 MiB, comfortably inside the 24 MiB budget;
# docker-compose also sets a 24m cgroup limit as the industrial-PC reserve.

FROM debian:bookworm-slim AS build

ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update \
    && apt-get install -y --no-install-recommends g++ make ca-certificates \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /src
# Copy the whole source tree (see .dockerignore).
COPY . .

# Build the static service and CLI.
RUN make static

# ---------------------------------------------------------------------------
FROM scratch AS runtime

# Static executable + bundled trial dataset/sample request.
COPY --from=build /src/build/membrane-service.static /membrane-service
COPY --from=build /data                     /data

ENV MEMBRANE_DATA_DIR=/data \
    MEMBRANE_PORT=8080

EXPOSE 8080 8000

# The service binary implements a one-shot health probe.
HEALTHCHECK --interval=5s --timeout=3s --start-period=2s --retries=20 \
    ["/membrane-service", "--healthcheck", "http://127.0.0.1:8080/healthz"]

ENTRYPOINT ["/membrane-service"]

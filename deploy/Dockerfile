ARG BASE_IMAGE=debian:12-slim@sha256:e67eeead736ff7bbe258ef088bff683635c561b1fcfefad0806c1df4ab49ce0e
FROM ${BASE_IMAGE} AS builder
RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential cmake git ca-certificates libssl-dev python3 \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY . .
ARG PR7_WITH_STEAM=OFF
ARG SOURCE_REVISION=unknown
RUN cmake -S . -B /build -DCMAKE_BUILD_TYPE=Release -DPR7=ON \
    -DPR7_WITH_STEAM=${PR7_WITH_STEAM} \
    -DSTEAM_SDK_ROOT=/src/third_party/steamworks/sdk \
    && cmake --build /build -j2 \
    && ctest --test-dir /build --output-on-failure \
    && cmake --install /build --prefix /package \
    && dpkg-query -W > /package/build-packages.txt \
    && printf '%s\n' "${SOURCE_REVISION}" > /package/source-revision.txt

FROM ${BASE_IMAGE} AS runtime
RUN apt-get update && apt-get install -y --no-install-recommends \
    libssl3 libstdc++6 ca-certificates \
    && rm -rf /var/lib/apt/lists/* \
    && useradd --create-home --uid 10001 game \
    && mkdir -p /app /home/game/.steam/sdk64
COPY --from=builder /package/ /app/
ARG SOURCE_REVISION=unknown
LABEL org.opencontainers.image.revision=${SOURCE_REVISION}
WORKDIR /app
ENV HOME=/home/game LD_LIBRARY_PATH=/app
USER 10001:10001
EXPOSE 54000/udp 27016/udp
STOPSIGNAL SIGTERM
ENTRYPOINT ["/app/pr7_server"]
CMD ["ip"]

# Multi-stage C++20 build for AtlasStore
FROM ubuntu:24.04 AS builder

RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential \
    cmake \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /src
COPY CMakeLists.txt ./
COPY include ./include
COPY src ./src
COPY tests ./tests

RUN cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
    && cmake --build build -j \
    && ctest --test-dir build --output-on-failure

FROM ubuntu:24.04 AS runtime

RUN apt-get update && apt-get install -y --no-install-recommends \
    libstdc++6 \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /app
COPY --from=builder /src/build/atlas_node /usr/local/bin/atlas_node
COPY --from=builder /src/build/atlas_router /usr/local/bin/atlas_router
COPY --from=builder /src/build/atlas_cli /usr/local/bin/atlas_cli
COPY --from=builder /src/build/atlas_bench /usr/local/bin/atlas_bench

EXPOSE 7000 7001 7002 7003
CMD ["atlas_node", "--host", "0.0.0.0", "--port", "7001", "--data", "/var/lib/atlas"]

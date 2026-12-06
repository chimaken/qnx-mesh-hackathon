# Test image for qnx-mesh-bridge with post-quantum support
#
# Builds liboqs (ML-KEM-768) from source, then compiles and runs the bridge
# test suites. Used to verify the PQ code path that cannot be exercised on a
# stock Linux box.
#
# Build:  docker build -f Dockerfile.pq -t qnx-bridge-pq .
# Run:    docker run --rm qnx-bridge-pq

FROM debian:bookworm-slim

RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential \
        libssl-dev \
        cmake \
        git \
        ca-certificates \
        ninja-build \
    && rm -rf /var/lib/apt/lists/*

# Build and install liboqs.
# OQS_MINIMAL_BUILD limits compilation to ML-KEM-768 only, which cuts the build
# from ~20 minutes to ~2 minutes. The bridge uses no other PQ algorithm.
RUN git clone --depth 1 https://github.com/open-quantum-safe/liboqs.git /tmp/liboqs \
    && cmake -S /tmp/liboqs -B /tmp/liboqs/build -GNinja \
        -DCMAKE_BUILD_TYPE=Release \
        -DOQS_BUILD_ONLY_LIB=ON \
        -DBUILD_SHARED_LIBS=ON \
        -DOQS_MINIMAL_BUILD="KEM_ml_kem_768" \
    && cmake --build /tmp/liboqs/build --parallel \
    && cmake --install /tmp/liboqs/build \
    && ldconfig \
    && rm -rf /tmp/liboqs

WORKDIR /work
COPY . /work

CMD ["bash", "-lc", "make clean && make PQ=1 && make PQ=1 test"]

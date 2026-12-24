FROM scratch AS sdk-amd64
ADD --checksum=sha256:1ef1d493f43a992d7d3540dbc1974f50df8d17359850f12393e96d1ad4cefc1e https://github.com/google/filament/releases/download/v1.81.1/filament-v1.81.1-linux.tgz /filament-linux.tgz

FROM scratch AS sdk-arm64
ADD --checksum=sha256:f0dcfb894d41a0f35e5ca8f7c3b06c8106260755a3cfcfd7011d04c1698f9c52 https://github.com/google/filament/releases/download/v1.81.1/filament-v1.81.1-arm-linux.tgz /filament-linux.tgz

FROM sdk-${TARGETARCH:-amd64} AS sdk
ADD --checksum=sha256:4e8e3906617c145924f2214d4c76146272ef7d28c4e66bf84cc303f6a2cf4296 https://raw.githubusercontent.com/google/filament/v1.81.1/third_party/cgltf/cgltf.h /cgltf.h
ADD --checksum=sha256:a015af17b3cac987df35fb0896f4bd92497a5937e515db817203baac034ca424 https://raw.githubusercontent.com/google/filament/v1.81.1/libs/bluevk/include/bluevk/BlueVK.h /BlueVK.h
ADD --checksum=sha256:380f4b7ebb3e47fde71fca879e2dc95b898ef00ade342571b5635474e57bc12d https://raw.githubusercontent.com/ufbx/ufbx/v0.21.1/ufbx.h /ufbx.h
ADD --checksum=sha256:9e80e434d8648282b6b8e239e951bbb3bb1eeef7da0bcd758917eebe658546ff https://raw.githubusercontent.com/ufbx/ufbx/v0.21.1/ufbx.c /ufbx.c
ADD --checksum=sha256:0dd48ebadf52273c736256325c8f078c03c8bb4facee22a4122de0ad3f615391 https://raw.githubusercontent.com/ufbx/ufbx/v0.21.1/LICENSE /ufbx-LICENSE
ADD --checksum=sha256:24590c2e0e7e7210e7bda2e2c9d60f2fac72952f62b06c43fe1f8d4de4fdc29e https://raw.githubusercontent.com/syoyo/tinyexr/v1.0.9/tinyexr.h /tinyexr.h
ADD --checksum=sha256:b2ca6fd02458e1db269ef3b74b8ffa0f253b7bf449e3a2b4db67863621eda6d8 https://github.com/lighttransport/tinyusdz/archive/refs/tags/v0.9.1.tar.gz /tinyusdz.tar.gz

FROM debian:trixie-slim@sha256:8aa5a7bf5a1955bddbe7d74fcdd0b91ab30e74362a8b73af672b0481b35b44a0 AS build-dependencies
RUN apt-get update && apt-get install -y --no-install-recommends \
    clang lld libc++-dev libc++abi-dev cmake ninja-build gcc binutils \
    libcli11-dev nlohmann-json3-dev libdeflate-dev libwebp-dev \
    libvulkan-dev libx11-dev python3 ca-certificates \
    && rm -rf /var/lib/apt/lists/*
COPY --from=sdk /filament-linux.tgz /tmp/filament-linux.tgz
COPY --from=sdk /cgltf.h /opt/cgltf/
COPY --from=sdk /ufbx.h /ufbx.c /opt/ufbx/
COPY --from=sdk /ufbx-LICENSE /opt/ufbx/LICENSE
COPY --from=sdk /tinyexr.h /opt/tinyexr/
COPY --from=sdk /tinyusdz.tar.gz /tmp/tinyusdz.tar.gz
RUN tar -xzf /tmp/filament-linux.tgz -C /opt && rm /tmp/filament-linux.tgz \
    && mkdir -p /opt/tinyusdz \
    && tar -xzf /tmp/tinyusdz.tar.gz --strip-components=1 -C /opt/tinyusdz \
       LightUSD-0.9.1/CMakeLists.txt LightUSD-0.9.1/LICENSE LightUSD-0.9.1/cmake LightUSD-0.9.1/src \
    && rm /tmp/tinyusdz.tar.gz
COPY --from=sdk /BlueVK.h /opt/filament/include/bluevk/

FROM build-dependencies AS build
ARG FRAME3D_THIN_CLI=OFF
WORKDIR /src
COPY . .
RUN cmake -S . -B /build -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
    -DFRAME3D_BUILD_BENCHMARKS=OFF \
    -DFRAME3D_LTO=ON \
    -DFRAME3D_THIN_CLI=${FRAME3D_THIN_CLI} \
    -DFRAME3D_FILAMENT_ROOT=/opt/filament -DFRAME3D_CGLTF_DIR=/opt/cgltf \
    -DFRAME3D_UFBX_DIR=/opt/ufbx -DFRAME3D_TINYEXR_DIR=/opt/tinyexr \
    -DFRAME3D_TINYUSDZ_DIR=/opt/tinyusdz \
    && cmake --build /build && cmake --install /build --prefix /install --strip

FROM build AS runtime-files
RUN sh tools/copy-runtime-libraries.sh /runtime /install/bin/frame3d \
    && mkdir -p /runtime/tmp /runtime/usr/local \
    && chmod 1777 /runtime/tmp \
    && cp -r /install/bin /install/share /runtime/usr/local/

FROM build-dependencies AS swiftshader-driver
COPY tools/fetch-swiftshader.py /tmp/fetch-swiftshader.py
COPY tools/copy-runtime-libraries.sh /tmp/frame3d-copy-libraries
COPY --from=runtime-files /runtime/ /runtime-existing/
RUN python3 /tmp/fetch-swiftshader.py /swiftshader/usr/local/lib/swiftshader /usr/local/lib/swiftshader \
    && sh /tmp/frame3d-copy-libraries /swiftshader /swiftshader/usr/local/lib/swiftshader/libvk_swiftshader.so \
    && cd /swiftshader && find . -type f | while IFS= read -r f; do \
        if [ -f "/runtime-existing/${f#./}" ]; then rm -f "$f"; fi; \
    done

# Minimal GPU Vulkan runtime image (uses host Vulkan GPU driver).
FROM scratch AS runtime
COPY --from=runtime-files /runtime/ /
ENV XDG_CACHE_HOME=/tmp/frame3d-cache
USER 65532:65532
ENTRYPOINT ["/usr/local/bin/frame3d"]

# Ultra-lean optional CPU image using Google SwiftShader Subzero (x86_64).
FROM runtime AS cpu-swiftshader
COPY --from=swiftshader-driver /swiftshader/ /
ENV VK_DRIVER_FILES=/usr/local/lib/swiftshader/vk_swiftshader_icd.json

# Optional high-throughput CPU image using Mesa llvmpipe + pre-warmed shader cache (amd64 & arm64).
FROM debian:trixie-slim@sha256:8aa5a7bf5a1955bddbe7d74fcdd0b91ab30e74362a8b73af672b0481b35b44a0 AS mesa
RUN apt-get update && apt-get install -y --no-install-recommends mesa-vulkan-drivers binutils \
    && rm -rf /var/lib/apt/lists/*
COPY tools/copy-runtime-libraries.sh /tmp/frame3d-copy-libraries
COPY --from=runtime-files /runtime/ /runtime-existing/
RUN driver=$(ls /usr/lib/*/libvulkan_lvp.so | head -n 1) \
    && arch_dir=$(basename "$(dirname "$driver")") \
    && icd=$(ls /usr/share/vulkan/icd.d/lvp_icd*.json | head -n 1) \
    && sh /tmp/frame3d-copy-libraries /driver "$driver" \
    && cp -L --parents "$driver" /driver \
    && mkdir -p /driver/usr/share/vulkan/icd.d \
    && cp -L "$icd" /driver/usr/share/vulkan/icd.d/lvp_icd.json \
    && mkdir -p /driver/usr/local/lib/frame3d-preload \
    && cp -L "/lib/${arch_dir}/libgcc_s.so.1" /driver/usr/local/lib/frame3d-preload/libgcc_s.so.1 \
    && cd /driver && find . -type f | while IFS= read -r f; do \
        if [ -f "/runtime-existing/${f#./}" ]; then rm -f "$f"; fi; \
    done

FROM mesa AS test
RUN apt-get update && apt-get install -y --no-install-recommends cmake python3-pil nodejs \
    && rm -rf /var/lib/apt/lists/*
COPY --from=runtime-files /runtime/lib/ /usr/lib/
COPY --from=mesa /driver/usr/share/vulkan/icd.d/lvp_icd.json /usr/share/vulkan/icd.d/lvp_icd.json
COPY --from=mesa /driver/usr/local/lib/frame3d-preload/libgcc_s.so.1 /usr/local/lib/frame3d-preload/libgcc_s.so.1
ENV VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json LP_NUM_THREADS=4 \
    LD_PRELOAD=/usr/local/lib/frame3d-preload/libgcc_s.so.1 \
    MESA_DISK_CACHE_SINGLE_FILE=true
COPY --from=build /build/ /build/
COPY tests/ /src/tests/
COPY bindings/ /src/bindings/
COPY tools/warm-shader-cache.py /src/tools/
RUN --network=none python3 /src/tools/warm-shader-cache.py /build/frame3d /mesa-cache \
    && chmod -R a+rwX /mesa-cache
ENV MESA_SHADER_CACHE_DIR=/mesa-cache
RUN --network=none ctest --test-dir /build --output-on-failure \
    && node --test /src/bindings/node/test.mjs

# Default self-contained CPU image using Mesa llvmpipe (Vulkan 1.4, full PBR/transmission support, pre-warmed shader cache).
FROM runtime AS cpu
COPY --from=mesa /driver/ /
COPY --from=test --chown=65532:65532 /mesa-cache/ /usr/local/share/frame3d/mesa-cache/
ENV VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json LP_NUM_THREADS=4 \
    MESA_DISK_CACHE_SINGLE_FILE=true \
    MESA_SHADER_CACHE_DIR=/usr/local/share/frame3d/mesa-cache \
    LD_PRELOAD=/usr/local/lib/frame3d-preload/libgcc_s.so.1

# Stateless high-throughput HTTP render/convert/inspect microservice (native C++ warm Vulkan server, llvmpipe CPU default).
FROM cpu AS server
ENV FRAME3D_PORT=8080
EXPOSE 8080
ENTRYPOINT ["/usr/local/bin/frame3d", "serve"]

# Ultra-lean stateless HTTP render/convert/inspect microservice (Google SwiftShader Subzero CPU, x86_64).
FROM cpu-swiftshader AS server-swiftshader
ENV FRAME3D_PORT=8080
EXPOSE 8080
ENTRYPOINT ["/usr/local/bin/frame3d", "serve"]

FROM cpu AS default

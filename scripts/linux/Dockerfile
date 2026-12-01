# A Linux build and test image for planar-impulsor: LLVM 23 (clang, libc++ with its std module, clang-format,
# clang-tidy) from apt.llvm.org, CMake from Kitware's release archive, Ninja, Doxygen and Graphviz.
#
# Use it through scripts/linux/run.sh, which mounts the checkout; see scripts/linux/README.md.
FROM debian:trixie-slim

ARG LLVM_MAJOR=23
ARG CMAKE_VERSION=4.5.1

RUN apt-get update \
 && apt-get install -y --no-install-recommends ca-certificates curl gnupg make ninja-build doxygen graphviz git \
      python3 procps util-linux \
 && rm -rf /var/lib/apt/lists/*

RUN curl -fsSL https://apt.llvm.org/llvm-snapshot.gpg.key | gpg --dearmor -o /usr/share/keyrings/llvm.gpg \
 && echo "deb [signed-by=/usr/share/keyrings/llvm.gpg] https://apt.llvm.org/trixie/ llvm-toolchain-trixie-${LLVM_MAJOR} main" \
      > /etc/apt/sources.list.d/llvm.list \
 && apt-get update \
 && apt-get install -y --no-install-recommends clang-${LLVM_MAJOR} lld-${LLVM_MAJOR} libc++-${LLVM_MAJOR}-dev \
      libc++abi-${LLVM_MAJOR}-dev libunwind-${LLVM_MAJOR}-dev clang-format-${LLVM_MAJOR} clang-tidy-${LLVM_MAJOR} \
      libclang-rt-${LLVM_MAJOR}-dev \
 && rm -rf /var/lib/apt/lists/*

RUN arch="$(uname -m)" \
 && curl -fsSL "https://github.com/Kitware/CMake/releases/download/v${CMAKE_VERSION}/cmake-${CMAKE_VERSION}-linux-${arch}.tar.gz" \
      -o /tmp/cmake.tar.gz \
 && curl -fsSL "https://github.com/Kitware/CMake/releases/download/v${CMAKE_VERSION}/cmake-${CMAKE_VERSION}-SHA-256.txt" \
      -o /tmp/cmake.sha256 \
 && (cd /tmp && grep " cmake-${CMAKE_VERSION}-linux-${arch}.tar.gz\$" cmake.sha256 | sed "s| cmake-.*| cmake.tar.gz|" | sha256sum -c -) \
 && tar -xzf /tmp/cmake.tar.gz -C /opt \
 && ln -s "/opt/cmake-${CMAKE_VERSION}-linux-${arch}/bin/cmake" /usr/local/bin/cmake \
 && ln -s "/opt/cmake-${CMAKE_VERSION}-linux-${arch}/bin/ctest" /usr/local/bin/ctest \
 && rm /tmp/cmake.tar.gz /tmp/cmake.sha256

# The toolchain file finds LLVM through LLVM_ROOT (cmake/llvm-root.cmake).
ENV LLVM_ROOT=/usr/lib/llvm-${LLVM_MAJOR}
ENV PATH=/usr/lib/llvm-${LLVM_MAJOR}/bin:$PATH

# Tests run as an ordinary user, as on a developer's machine: the process table then holds root's processes too.
RUN useradd --create-home --uid 1000 builder

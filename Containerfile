# Environment for building and testing the program, for podman, docker and buildah.
# The CI works in the stage "builder", scripts/run-tests-podman.sh in the stage "test".

# Tools and libraries
FROM docker.io/library/archlinux:latest AS builder
RUN pacman -Syu --noconfirm --needed \
        base-devel ccache clang cmake extra-cmake-modules gcovr git \
        kcmutils kconfig kcoreaddons kguiaddons ki18n knotifications krunner kwallet kwidgetsaddons kwindowsystem \
        kirigami pcsclite qqc2-desktop-style qt6-base qt6-declarative zxing-cpp \
    && rm -rf /var/cache/pacman/pkg/*
ENV PATH="/usr/lib/ccache/bin:$PATH" CCACHE_MAXSIZE=2G
WORKDIR /workspace

# The program and its tests
FROM builder AS test
COPY . .
RUN --mount=type=cache,target=/root/.cache/ccache \
    cmake --preset clang-release && cmake --build build-clang-release -j"$(nproc)"
CMD ["ctest", "--test-dir", "build-clang-release", "--output-on-failure", "-j4"]

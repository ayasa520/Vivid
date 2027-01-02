#!/bin/sh

set -eu

SCRIPT_DIR="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
ROOT_DIR="$(CDPATH= cd -- "${SCRIPT_DIR}/../../consumer/layer-shell" && pwd)"
. "${SCRIPT_DIR}/build_env.sh"

BUILD_JOBS="${VIVID_BUILD_JOBS:-$(nproc)}"

. "${SCRIPT_DIR}/../consumer_deps.sh"

case "${VIVID_BUILD_ARCH}" in
    x86_64)
        PORTABLE_C_FLAGS='-O2 -DNDEBUG -march=x86-64 -mtune=generic'
        ;;
    aarch64)
        PORTABLE_C_FLAGS='-O2 -DNDEBUG -march=armv8-a -mtune=generic'
        ;;
esac

mkdir -p "${VIVID_LAYER_SHELL_RELEASE_DEPS_DIR}" "${VIVID_LAYER_SHELL_DIST_DIR}"

vivid_prepare_wayland_protocols "${VIVID_LAYER_SHELL_RELEASE_DEPS_DIR}" \
    "${VIVID_LAYER_SHELL_RELEASE_PREFIX}"

vivid_prepare_json_c "${VIVID_LAYER_SHELL_RELEASE_DEPS_DIR}" \
    "${VIVID_LAYER_SHELL_RELEASE_PREFIX}" "${BUILD_JOBS}"

# json-c is linked statically because it is not guaranteed to be installed on
# every compositor host. Graphics, Wayland, and libc stay dynamically linked to
# their stable system ABIs so the executable uses the host's driver stack.
RELEASE_PKG_CONFIG_PATH="${VIVID_LAYER_SHELL_RELEASE_PREFIX}/lib64/pkgconfig:${VIVID_LAYER_SHELL_RELEASE_PREFIX}/lib/pkgconfig:${VIVID_LAYER_SHELL_RELEASE_PREFIX}/share/pkgconfig"
if [ -n "${PKG_CONFIG_PATH:-}" ]; then
    RELEASE_PKG_CONFIG_PATH="${RELEASE_PKG_CONFIG_PATH}:${PKG_CONFIG_PATH}"
fi

echo "==> Building layer-shell release ${VIVID_LAYER_SHELL_PACKAGE_VERSION} for ${VIVID_BUILD_ARCH}"
PKG_CONFIG_PATH="${RELEASE_PKG_CONFIG_PATH}" \
PYTHON="${PYTHON:-python3}" \
cmake \
    -S "${ROOT_DIR}" \
    -B "${VIVID_LAYER_SHELL_RELEASE_BUILD_DIR}" \
    -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_C_FLAGS_RELEASE="${PORTABLE_C_FLAGS}" \
    -DVIVID_LAYER_SHELL_VERSION="${VIVID_LAYER_SHELL_PACKAGE_VERSION}"
PKG_CONFIG_PATH="${RELEASE_PKG_CONFIG_PATH}" \
PYTHON="${PYTHON:-python3}" \
cmake --build "${VIVID_LAYER_SHELL_RELEASE_BUILD_DIR}" \
    --parallel "${BUILD_JOBS}"

install -Dm755 \
    "${VIVID_LAYER_SHELL_RELEASE_BUILD_DIR}/vivid-layer-shell-consumer" \
    "${VIVID_LAYER_SHELL_RELEASE_ARTIFACT}"
strip --strip-unneeded "${VIVID_LAYER_SHELL_RELEASE_ARTIFACT}"

echo "==> Layer-shell release written: ${VIVID_LAYER_SHELL_RELEASE_ARTIFACT}"

#!/usr/bin/env bash
set -euo pipefail

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "${script_dir}/../../consumer/x11" && pwd)"
. "${script_dir}/../build_arch.sh"
build_root="${VIVID_X11_BUILD_ROOT:-${root}/.build}"
build_dir="${VIVID_X11_BUILD_DIR:-${build_root}/build}"
version="${VIVID_X11_PACKAGE_VERSION:-${VIVID_CONSUMER_PACKAGE_VERSION:-1.0.0}}"
arch="$(vivid_normalize_build_arch "${VIVID_BUILD_ARCH:-$(uname -m)}")"
jobs="${VIVID_BUILD_JOBS:-$(nproc)}"
case "${version}" in
    ""|*[!a-zA-Z0-9._+~-]*) echo "Invalid X11 consumer package version" >&2; exit 1 ;;
esac

build_x11() {
    cmake -S "${root}" -B "${build_dir}" -G Ninja \
        -DCMAKE_BUILD_TYPE="${CMAKE_BUILD_TYPE:-Release}" \
        -DVIVID_X11_VERSION="${version}" -DBUILD_TESTING=OFF "$@"
    cmake --build "${build_dir}" --parallel "${jobs}"
}

action="${1:-help}"
shift || true
case "${action}" in
    build)
        build_x11 "$@"
        ;;
    test)
        build_x11 -DBUILD_TESTING=ON
        ctest --test-dir "${build_dir}" --output-on-failure --no-tests=error "$@"
        ;;
    run)
        build_x11 >&2
        exec "${build_dir}/vivid-x11-consumer" "$@"
        ;;
    release)
        . "${script_dir}/../consumer_deps.sh"
        release="${build_root}/release-${arch}"
        build_dir="${release}/build"
        prefix="${release}/prefix"
        artifact="${build_root}/dist/vivid-x11-consumer-${version}-${arch}"
        vivid_prepare_json_c "${release}/deps" "${prefix}" "${jobs}"
        export PKG_CONFIG_PATH="${prefix}/lib64/pkgconfig:${prefix}/lib/pkgconfig${PKG_CONFIG_PATH:+:${PKG_CONFIG_PATH}}"
        case "${arch}" in
            x86_64) flags='-march=x86-64 -mtune=generic' ;;
            aarch64) flags='-march=armv8-a' ;;
        esac
        build_x11 -DCMAKE_BUILD_TYPE=Release \
            -DCMAKE_C_FLAGS_RELEASE="-O2 -DNDEBUG ${flags}"
        install -Dm755 "${build_dir}/vivid-x11-consumer" "${artifact}"
        strip --strip-unneeded "${artifact}"
        echo "X11 release written to ${artifact}"
        ;;
    *)
        echo "Usage: tools/vivid.sh x11 {build|test|release|run|clean}"
        echo "  run [--layer auto|below|above] [--list-outputs]"
        exit 2
        ;;
esac

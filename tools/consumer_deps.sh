#!/bin/sh

# Shared by the release jobs. Ship scanner-generated bindings for the same
# protocol versions on both build hosts. Runtime opt-in still requires the
# compositor to advertise the relevant interfaces and format feedback.

vivid_download_verified() (
    url="$1"
    expected_sha256="$2"
    archive="$3"
    download="${archive}.download"

    if [ -f "${archive}" ]; then
        actual_sha256="$(sha256sum "${archive}" | awk '{print $1}')"
        if [ "${actual_sha256}" != "${expected_sha256}" ]; then
            echo "Checksum mismatch for ${archive}." >&2
            exit 1
        fi
        exit 0
    fi

    curl \
        --fail \
        --location \
        --retry 3 \
        --output "${download}" \
        "${url}"

    actual_sha256="$(sha256sum "${download}" | awk '{print $1}')"
    if [ "${actual_sha256}" != "${expected_sha256}" ]; then
        echo "Checksum mismatch for ${url}." >&2
        echo "Expected ${expected_sha256}, got ${actual_sha256}." >&2
        exit 1
    fi
    mv "${download}" "${archive}"
)

vivid_extract_once() (
    archive="$1"
    source_dir="$2"
    stamp="${source_dir}/.vivid-extracted"

    if [ -f "${stamp}" ]; then
        exit 0
    fi

    mkdir -p "${source_dir}"
    tar -xf "${archive}" -C "${source_dir}" --strip-components=1
    touch "${stamp}"
)

vivid_prepare_wayland_protocols() (
    deps="$1"
    prefix="$2"
    mkdir -p "${deps}"
    WAYLAND_PROTOCOLS_VERSION=1.45
    WAYLAND_PROTOCOLS_SHA256=4d2b2a9e3e099d017dc8107bf1c334d27bb87d9e4aff19a0c8d856d17cd41ef0
    WAYLAND_PROTOCOLS_ARCHIVE="${deps}/wayland-protocols-${WAYLAND_PROTOCOLS_VERSION}.tar.xz"
    WAYLAND_PROTOCOLS_SOURCE="${deps}/wayland-protocols-${WAYLAND_PROTOCOLS_VERSION}"
    WAYLAND_PROTOCOLS_BUILD="${deps}/wayland-protocols-${WAYLAND_PROTOCOLS_VERSION}-build"

    echo "==> Preparing wayland-protocols ${WAYLAND_PROTOCOLS_VERSION}"
    vivid_download_verified \
        "https://gitlab.freedesktop.org/wayland/wayland-protocols/-/releases/${WAYLAND_PROTOCOLS_VERSION}/downloads/wayland-protocols-${WAYLAND_PROTOCOLS_VERSION}.tar.xz" \
        "${WAYLAND_PROTOCOLS_SHA256}" \
        "${WAYLAND_PROTOCOLS_ARCHIVE}"
    vivid_extract_once "${WAYLAND_PROTOCOLS_ARCHIVE}" "${WAYLAND_PROTOCOLS_SOURCE}"

    if [ -f "${WAYLAND_PROTOCOLS_BUILD}/build.ninja" ]; then
        set -- --reconfigure
    else
        set --
    fi
    meson setup "$@" --prefix="${prefix}" --buildtype=release -Dtests=false \
        "${WAYLAND_PROTOCOLS_BUILD}" "${WAYLAND_PROTOCOLS_SOURCE}"
    meson install -C "${WAYLAND_PROTOCOLS_BUILD}"
)

vivid_prepare_json_c() (
    deps="$1"
    prefix="$2"
    jobs="$3"
    mkdir -p "${deps}"
    JSON_C_VERSION=0.19
    JSON_C_SHA256=37ad0249902e301bd9052bf712e511fcc6acff4ecaad4b5900aad9ce564e26de
    JSON_C_ARCHIVE="${deps}/json-c-${JSON_C_VERSION}.tar.gz"
    JSON_C_SOURCE="${deps}/json-c-${JSON_C_VERSION}"
    JSON_C_BUILD="${deps}/json-c-build"

    echo "==> Preparing static json-c ${JSON_C_VERSION}"
    vivid_download_verified \
        "https://s3.amazonaws.com/json-c_releases/releases/json-c-${JSON_C_VERSION}.tar.gz" \
        "${JSON_C_SHA256}" \
        "${JSON_C_ARCHIVE}"
    vivid_extract_once "${JSON_C_ARCHIVE}" "${JSON_C_SOURCE}"

    cmake \
        -S "${JSON_C_SOURCE}" \
        -B "${JSON_C_BUILD}" \
        -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_INSTALL_PREFIX="${prefix}" \
        -DBUILD_SHARED_LIBS=OFF \
        -DBUILD_TESTING=OFF \
        -DDISABLE_EXTRA_LIBS=ON
    cmake --build "${JSON_C_BUILD}" --parallel "${jobs}"
    cmake --install "${JSON_C_BUILD}"
)

#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/../../../producer" && pwd)"
. "${SCRIPT_DIR}/../build_env.sh"

arch="${VIVID_BUILD_ARCH}"
build="$(realpath -m "${VIVID_APPIMAGE_BUILD_DIR}")"
tools="${build}/tools"
if [[ "${arch}" != "$(vivid_normalize_build_arch "$(uname -m)")" ]]; then
    echo "Build the AppImage on a native ${arch} host." >&2
    exit 1
fi
mkdir -p "${tools}"

fetch_file() {
    local destination="${tools}/$1" url="$2" digest="$3"
    if ! echo "${digest}  ${destination}" | sha256sum --check --status 2>/dev/null; then
        curl --fail --location --retry 3 --output "${destination}.download" "${url}"
        echo "${digest}  ${destination}.download" | sha256sum --check
        mv "${destination}.download" "${destination}"
    fi
}

# Pin the AnyLinux launcher, the tool containing uruntime, and the filesystem
# writer. A cached build never needs to resolve a moving release URL.
case "${arch}" in
    x86_64)
        sharun_sha=40c133583e34996f9cfeabccea1760550d2c2520b5465f4e366a3659433f8c97
        appimagetool_sha=c16d35847f144db8172075f6d123c94c2fc295ac505537bb0b14e31a04299ac4
        dwarfs_sha=197ca64cd0e6d3a84b76991bdf237d24aaeaee148821a27743b39e10e7c57c1a
        ;;
    aarch64)
        sharun_sha=8d964ac6c8a61b1205558ee47e50d2c5814919fbd26ec8c0bab36e04e53fe2e3
        appimagetool_sha=3080da746f048d9cb314ff611e80ec36abef8371a9b096bfa727bf8c4c295dd9
        dwarfs_sha=97245a3504891b6e54a2f91fea76885d446098e6dd084b32a094425d024a1234
        ;;
esac
fetch_file "anylinux-${arch}.tar" \
    "https://github.com/pkgforge-dev/Anylinux-sharun/releases/download/3.12.1/sharun+helper-libs-${arch}.tar" "${sharun_sha}"
fetch_file appimagetool \
    "https://github.com/pkgforge-dev/appimagetool/releases/download/0.7.2/appimagetool-full-${arch}-linux" "${appimagetool_sha}"
fetch_file mkdwarfs \
    "https://github.com/mhx/dwarfs/releases/download/v0.15.10/dwarfs-universal-0.15.10-Linux-${arch}" "${dwarfs_sha}"
chmod +x "${tools}/appimagetool" "${tools}/mkdwarfs"

# Arch Linux ARM packages the CUDA library without the nvcodec plugin. Build
# the missing module from the same upstream release as the packaged libraries.
# Disabling optional features keeps NVMM and the build host's GPU out of the
# decision to include the NVDEC factories.
nvcodec=/usr/lib/gstreamer-1.0/libgstnvcodec.so
if [[ ! -f "${nvcodec}" ]]; then
    version="$(pkg-config --modversion gstreamer-plugins-bad-1.0)"
    source="gst-plugins-bad-${version}"
    url="https://gstreamer.freedesktop.org/src/gst-plugins-bad/${source}.tar.xz"
    checksum="${tools}/${source}.sha256sum"
    if [[ ! -s "${checksum}" ]]; then
        curl -fsSL --retry 3 "${url}.sha256sum" -o "${checksum}.download"
        mv "${checksum}.download" "${checksum}"
    fi
    fetch_file "${source}.tar.xz" "${url}" "$(awk 'NR == 1 {print $1}' "${checksum}")"
    tar -xf "${tools}/${source}.tar.xz" -C "${build}"
    gst_build="${build}/${source}-build"
    meson setup "${gst_build}" "${build}/${source}" --wrap-mode=nodownload \
        --buildtype=release --auto-features=disabled -Dnvcodec=enabled
    ninja -C "${gst_build}" -j "${VIVID_BUILD_JOBS:-4}" sys/nvcodec/libgstnvcodec.so
    # Drop Meson's build-tree RUNPATH before collecting dependencies with ldd.
    nvcodec="${gst_build}/libgstnvcodec.so"
    patchelf --remove-rpath --output "${nvcodec}" "${gst_build}/sys/nvcodec/libgstnvcodec.so"
fi

# Share the release targets and pinned CEF archive with Flatpak, keeping all
# native build trees and the installation prefix local to the AppImage.
sh "${SCRIPT_DIR}/../fetch_cef.sh"
export VIVID_FLATPAK_CEF_ROOT="${build}/cef-${VIVID_CEF_ARCHIVE_SHA1}"
if [[ ! -f "${VIVID_FLATPAK_CEF_ROOT}/.extracted" ]]; then
    mkdir -p "${VIVID_FLATPAK_CEF_ROOT}"
    tar -xjf "${VIVID_CEF_ARCHIVE}" -C "${VIVID_FLATPAK_CEF_ROOT}" --strip-components=1
    touch "${VIVID_FLATPAK_CEF_ROOT}/.extracted"
fi

export VIVID_FLATPAK_RENDERER_BUILD_ROOT="${build}/native"
export VIVID_INSTALL_PREFIX="${build}/stage"
export VIVID_CMAKE_BUILD_TYPE=Release
export VIVID_RENDERER_BUILD_JOBS="${VIVID_BUILD_JOBS:-4}"
export VIVID_PRODUCER_BUILD_JOBS="${VIVID_RENDERER_BUILD_JOBS}"
export VIVID_FLATPAK_APP_VERSION="${VIVID_APPIMAGE_VERSION:-1.0.0}"
export VIVID_FLATPAK_RELEASE_DATE="${VIVID_APPIMAGE_RELEASE_DATE:-$(date -u +%F)}"
export CMAKE_TOOLCHAIN_FILE="${ROOT_DIR}/packaging/appimage/toolchain.cmake"
sh "${SCRIPT_DIR}/../install_renderers.sh"
sh "${SCRIPT_DIR}/../install_webui.sh"
sh "${SCRIPT_DIR}/../install_producer_app.sh"
python3 "${SCRIPT_DIR}/bundle.py" "${build}" "${arch}" "${VIVID_PRODUCER_APP_ID}" "${nvcodec}"

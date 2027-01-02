#!/bin/sh

set -eu

SCRIPT_DIR="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
ROOT_DIR="$(CDPATH= cd -- "${SCRIPT_DIR}/../../producer" && pwd)"
. "${SCRIPT_DIR}/build_env.sh"

install -Dm644 "${VIVID_WEBUI_SOURCE_DIR}/index.html" "${VIVID_INSTALL_WEBUI_DIR}/index.html"
install -Dm644 "${VIVID_WEBUI_SOURCE_DIR}/styles.css" "${VIVID_INSTALL_WEBUI_DIR}/styles.css"
install -Dm644 "${VIVID_WEBUI_SOURCE_DIR}/main.js" "${VIVID_INSTALL_WEBUI_DIR}/main.js"
install -Dm644 "${VIVID_WEBUI_SOURCE_DIR}/vivid-controls.mjs" "${VIVID_INSTALL_WEBUI_DIR}/vivid-controls.mjs"
install -Dm644 "${VIVID_WEBUI_SOURCE_DIR}/upscale.mjs" "${VIVID_INSTALL_WEBUI_DIR}/upscale.mjs"
install -Dm644 "${VIVID_WEBUI_SOURCE_DIR}/wallpaper-library.mjs" "${VIVID_INSTALL_WEBUI_DIR}/wallpaper-library.mjs"
install -Dm644 "${VIVID_WEBUI_SOURCE_DIR}/smart-playlists.mjs" "${VIVID_INSTALL_WEBUI_DIR}/smart-playlists.mjs"
install -Dm644 "${VIVID_WEBUI_SOURCE_DIR}/playlist-library.mjs" "${VIVID_INSTALL_WEBUI_DIR}/playlist-library.mjs"
install -Dm644 "${VIVID_WEBUI_SOURCE_DIR}/wallpaper-report.mjs" "${VIVID_INSTALL_WEBUI_DIR}/wallpaper-report.mjs"
install -Dm644 "${VIVID_WEBUI_SOURCE_DIR}/workshop.mjs" "${VIVID_INSTALL_WEBUI_DIR}/workshop.mjs"
install -Dm644 "${VIVID_WEBUI_SOURCE_DIR}/workshop-filters.mjs" "${VIVID_INSTALL_WEBUI_DIR}/workshop-filters.mjs"
install -Dm644 "${VIVID_WEBUI_SOURCE_DIR}/vivid_workshop.py" "${VIVID_INSTALL_WEBUI_DIR}/vivid_workshop.py"
install -Dm644 "${VIVID_WEBUI_SOURCE_DIR}/vivid_playlist.py" "${VIVID_INSTALL_WEBUI_DIR}/vivid_playlist.py"
printf '%s\n' "${VIVID_FLATPAK_APP_VERSION}" > "${VIVID_INSTALL_WEBUI_DIR}/version.txt"
install -Dm644 "${VIVID_WEBUI_SOURCE_DIR}/vivid_protocol_codec.py" "${VIVID_INSTALL_WEBUI_DIR}/vivid_protocol_codec.py"
install -Dm644 "${VIVID_WEBUI_SOURCE_DIR}/vivid_protocol_config_keys.py" "${VIVID_INSTALL_WEBUI_DIR}/vivid_protocol_config_keys.py"
install -Dm644 "${VIVID_WEBUI_SOURCE_DIR}/vivid_protocol_constants.py" "${VIVID_INSTALL_WEBUI_DIR}/vivid_protocol_constants.py"
install -Dm644 "${VIVID_WEBUI_SOURCE_DIR}/vivid_protocol_json_fields.py" "${VIVID_INSTALL_WEBUI_DIR}/vivid_protocol_json_fields.py"
install -Dm644 "${VIVID_WEBUI_SOURCE_DIR}/vivid_protocol_meta.py" "${VIVID_INSTALL_WEBUI_DIR}/vivid_protocol_meta.py"
install -Dm755 "${VIVID_WEBUI_SOURCE_DIR}/vivid_webui_server.py" "${VIVID_INSTALL_WEBUI_DIR}/vivid_webui_server.py"

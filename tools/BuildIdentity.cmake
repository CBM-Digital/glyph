# Refresh even when only a branch ref, packed ref or detached HEAD moved.
file(READ "${BINARY}/configured-features.json" GLYPH_FEATURES)
string(JSON GLYPH_VERSION GET "${GLYPH_FEATURES}" version)
set(revision unknown)
if(GIT AND EXISTS "${ROOT}/.git")
  execute_process(COMMAND "${GIT}" -C "${ROOT}" rev-parse HEAD
    OUTPUT_VARIABLE revision OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
endif()
string(JSON GLYPH_FEATURES SET "${GLYPH_FEATURES}" revision "\"${revision}\"")
configure_file("${ROOT}/platform/web/capabilities.json.in" "${BINARY}/glyph-features.json" @ONLY)
if(KIND STREQUAL "desktop")
  configure_file("${ROOT}/src/app/BuildInfo.h.in" "${BINARY}/generated/BuildInfo.h" @ONLY)
endif()

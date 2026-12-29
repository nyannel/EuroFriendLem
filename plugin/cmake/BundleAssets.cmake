# Stage runtime assets inside EuroFriendLem.vst3/Contents/Resources/assets.
#
# Small files (unit bank, CMU dictionary, factory presets) are refreshed on
# every link. Source WAV takes are copied once per build tree when
# BUNDLE_TAKES=ON so the bundle is self-contained; set BUNDLE_TAKES=OFF to
# keep the dev build small and let the plug-in use EUROFRIEND_ASSETS.
if(NOT DEFINED ASSETS_DIR OR NOT DEFINED ASSET_SRC)
    message(FATAL_ERROR "BundleAssets.cmake needs ASSETS_DIR and ASSET_SRC")
endif()

file(MAKE_DIRECTORY "${ASSETS_DIR}/presets")

if(EXISTS "${ASSET_SRC}/units_phascogale.vxb")
    file(COPY_FILE "${ASSET_SRC}/units_phascogale.vxb" "${ASSETS_DIR}/units_phascogale.vxb")
else()
    message(WARNING "BundleAssets: missing ${ASSET_SRC}/units_phascogale.vxb")
endif()

if(EXISTS "${DICT_SRC}")
    file(COPY_FILE "${DICT_SRC}" "${ASSETS_DIR}/cmudict.dict")
else()
    message(WARNING "BundleAssets: missing ${DICT_SRC}")
endif()

if(EXISTS "${PRESET_SRC}")
    file(COPY "${PRESET_SRC}/" DESTINATION "${ASSETS_DIR}/presets")
endif()

# Lem corpus attribution and voicebank terms must travel with the assets.
foreach(_doc LICENSE README.md)
    if(EXISTS "${ASSET_SRC}/${_doc}")
        file(COPY_FILE "${ASSET_SRC}/${_doc}" "${ASSETS_DIR}/${_doc}")
    else()
        message(WARNING "BundleAssets: missing ${ASSET_SRC}/${_doc}")
    endif()
endforeach()

if(BUNDLE_TAKES AND EXISTS "${ASSET_SRC}/phascogale_wavs")
    if(NOT EXISTS "${ASSETS_DIR}/phascogale_wavs/wavs.stamp")
        message(STATUS "Bundling source WAV takes into ${ASSETS_DIR}/phascogale_wavs (one-time copy)...")
        file(COPY "${ASSET_SRC}/phascogale_wavs/" DESTINATION "${ASSETS_DIR}/phascogale_wavs")
        file(WRITE "${ASSETS_DIR}/phascogale_wavs/wavs.stamp" "bundled\n")
    endif()
endif()

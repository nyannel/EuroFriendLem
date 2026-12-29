# Resolve the Lem runtime assets (units_phascogale.vxb + phascogale_wavs/).
#
# Resolution order:
#   1. -DEUROFRIEND_ASSETS_DIR=<dir> (must contain the bank and the WAV folder)
#   2. $VOXCORE_ASSETS/lem (same check)
#   3. A cached download of the release archive: SHA-256 verified, extracted to
#      ~/.cache/eurofriend/lem (or EUROFRIEND_ASSETS_CACHE_DIR).
#
# The archive URL defaults to the GitHub release of this repository. Mirror it
# or test a local archive with -DEUROFRIEND_ASSETS_URL=file:///path/to.zip
# (the pinned SHA-256 still applies unless EUROFRIEND_ASSETS_SHA256 is given).
#
# Required archive layout (files at the archive root):
#   units_phascogale.vxb
#   phascogale_wavs/*.wav
#   LICENSE
#   README.md

set(EUROFRIEND_RELEASE_REPOSITORY "nyannel/EuroFriendLem" CACHE STRING
    "GitHub owner/repo used for the default Lem assets release URL")
set(EUROFRIEND_ASSETS_VERSION "1.0.0" CACHE STRING
    "Release version used for the default Lem assets URL")

set(_EUROFRIEND_DEFAULT_ASSETS_SHA256 "4aae3270b58433f4652c1bf2bdd9ca51c7d2aa3e54ee321350806af7ae37ee7b")

function(_eurofriend_lem_assets_valid dir out_ok)
    set(_ok FALSE)
    if(EXISTS "${dir}/units_phascogale.vxb" AND IS_DIRECTORY "${dir}/phascogale_wavs")
        file(GLOB _probe "${dir}/phascogale_wavs/*.wav" LIMIT 1)
        if(_probe)
            set(_ok TRUE)
        endif()
    endif()
    set(${out_ok} ${_ok} PARENT_SCOPE)
endfunction()

function(eurofriend_resolve_lem_assets out_var)
    set(_explicit "${EUROFRIEND_ASSETS_DIR}")
    set(_candidate "")
    if(_explicit)
        set(_candidate "${_explicit}")
    elseif(DEFINED ENV{VOXCORE_ASSETS} AND NOT "$ENV{VOXCORE_ASSETS}" STREQUAL "")
        set(_candidate "$ENV{VOXCORE_ASSETS}/lem")
    endif()

    if(_candidate)
        _eurofriend_lem_assets_valid("${_candidate}" _ok)
        if(_ok)
            message(STATUS "Lem assets: using local folder ${_candidate}")
            set(${out_var} "${_candidate}" PARENT_SCOPE)
            return()
        endif()
        if(_explicit)
            message(FATAL_ERROR
                "EUROFRIEND_ASSETS_DIR=${_explicit} does not contain units_phascogale.vxb and phascogale_wavs/*.wav")
        endif()
        message(STATUS "Lem assets: $VOXCORE_ASSETS/lem is incomplete, falling back to download")
    endif()

    set(_url "${EUROFRIEND_ASSETS_URL}")
    if(NOT _url)
        set(_url "https://github.com/${EUROFRIEND_RELEASE_REPOSITORY}/releases/download/v${EUROFRIEND_ASSETS_VERSION}/lem-phascogale-assets-${EUROFRIEND_ASSETS_VERSION}.zip")
    endif()
    set(_sha "${EUROFRIEND_ASSETS_SHA256}")
    if(NOT _sha)
        set(_sha "${_EUROFRIEND_DEFAULT_ASSETS_SHA256}")
    endif()
    if(NOT _sha OR _sha STREQUAL "0000000000000000000000000000000000000000000000000000000000000000")
        message(FATAL_ERROR
            "Lem assets: no pinned SHA-256 for ${_url}. Set EUROFRIEND_ASSETS_SHA256 to the archive's SHA-256.")
    endif()

    set(_cache "${EUROFRIEND_ASSETS_CACHE_DIR}")
    if(NOT _cache)
        if(DEFINED ENV{XDG_CACHE_HOME} AND NOT "$ENV{XDG_CACHE_HOME}" STREQUAL "")
            set(_cache "$ENV{XDG_CACHE_HOME}/eurofriend/lem")
        elseif(DEFINED ENV{HOME} AND NOT "$ENV{HOME}" STREQUAL "")
            set(_cache "$ENV{HOME}/.cache/eurofriend/lem")
        else()
            set(_cache "${CMAKE_BINARY_DIR}/_deps/lem")
        endif()
    endif()

    set(_stamp "${_cache}/.lem-assets-sha256")
    _eurofriend_lem_assets_valid("${_cache}" _ok)
    if(_ok AND EXISTS "${_stamp}")
        file(READ "${_stamp}" _have)
        string(STRIP "${_have}" _have)
        if(_have STREQUAL _sha)
            message(STATUS "Lem assets: cache ${_cache} is up to date")
            set(${out_var} "${_cache}" PARENT_SCOPE)
            return()
        endif()
    endif()

    get_filename_component(_fname "${_url}" NAME)
    if(NOT _fname MATCHES "\\.zip$")
        set(_fname "lem-assets.zip")
    endif()
    set(_archive "${CMAKE_BINARY_DIR}/_deps/lem-assets-download/${_fname}")
    set(_need_download TRUE)
    if(EXISTS "${_archive}")
        file(SHA256 "${_archive}" _existing)
        if(_existing STREQUAL _sha)
            set(_need_download FALSE)
        endif()
    endif()
    if(_need_download)
        message(STATUS "Lem assets: downloading ${_url}")
        file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/_deps/lem-assets-download")
        file(DOWNLOAD "${_url}" "${_archive}" SHOW_PROGRESS TLS_VERIFY ON STATUS _dl_status)
        list(GET _dl_status 0 _dl_code)
        list(GET _dl_status 1 _dl_msg)
        if(NOT _dl_code EQUAL 0)
            file(REMOVE "${_archive}")
            message(FATAL_ERROR "Lem assets: download failed (${_dl_msg}): ${_url}")
        endif()
    else()
        message(STATUS "Lem assets: reusing downloaded ${_archive}")
    endif()

    file(SHA256 "${_archive}" _got)
    if(NOT _got STREQUAL _sha)
        file(REMOVE "${_archive}")
        message(FATAL_ERROR
            "Lem assets: SHA-256 mismatch for ${_url}\n  expected ${_sha}\n  got      ${_got}")
    endif()

    set(_tmp "${_cache}.extracting")
    file(REMOVE_RECURSE "${_tmp}")
    file(MAKE_DIRECTORY "${_tmp}")
    file(ARCHIVE_EXTRACT INPUT "${_archive}" DESTINATION "${_tmp}")
    _eurofriend_lem_assets_valid("${_tmp}" _ok)
    if(NOT _ok)
        file(REMOVE_RECURSE "${_tmp}")
        message(FATAL_ERROR
            "Lem assets: archive ${_url} does not contain units_phascogale.vxb and phascogale_wavs/*.wav at its root")
    endif()
    file(REMOVE_RECURSE "${_cache}")
    file(RENAME "${_tmp}" "${_cache}")
    file(WRITE "${_stamp}" "${_sha}\n")
    message(STATUS "Lem assets: extracted to ${_cache}")
    set(${out_var} "${_cache}" PARENT_SCOPE)
endfunction()

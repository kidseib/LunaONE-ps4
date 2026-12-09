function(lunaone_test name)
    add_executable(${name} "${name}_test.cpp")
    target_link_libraries(${name} PRIVATE LunaONE::Core)
    if(MSVC)
        target_compile_options(${name} PRIVATE /UNDEBUG)
    else()
        target_compile_options(${name} PRIVATE -UNDEBUG)
    endif()
    add_test(NAME ${name} COMMAND ${name})
endfunction()

lunaone_test(amazon_device_sign_in)
lunaone_test(amazon_market)
lunaone_test(device_code_pacing)
lunaone_test(catalog_artwork)
lunaone_test(decoder_fallback)
lunaone_test(h264_preset_coverage)
lunaone_test(luna_recent_catalog)
lunaone_test(menu_and_metrics)
lunaone_test(playback_interface)
lunaone_test(playback_startup)
lunaone_test(playback_stage)
lunaone_test(platform_clock)
lunaone_test(recent_games)
lunaone_test(search_match)
lunaone_test(luna_sdp)
lunaone_test(virtual_keyboard)
lunaone_test(library_scene)
lunaone_test(preferences_storage)
lunaone_test(log_mirror)
lunaone_test(runtime_journal)
lunaone_test(ui_text)

target_link_libraries(amazon_device_sign_in PRIVATE jansson)
target_link_libraries(amazon_market PRIVATE jansson)
target_link_libraries(luna_recent_catalog PRIVATE jansson)
target_link_libraries(recent_games PRIVATE jansson)

if(TARGET lunaone_peer)
    lunaone_test(peer_packet_headers)
    target_link_libraries(peer_packet_headers PRIVATE lunaone_peer)
endif()

# The package ships a reduced CA bundle. This checks the artifact the trimming
# script produced: every certificate parses, the set is the expected one and
# the recorded checksum still matches. Skipped on hosts without bash/openssl.
add_test(NAME tls_config_check
    COMMAND "${CMAKE_COMMAND}"
            -DCONFIG=${CMAKE_CURRENT_SOURCE_DIR}/../third_party/streaming/lunacore_dtls_config.h
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tls_config_test.cmake")

# The console docs name journal events; a renamed event must not leave a stale
# name behind in a checklist that costs a console session to run.
add_test(NAME doc_events_check
    COMMAND "${CMAKE_COMMAND}"
            -DROOT=${CMAKE_CURRENT_SOURCE_DIR}/..
            -P "${CMAKE_CURRENT_SOURCE_DIR}/doc_events_test.cmake")

if(UNIX)
    add_test(NAME ca_bundle_check
        COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/../app/ps4/fetch-ca-bundle.sh"
                --check "${CMAKE_CURRENT_SOURCE_DIR}/data/ps4-cacert.pem")
endif()

if(TARGET lunaone)
    add_test(NAME cli_smoke
        COMMAND "${CMAKE_COMMAND}" -DCLI=$<TARGET_FILE:lunaone>
                -DPLAYER=${LUNACORE_BUILD_MACOS_PLAYER}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cli_smoke.cmake")
endif()

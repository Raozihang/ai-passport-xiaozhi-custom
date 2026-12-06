cmake_minimum_required(VERSION 3.18)
project(passport_play_checks LANGUAGES C)
set(CMAKE_C_STANDARD 11)
get_filename_component(REPO "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(SERVICES "${REPO}/components/core/services")
option(PASSPORT_UBSAN "Check undefined behavior in native game and persistence tests" ON)
enable_testing()
function(play_test name)
    add_executable(test_${name} test_${name}.c ${ARGN})
    target_include_directories(test_${name} PRIVATE "${SERVICES}/include" "${REPO}/components/core/ports/include")
    target_link_libraries(test_${name} PRIVATE m)
    if(PASSPORT_UBSAN AND CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(test_${name} PRIVATE -fsanitize=undefined -fno-sanitize-recover=all)
        target_link_options(test_${name} PRIVATE -fsanitize=undefined -fno-sanitize-recover=all)
    endif()
    # These are assertion-based behavioral checks, including release builds.
    target_compile_options(test_${name} PRIVATE -UNDEBUG)
    add_test(NAME ${name} COMMAND test_${name})
endfunction()
play_test(answer_picker "${SERVICES}/src/answer_picker.c")
play_test(answer_session "${SERVICES}/src/answer_session.c" "${SERVICES}/src/answer_audio_meter.c")
play_test(pet_wish "${SERVICES}/src/pet_wish.c" "${SERVICES}/src/answer_audio_meter.c")
play_test(bobo "${SERVICES}/src/bobo.c" "${SERVICES}/src/bobo_content.c")
play_test(bobo_save "${SERVICES}/src/bobo.c" "${SERVICES}/src/bobo_content.c" "${SERVICES}/src/bobo_save.c")
play_test(clicker_reports "${SERVICES}/src/clicker_reports.c")
play_test(clicker_pointer "${SERVICES}/src/clicker_reports.c")
play_test(clicker_touch "${SERVICES}/src/clicker_reports.c")
play_test(clicker_gate "${SERVICES}/src/clicker_gate.c" "${SERVICES}/src/clicker_reports.c")
play_test(dodge "${SERVICES}/src/dodge.c")
play_test(games "${SERVICES}/src/snake.c" "${SERVICES}/src/game2048.c")
play_test(minigames "${SERVICES}/src/minigames.c")
play_test(tools "${SERVICES}/src/tools.c")
play_test(play_runtime "${SERVICES}/src/play_runtime.c")
play_test(media_list "${SERVICES}/src/media_list.c")
play_test(vocab_wire "${SERVICES}/src/vocab_wire.c")
play_test(vocab_cache "${SERVICES}/src/vocab_cache.c" "${SERVICES}/src/vocab_wire.c")
# WiFi advertisement portal: device-independent half of wifi_ads.c (store,
# interval parsing, SSID numbering, DNS replies, portal HTML, form decode).
add_executable(test_wifi_ads test_wifi_ads.c
    "${REPO}/components/platform/platform_esp32/src/wifi_ads.c")
target_include_directories(test_wifi_ads PRIVATE
    "${REPO}/components/platform/platform_esp32/include")
target_compile_definitions(test_wifi_ads PRIVATE WIFI_ADS_HOST_TEST=1)
target_compile_options(test_wifi_ads PRIVATE -UNDEBUG)
add_test(NAME wifi_ads COMMAND test_wifi_ads)

# Recording store: RAM-backed backend exercises the same bounded, serialized
# append/hand-off logic the SPIFFS glue uses on the device.
add_executable(test_recording_store test_recording_store.c
    "${REPO}/components/platform/platform_esp32/src/recording_store.c")
target_include_directories(test_recording_store PRIVATE
    "${REPO}/components/platform/platform_esp32/include")
target_compile_options(test_recording_store PRIVATE -Wall -Wextra -Werror -UNDEBUG)
add_test(NAME recording_store COMMAND test_recording_store)

# The test also asserts the session caps declared in xz_vocab.h.
target_include_directories(test_vocab_wire PRIVATE "${REPO}/components/platform/xiaozhi/include")

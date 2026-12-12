cmake_minimum_required(VERSION 3.20)
project(BeitongSenseBridge LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(BeitongSenseBridge WIN32
    src/main.cpp
    src/tray_app.cpp
    src/bridge_session.cpp
    src/kunpeng_device.cpp
    src/hidhide.cpp
    src/usb_reconnect.cpp
    src/usbip_dualsense.cpp
    src/trigger_translation.cpp
    src/audio_protection.cpp
)

target_compile_definitions(BeitongSenseBridge PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    UNICODE
    _UNICODE
)

if (MSVC)
    target_compile_options(BeitongSenseBridge PRIVATE /O1 /Os /GL /EHs-c- /GR- /W4)
    target_link_options(BeitongSenseBridge PRIVATE /LTCG /OPT:REF /OPT:ICF /ENTRY:mainCRTStartup)
else()
    target_compile_options(BeitongSenseBridge PRIVATE
        -Os -fno-exceptions -fno-rtti -ffunction-sections -fdata-sections -Wall -Wextra)
    target_link_options(BeitongSenseBridge PRIVATE -Wl,--gc-sections -s -mwindows)
endif()

target_link_libraries(BeitongSenseBridge PRIVATE
    ws2_32
    setupapi
    cfgmgr32
    hid
    xinput1_4
    ole32
    oleaut32
    uuid
    shell32
    advapi32
    gdi32
    user32
)

enable_testing()
add_executable(test_core
    tests/test_core.cpp
    src/usbip_dualsense.cpp
    src/trigger_translation.cpp
)
target_compile_definitions(test_core PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(test_core PRIVATE ws2_32 setupapi cfgmgr32 advapi32)
add_test(NAME core_unit_tests COMMAND test_core)

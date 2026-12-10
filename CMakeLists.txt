cmake_minimum_required(VERSION 3.24)
project(CanonOldEosCamera LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
set(CMAKE_PDB_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})

add_compile_definitions(UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
add_compile_options(/W4 /permissive- /EHsc /utf-8 /Zi)
add_link_options(/DEBUG)

# Canon EOS PTP over WPD
add_library(eosptp STATIC
    src/ptp/WpdTransport.cpp
    src/ptp/EosCamera.cpp
    src/ptp/EosValues.cpp)
target_include_directories(eosptp PUBLIC src)
target_link_libraries(eosptp PUBLIC PortableDeviceGuids ole32 oleaut32)

# Low-level PTP test against the camera
add_executable(ptptest tools/ptptest/main.cpp)
target_link_libraries(ptptest PRIVATE eosptp)

# Stand-in for the tray app with made-up camera data, for working on the control panel without a camera
add_executable(panelsim tools/panelsim/main.cpp)
target_include_directories(panelsim PRIVATE src)
target_link_libraries(panelsim PRIVATE windowscodecs ole32 user32)

# Virtual-camera client test (opens the webcam like any app)
add_executable(vcamtest tools/vcamtest/main.cpp)
target_link_libraries(vcamtest PRIVATE mfplat mf mfreadwrite mfuuid mfsensorgroup strmiids ole32)

if(EXISTS ${CMAKE_SOURCE_DIR}/src/vcamsource/CMakeLists.txt)
    add_subdirectory(src/vcamsource)
endif()
if(EXISTS ${CMAKE_SOURCE_DIR}/src/app/CMakeLists.txt)
    add_subdirectory(src/app)
endif()

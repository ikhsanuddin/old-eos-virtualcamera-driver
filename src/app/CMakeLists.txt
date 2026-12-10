add_executable(CanonOldEosCamera WIN32
    main.cpp
    CameraService.cpp
    ControlPanel.cpp
    FramePipeline.cpp
    SharedProducer.cpp
    VirtualCamera.cpp)
target_link_libraries(CanonOldEosCamera PRIVATE eosptp mfplat mfsensorgroup mfuuid windowscodecs cfgmgr32 comctl32 gdiplus shell32 advapi32 user32 gdi32)
target_compile_options(CanonOldEosCamera PRIVATE /wd4458)

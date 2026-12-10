add_library(CanonOldEosCameraSource SHARED
    dllmain.cpp
    Activator.cpp
    MediaSource.cpp
    MediaStream.cpp
    FrameRenderer.cpp
    KsControls.cpp
    ExtendedControls.cpp
    PhotoStream.cpp
    SharedChannel.cpp
    CanonOldEosCameraSource.def)
target_link_libraries(CanonOldEosCameraSource PRIVATE mfplat mfuuid mf mfsensorgroup ole32 oleaut32 advapi32 gdi32 shell32 runtimeobject)
target_compile_options(CanonOldEosCameraSource PRIVATE /wd4458)

if(NOT WIN32)
    return()
endif()

add_library(frame3d_thumb SHARED
    frame3d_thumb.cpp
    frame3d_thumb.def)
target_compile_features(frame3d_thumb PRIVATE cxx_std_20)
target_compile_definitions(frame3d_thumb PRIVATE UNICODE _UNICODE FRAME3D_C_USE_DLL)
target_link_libraries(frame3d_thumb PRIVATE frame3d_c advapi32 ole32 shell32 shlwapi gdi32 propsys)
if(MSVC)
    target_link_libraries(frame3d_thumb PRIVATE delayimp)
    target_link_options(frame3d_thumb PRIVATE "/DELAYLOAD:frame3d.dll")
endif()
add_custom_command(TARGET frame3d_thumb POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/frame3d.propdesc"
        "$<TARGET_FILE_DIR:frame3d_thumb>/frame3d.propdesc")
install(TARGETS frame3d_thumb RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(FILES frame3d.propdesc DESTINATION "${CMAKE_INSTALL_BINDIR}")

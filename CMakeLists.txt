cmake_minimum_required(VERSION 3.24)
project(frame3d VERSION 2.0.0 LANGUAGES C CXX)

include(GNUInstallDirs)
include(CTest)
if(APPLE)
    enable_language(OBJCXX)
else()
    find_package(Vulkan REQUIRED)
endif()
find_package(CLI11 CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(Threads REQUIRED)

set(FRAME3D_FILAMENT_ROOT "" CACHE PATH "Root of the pinned Filament SDK")
set(FRAME3D_CGLTF_DIR "" CACHE PATH "Directory containing cgltf.h")
set(FRAME3D_UFBX_DIR "" CACHE PATH "Directory containing ufbx.h and ufbx.c")
set(FRAME3D_TINYEXR_DIR "" CACHE PATH "Directory containing tinyexr.h")
set(FRAME3D_TINYUSDZ_DIR "" CACHE PATH "Optional directory containing TinyUSDZ source for .usdz/.usd/.usda/.usdc support")

if(WIN32)
    set(frame3d_arch "x86_64")
    set(filament_libdir "${FRAME3D_FILAMENT_ROOT}/lib/${frame3d_arch}")
    if(EXISTS "${filament_libdir}/md/filament.lib")
        set(filament_libdir "${filament_libdir}/md")
    elseif(EXISTS "${filament_libdir}/mt/filament.lib")
        set(filament_libdir "${filament_libdir}/mt")
    endif()
    set(filament_lib_prefix "")
    set(filament_lib_suffix ".lib")
elseif(APPLE)
    set(filament_libdir "${FRAME3D_FILAMENT_ROOT}/lib/universal")
    if(NOT EXISTS "${filament_libdir}/libfilament.a")
        set(filament_libdir "${FRAME3D_FILAMENT_ROOT}/lib/${CMAKE_SYSTEM_PROCESSOR}")
    endif()
    set(filament_lib_prefix "lib")
    set(filament_lib_suffix ".a")
else()
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$")
        set(frame3d_arch "aarch64")
    else()
        set(frame3d_arch "x86_64")
    endif()
    set(filament_libdir "${FRAME3D_FILAMENT_ROOT}/lib/${frame3d_arch}")
    set(filament_lib_prefix "lib")
    set(filament_lib_suffix ".a")
endif()

if(NOT EXISTS "${filament_libdir}/${filament_lib_prefix}filament${filament_lib_suffix}"
   OR NOT EXISTS "${FRAME3D_CGLTF_DIR}/cgltf.h"
   OR NOT EXISTS "${FRAME3D_UFBX_DIR}/ufbx.h" OR NOT EXISTS "${FRAME3D_UFBX_DIR}/ufbx.c"
   OR NOT EXISTS "${FRAME3D_TINYEXR_DIR}/tinyexr.h")
    message(FATAL_ERROR "Set FRAME3D_FILAMENT_ROOT, FRAME3D_CGLTF_DIR, FRAME3D_UFBX_DIR, and FRAME3D_TINYEXR_DIR or build with the Dockerfile")
endif()

set(filament_core_libraries
    gltfio gltfio_core uberarchive uberzlib zstd filament filament-iblprefilter filabridge filaflat backend
    shaders geometry bluevk ktxreader image utils basis_transcoder
    dracodec meshoptimizer mikktspace stb perfetto abseil smol-v)
set(filament_core_resolved "")
foreach(lib IN LISTS filament_core_libraries)
    set(candidate "${filament_libdir}/${filament_lib_prefix}${lib}${filament_lib_suffix}")
    if(EXISTS "${candidate}")
        list(APPEND filament_core_resolved "${candidate}")
    endif()
endforeach()
set(filament_matc_resolved ${filament_core_resolved}
    "${filament_libdir}/${filament_lib_prefix}filamat${filament_lib_suffix}")
foreach(matc_only IN ITEMS bluegl webgpu_dawn)
    set(candidate "${filament_libdir}/${filament_lib_prefix}${matc_only}${filament_lib_suffix}")
    if(EXISTS "${candidate}")
        list(APPEND filament_matc_resolved "${candidate}")
    endif()
endforeach()

option(FRAME3D_THIN_CLI "Embed CLI in libframe3d and build frame3d as a tiny launcher" OFF)
option(FRAME3D_LTO "Enable link-time optimization (ThinLTO + ICF on Clang/lld, /GL + /LTCG on MSVC)" OFF)

set(frame3d_lto_compile_flags "")
set(frame3d_lto_link_flags "")
if(FRAME3D_LTO)
    if(MSVC)
        set(frame3d_lto_compile_flags /GL)
        set(frame3d_lto_link_flags /LTCG)
    elseif(APPLE)
        set(frame3d_lto_compile_flags -flto=thin)
        set(frame3d_lto_link_flags -flto=thin)
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        set(frame3d_lto_compile_flags -flto=thin)
        set(frame3d_lto_link_flags -fuse-ld=lld -flto=thin -Wl,--icf=safe)
    endif()
endif()

if(WIN32)
    set(frame3d_no_rtti_flag "/GR-")
    set(frame3d_size_opt_flag "/Os")
    set(frame3d_stdlib_flags "")
    set(frame3d_gc_compile_flags /Gy /Gw)
    set(frame3d_gc_link_flags "/OPT:REF" "/OPT:ICF")
    set(frame3d_platform_libs Vulkan::Vulkan Threads::Threads gdi32 opengl32 user32 shlwapi)
    find_library(DEFLATE_LIBRARY NAMES deflate deflatestatic libdeflate REQUIRED)
    find_library(WEBP_LIBRARY NAMES webp libwebp REQUIRED)
    find_library(SHARPYUV_LIBRARY NAMES sharpyuv libsharpyuv)
    if(SHARPYUV_LIBRARY)
        list(APPEND WEBP_LIBRARY "${SHARPYUV_LIBRARY}")
    endif()
    find_path(DEFLATE_INCLUDE_DIR NAMES libdeflate.h)
    find_path(WEBP_INCLUDE_DIR NAMES webp/encode.h)
elseif(APPLE)
    set(frame3d_no_rtti_flag "-fno-rtti")
    set(frame3d_size_opt_flag "-Oz")
    set(frame3d_stdlib_flags "")
    set(frame3d_gc_compile_flags -ffunction-sections -fdata-sections -fvisibility=hidden -fvisibility-inlines-hidden)
    set(frame3d_gc_link_flags -Wl,-dead_strip)
    set(frame3d_platform_libs Threads::Threads "-framework Cocoa" "-framework Metal" "-framework CoreVideo" "-framework QuartzCore" "-framework Foundation")
    find_library(DEFLATE_LIBRARY NAMES libdeflate.a deflate REQUIRED)
    find_library(WEBP_LIBRARY NAMES libwebp.a webp REQUIRED)
    find_library(SHARPYUV_LIBRARY NAMES libsharpyuv.a sharpyuv)
    if(SHARPYUV_LIBRARY)
        list(APPEND WEBP_LIBRARY "${SHARPYUV_LIBRARY}")
    endif()
    find_path(DEFLATE_INCLUDE_DIR NAMES libdeflate.h)
    find_path(WEBP_INCLUDE_DIR NAMES webp/encode.h)
else()
    set(frame3d_no_rtti_flag "-fno-rtti")
    set(frame3d_size_opt_flag "-Oz")
    set(frame3d_stdlib_flags "-stdlib=libc++")
    set(frame3d_gc_compile_flags -ffunction-sections -fdata-sections -fvisibility=hidden -fvisibility-inlines-hidden)
    set(frame3d_gc_link_flags -Wl,--gc-sections -Wl,--as-needed)
    find_library(DEFLATE_LIBRARY NAMES libdeflate.a deflate REQUIRED)
    find_library(WEBP_LIBRARY NAMES libwebp.a webp REQUIRED)
    find_library(SHARPYUV_LIBRARY NAMES libsharpyuv.a sharpyuv)
    if(SHARPYUV_LIBRARY)
        list(APPEND WEBP_LIBRARY "${SHARPYUV_LIBRARY}")
    endif()
    find_library(X11_LIBRARY NAMES X11 REQUIRED)
    set(frame3d_platform_libs Vulkan::Vulkan Threads::Threads "${CMAKE_DL_LIBS}")
    set(frame3d_matc_extra_libs "${X11_LIBRARY}")
endif()

if(UNIX AND NOT APPLE)
    list(JOIN filament_core_resolved "," filament_core_group)
    list(JOIN filament_matc_resolved "," filament_matc_group)
    set(filament_core_link "$<LINK_GROUP:RESCAN,${filament_core_group}>")
    set(filament_matc_link "$<LINK_GROUP:RESCAN,${filament_matc_group}>")
else()
    set(filament_core_link ${filament_core_resolved})
    set(filament_matc_link ${filament_matc_resolved})
endif()

add_executable(frame3d_matc tools/compile_materials.cpp)
set_source_files_properties(tools/compile_materials.cpp PROPERTIES COMPILE_OPTIONS "${frame3d_no_rtti_flag}")
target_include_directories(frame3d_matc SYSTEM PRIVATE "${FRAME3D_FILAMENT_ROOT}/include" ${DEFLATE_INCLUDE_DIR})
target_compile_features(frame3d_matc PRIVATE cxx_std_20)
if(frame3d_stdlib_flags)
    target_compile_options(frame3d_matc PRIVATE ${frame3d_stdlib_flags})
    target_link_options(frame3d_matc PRIVATE ${frame3d_stdlib_flags})
endif()
target_link_libraries(frame3d_matc PRIVATE ${filament_matc_link} "${DEFLATE_LIBRARY}" ${frame3d_platform_libs} ${frame3d_matc_extra_libs})

set(frame3d_gen_dir "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${frame3d_gen_dir}")
# Small, baked cloth poses travel with the core, including headless and C ABI builds.
set(cloth_header "")
foreach(pose drape folds)
    set(grid "${CMAKE_CURRENT_SOURCE_DIR}/src/cloth/${pose}.bin")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${grid}")
    file(READ "${grid}" data HEX)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," data "${data}")
    string(APPEND cloth_header "constexpr unsigned char ${pose}[] = {${data}};\n")
endforeach()
file(CONFIGURE OUTPUT "${frame3d_gen_dir}/cloth.hpp" CONTENT "@cloth_header@" @ONLY)

set(frame3d_materials_hpp "${frame3d_gen_dir}/materials.hpp")
set(frame3d_materials_cpp "${frame3d_gen_dir}/materials.cpp")
add_custom_command(
    OUTPUT "${frame3d_materials_hpp}" "${frame3d_materials_cpp}"
    COMMAND frame3d_matc "${frame3d_materials_hpp}" "${frame3d_materials_cpp}"
    DEPENDS frame3d_matc
    COMMENT "Precompiling built-in Filament style, floor, and backdrop materials")

add_library(frame3d_ufbx STATIC "${FRAME3D_UFBX_DIR}/ufbx.c")
set_target_properties(frame3d_ufbx PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(frame3d_ufbx PUBLIC "${FRAME3D_UFBX_DIR}")
target_compile_features(frame3d_ufbx PRIVATE c_std_99)
target_compile_options(frame3d_ufbx PRIVATE ${frame3d_size_opt_flag})

set(frame3d_platform_sources src/vulkan.cpp)
if(APPLE)
    set(frame3d_platform_sources src/metal_info.mm)
endif()

set(frame3d_usdz_sources "")
set(frame3d_has_usdz OFF)
if(FRAME3D_TINYUSDZ_DIR AND EXISTS "${FRAME3D_TINYUSDZ_DIR}/CMakeLists.txt")
    set(TINYUSDZ_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    set(TINYUSDZ_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(TINYUSDZ_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(TINYUSDZ_BUILD_BENCHMARKS OFF CACHE BOOL "" FORCE)
    set(TINYUSDZ_USE_CCACHE OFF CACHE BOOL "" FORCE)
    set(TINYUSDZ_PRODUCTION_BUILD ON CACHE BOOL "" FORCE)
    set(TINYUSDZ_WITH_C_API OFF CACHE BOOL "" FORCE)
    set(TINYUSDZ_WITH_TYDRA ON CACHE BOOL "" FORCE)
    set(TINYUSDZ_WITH_AUDIO OFF CACHE BOOL "" FORCE)
    set(TINYUSDZ_WITH_ALAC_AUDIO OFF CACHE BOOL "" FORCE)
    set(TINYUSDZ_WITH_USDOBJ OFF CACHE BOOL "" FORCE)
    set(TINYUSDZ_WITH_USDFBX OFF CACHE BOOL "" FORCE)
    set(TINYUSDZ_WITH_USDVOX OFF CACHE BOOL "" FORCE)
    set(TINYUSDZ_WITH_USDMTLX OFF CACHE BOOL "" FORCE)
    set(TINYUSDZ_WITH_USD_TO_GLTF OFF CACHE BOOL "" FORCE)
    set(TINYUSDZ_WITH_PXR_COMPAT_API OFF CACHE BOOL "" FORCE)
    set(TINYUSDZ_WITH_BUILTIN_IMAGE_LOADER OFF CACHE BOOL "" FORCE)
    set(TINYUSDZ_WITH_EXR OFF CACHE BOOL "" FORCE)
    set(TINYUSDZ_WITH_TIFF OFF CACHE BOOL "" FORCE)
    set(TINYUSDZ_WITH_COLORIO OFF CACHE BOOL "" FORCE)
    set(TINYUSDZ_WITH_OPENSUBDIV OFF CACHE BOOL "" FORCE)
    set(TINYUSDZ_WITH_MODULE_USDA_WRITER OFF CACHE BOOL "" FORCE)
    set(TINYUSDZ_WITH_MODULE_USDC_WRITER OFF CACHE BOOL "" FORCE)
    set(TINYUSDZ_WITH_JSON OFF CACHE BOOL "" FORCE)
    set(TINYUSDZ_WITH_PYTHON OFF CACHE BOOL "" FORCE)
    if(NOT MSVC)
        set(TINYUSDZ_CXX_EXCEPTIONS OFF CACHE BOOL "" FORCE)
    endif()
    add_subdirectory("${FRAME3D_TINYUSDZ_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/tinyusdz" EXCLUDE_FROM_ALL)
    set_target_properties(tinyusdz_static PROPERTIES
        POSITION_INDEPENDENT_CODE ON
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON)
    target_compile_options(tinyusdz_static PRIVATE
        ${frame3d_size_opt_flag}
        $<$<COMPILE_LANGUAGE:CXX>:${frame3d_no_rtti_flag}>)
    if(frame3d_stdlib_flags)
        target_compile_options(tinyusdz_static PRIVATE $<$<COMPILE_LANGUAGE:CXX>:${frame3d_stdlib_flags}>)
    endif()
    if(frame3d_gc_compile_flags)
        target_compile_options(tinyusdz_static PRIVATE ${frame3d_gc_compile_flags})
    endif()
    if(frame3d_lto_compile_flags)
        target_compile_options(tinyusdz_static PRIVATE ${frame3d_lto_compile_flags})
        if(MSVC)
            set_target_properties(tinyusdz_static PROPERTIES STATIC_LIBRARY_OPTIONS "/LTCG")
        endif()
    endif()
    set(frame3d_usdz_sources src/importers/usdz.cpp)
    set(frame3d_has_usdz ON)
endif()

add_library(frame3d_core STATIC
    src/asset.cpp src/material_preview.cpp src/presets.cpp src/environment.cpp src/image.cpp src/renderer.cpp src/texture_provider.cpp
    ${frame3d_platform_sources}
    src/importers/glb_builder.cpp src/importers/ply.cpp src/importers/stl.cpp src/importers/threemf.cpp src/importers/ufbx_importer.cpp
    ${frame3d_usdz_sources}
    "${frame3d_materials_cpp}")
set_target_properties(frame3d_core PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
set_source_files_properties(
    src/renderer.cpp src/texture_provider.cpp src/environment.cpp
    PROPERTIES COMPILE_OPTIONS "${frame3d_no_rtti_flag}")
set_source_files_properties(
    src/presets.cpp src/importers/glb_builder.cpp src/importers/ply.cpp src/importers/stl.cpp
    src/importers/threemf.cpp src/importers/ufbx_importer.cpp ${frame3d_usdz_sources}
    PROPERTIES COMPILE_OPTIONS "${frame3d_size_opt_flag}")
target_include_directories(frame3d_core PUBLIC include PRIVATE "${FRAME3D_CGLTF_DIR}" "${frame3d_gen_dir}")
target_include_directories(frame3d_core SYSTEM PRIVATE
    "${FRAME3D_FILAMENT_ROOT}/include" "${FRAME3D_UFBX_DIR}" "${FRAME3D_TINYEXR_DIR}"
    ${DEFLATE_INCLUDE_DIR} ${WEBP_INCLUDE_DIR})
if(frame3d_has_usdz)
    target_compile_definitions(frame3d_core PUBLIC FRAME3D_HAS_USDZ=1)
    target_include_directories(frame3d_core SYSTEM PRIVATE "${FRAME3D_TINYUSDZ_DIR}/src")
    target_link_libraries(frame3d_core PRIVATE tinyusdz_static)
endif()
target_compile_features(frame3d_core PUBLIC cxx_std_20)
if(frame3d_stdlib_flags)
    target_compile_options(frame3d_core PUBLIC $<$<COMPILE_LANGUAGE:CXX>:${frame3d_stdlib_flags}>)
    target_link_options(frame3d_core PUBLIC ${frame3d_stdlib_flags})
endif()
if(frame3d_gc_compile_flags)
    target_compile_options(frame3d_core PRIVATE ${frame3d_gc_compile_flags})
    target_compile_options(frame3d_ufbx PRIVATE ${frame3d_gc_compile_flags})
endif()
if(frame3d_lto_compile_flags)
    target_compile_options(frame3d_core PRIVATE ${frame3d_lto_compile_flags})
    target_compile_options(frame3d_ufbx PRIVATE ${frame3d_lto_compile_flags})
    if(MSVC)
        set_target_properties(frame3d_core frame3d_ufbx PROPERTIES STATIC_LIBRARY_OPTIONS "/LTCG")
    endif()
endif()
if(frame3d_gc_link_flags)
    target_link_options(frame3d_core INTERFACE ${frame3d_gc_link_flags})
endif()
if(frame3d_lto_link_flags)
    target_link_options(frame3d_core INTERFACE ${frame3d_lto_link_flags})
endif()
target_link_libraries(frame3d_core PRIVATE
    frame3d_ufbx nlohmann_json::nlohmann_json
    ${filament_core_link} ${frame3d_platform_libs}
    "${WEBP_LIBRARY}" "${DEFLATE_LIBRARY}")

set(frame3d_cli_sources cli/main.cpp cli/contact_sheet.cpp cli/serve.cpp)
set(frame3d_cli_extra_libs "")
if(WIN32)
    list(APPEND frame3d_cli_extra_libs ws2_32)
endif()

set(frame3d_c_sources src/c_api.cpp)
if(FRAME3D_THIN_CLI)
    list(APPEND frame3d_c_sources ${frame3d_cli_sources})
endif()
add_library(frame3d_c SHARED ${frame3d_c_sources})
set_target_properties(frame3d_c PROPERTIES
    OUTPUT_NAME frame3d
    VERSION "${PROJECT_VERSION}"
    SOVERSION "${PROJECT_VERSION_MAJOR}"
    CXX_VISIBILITY_PRESET hidden
    C_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
target_include_directories(frame3d_c PUBLIC include PRIVATE src ${DEFLATE_INCLUDE_DIR})
target_compile_definitions(frame3d_c PRIVATE
    FRAME3D_VERSION="${PROJECT_VERSION}"
    FRAME3D_C_BUILDING_DLL)
target_compile_features(frame3d_c PRIVATE cxx_std_20)
if(frame3d_stdlib_flags)
    target_compile_options(frame3d_c PRIVATE ${frame3d_stdlib_flags})
    target_link_options(frame3d_c PRIVATE ${frame3d_stdlib_flags})
endif()
if(frame3d_gc_compile_flags)
    target_compile_options(frame3d_c PRIVATE ${frame3d_gc_compile_flags})
endif()
if(frame3d_lto_compile_flags)
    target_compile_options(frame3d_c PRIVATE ${frame3d_lto_compile_flags})
endif()
if(UNIX AND NOT APPLE)
    set_target_properties(frame3d_c PROPERTIES
        BUILD_RPATH "$ORIGIN"
        INSTALL_RPATH "$ORIGIN")
    target_link_options(frame3d_c PRIVATE
        "-Wl,--disable-new-dtags"
        "-Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/src/c_api.map"
        "-Wl,--exclude-libs,ALL")
endif()
target_link_libraries(frame3d_c PRIVATE frame3d_core)
if(FRAME3D_THIN_CLI)
    target_compile_definitions(frame3d_c PRIVATE FRAME3D_CLI_AS_LIB=1)
    target_link_libraries(frame3d_c PRIVATE CLI11::CLI11 nlohmann_json::nlohmann_json "${DEFLATE_LIBRARY}" ${frame3d_cli_extra_libs})
endif()

if(FRAME3D_THIN_CLI)
    set(frame3d_exe_sources cli/launcher.cpp)
else()
    set(frame3d_exe_sources ${frame3d_cli_sources})
endif()
if(WIN32)
    list(APPEND frame3d_exe_sources windows/frame3d.manifest)
endif()
add_executable(frame3d ${frame3d_exe_sources})
target_include_directories(frame3d PRIVATE src ${DEFLATE_INCLUDE_DIR})
target_compile_definitions(frame3d PRIVATE FRAME3D_VERSION="${PROJECT_VERSION}")
if(frame3d_gc_compile_flags)
    target_compile_options(frame3d PRIVATE ${frame3d_gc_compile_flags})
endif()
if(frame3d_lto_compile_flags)
    target_compile_options(frame3d PRIVATE ${frame3d_lto_compile_flags})
endif()
target_compile_options(frame3d PRIVATE ${frame3d_size_opt_flag})
target_compile_options(frame3d_c PRIVATE ${frame3d_size_opt_flag})
if(FRAME3D_THIN_CLI)
    target_link_libraries(frame3d PRIVATE frame3d_c)
    if(frame3d_lto_link_flags)
        target_link_options(frame3d PRIVATE ${frame3d_lto_link_flags})
    endif()
    if(APPLE)
        set_target_properties(frame3d PROPERTIES
            BUILD_RPATH "@loader_path;@loader_path/../lib"
            INSTALL_RPATH "@loader_path;@loader_path/../lib")
    elseif(UNIX)
        set_target_properties(frame3d PROPERTIES
            BUILD_RPATH "$ORIGIN:$ORIGIN/../lib"
            INSTALL_RPATH "$ORIGIN:$ORIGIN/../lib")
        target_link_options(frame3d PRIVATE "-Wl,--disable-new-dtags")
    endif()
else()
    target_link_libraries(frame3d PRIVATE frame3d_core CLI11::CLI11 nlohmann_json::nlohmann_json "${DEFLATE_LIBRARY}" ${frame3d_cli_extra_libs})
endif()

set(frame3d_data "${CMAKE_CURRENT_BINARY_DIR}/share/frame3d")
set(studio "${FRAME3D_FILAMENT_ROOT}/bin/assets/ibl/lightroom_14b")
file(MAKE_DIRECTORY "${frame3d_data}/environments")
set(frame3d_studio_ktx "${frame3d_data}/environments/studio.ktx")
add_custom_command(
    OUTPUT "${frame3d_studio_ktx}"
    COMMAND frame3d_matc --gzip "${studio}/lightroom_14b_ibl.ktx" "${frame3d_studio_ktx}"
    DEPENDS frame3d_matc "${studio}/lightroom_14b_ibl.ktx"
    COMMENT "Compressing studio.ktx environment (2.0 MB -> ~350 KB)")
add_custom_target(frame3d_studio_env ALL DEPENDS "${frame3d_studio_ktx}")
add_dependencies(frame3d frame3d_studio_env)
configure_file("${studio}/sh.txt" "${frame3d_data}/environments/studio.sh.txt" COPYONLY)
foreach(env_file IN ITEMS photo-studio.jpg overcast.jpg warm-loft.jpg
        neutral.ktx neutral.sh.txt showroom.ktx showroom.sh.txt gallery.ktx gallery.sh.txt)
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/environments/${env_file}"
        "${frame3d_data}/environments/${env_file}" COPYONLY)
endforeach()
file(GLOB presets CONFIGURE_DEPENDS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}/presets"
    "presets/lighting/*.json" "presets/motion/*.json" "presets/scenes/*.json")
foreach(preset IN LISTS presets)
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/presets/${preset}"
        "${frame3d_data}/presets/${preset}" COPYONLY)
endforeach()

install(TARGETS frame3d frame3d_core frame3d_c)
install(DIRECTORY include/ DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
install(DIRECTORY "${frame3d_data}/" DESTINATION "${CMAKE_INSTALL_DATADIR}/frame3d")
install(FILES LICENSE DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/frame3d")
install(FILES "${FRAME3D_FILAMENT_ROOT}/LICENSE" DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/frame3d"
    RENAME Filament-LICENSE)
if(EXISTS "${FRAME3D_UFBX_DIR}/LICENSE")
    install(FILES "${FRAME3D_UFBX_DIR}/LICENSE" DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/frame3d"
        RENAME ufbx-LICENSE)
endif()
if(frame3d_has_usdz AND EXISTS "${FRAME3D_TINYUSDZ_DIR}/LICENSE")
    install(FILES "${FRAME3D_TINYUSDZ_DIR}/LICENSE" DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/frame3d"
        RENAME TinyUSDZ-LICENSE)
endif()

option(FRAME3D_BUILD_WIN_THUMBNAILER "Build the Windows File Explorer IThumbnailProvider DLL" OFF)
if(WIN32 AND FRAME3D_BUILD_WIN_THUMBNAILER)
    add_subdirectory(windows/thumbnailer)
endif()

option(FRAME3D_BUILD_BENCHMARKS "Build the native renderer benchmark" OFF)
if(FRAME3D_BUILD_BENCHMARKS)
    add_executable(frame3d_bench bench/render.cpp)
    target_include_directories(frame3d_bench PRIVATE src)
    target_link_libraries(frame3d_bench PRIVATE frame3d_core nlohmann_json::nlohmann_json)
endif()

if(BUILD_TESTING)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME frame3d_cli COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/cli_test.py" "$<TARGET_FILE:frame3d>")
    add_executable(frame3d_core_test tests/core_test.cpp)
    target_link_libraries(frame3d_core_test PRIVATE frame3d_core)
    add_test(NAME frame3d_core COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures.py" "$<TARGET_FILE:frame3d_core_test>"
        "${frame3d_data}/environments/studio.ktx")
    add_executable(frame3d_c_test tests/c_api_test.c)
    target_compile_features(frame3d_c_test PRIVATE c_std_99)
    target_link_libraries(frame3d_c_test PRIVATE frame3d_c)
    add_test(NAME frame3d_c_api COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures.py" "$<TARGET_FILE:frame3d_c_test>"
        "${frame3d_data}/environments/studio.ktx")
    add_test(NAME frame3d_python COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/bindings/python/tests/test_frame3d.py")
    set_tests_properties(frame3d_python PROPERTIES ENVIRONMENT "FRAME3D_LIB=$<TARGET_FILE:frame3d_c>")
endif()

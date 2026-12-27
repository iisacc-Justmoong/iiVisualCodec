cmake_minimum_required(VERSION 3.24)
project(iiVisualCodec VERSION 0.5.2 LANGUAGES C CXX)
include(./cmake/ModuleImports.cmake)
include(cmake/InstallPrefix.cmake)
visual_set_install_prefix()
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(CTest)
option(BUILD_SHARED_LIBS "Build visual codec components as shared libraries" ON)
if(EMSCRIPTEN AND BUILD_SHARED_LIBS)
    set_property(GLOBAL PROPERTY TARGET_SUPPORTS_SHARED_LIBS TRUE)
endif()
if(PROJECT_IS_TOP_LEVEL AND UNIX AND CMAKE_CURRENT_BINARY_DIR STREQUAL "${CMAKE_CURRENT_SOURCE_DIR}/build")
    include(cmake/ResourceLinks.cmake)
    visual_compat_links("${CMAKE_CURRENT_SOURCE_DIR}/resources" "${CMAKE_CURRENT_BINARY_DIR}")
endif()
option(IIVISUALCODEC_VIDEO "Build the FFmpeg video backend" ON)
option(IIVISUALCODEC_USD "Build the OpenUSD scene backend" ON)
option(IIVISUALCODEC_OPENCV "Build OpenCV image processing and feature tracking" ON)
option(IIVISUALCODEC_NCNN "Build explicit local neural segmentation backends" OFF)
option(IIVISUALCODEC_3D "Build Assimp static 3D asset exchange" ON)
option(IIVISUALCODEC_CAD "Build Open CASCADE exact CAD exchange/modeling" ON)
option(IIVISUALCODEC_SANITIZE "Instrument iiVisualCodec contracts with ASan/UBSan" OFF)
set(_visual_python_default ON)
if(EMSCRIPTEN OR CMAKE_SYSTEM_NAME STREQUAL "iOS")
    set(_visual_python_default OFF)
endif()
option(IIVISUALCODEC_PYTHON "Build the desktop Python visual operations API" ${_visual_python_default})
# Every iiSDK component builds against the common contracts. Existing public
# codec types stay independent of that private build-time foundation.
find_package(iiSDKCore CONFIG REQUIRED COMPONENTS Contracts)
find_package(PNG 1.6 REQUIRED)
find_package(JPEG REQUIRED)
set(IIVISUALCODEC_JPEG_ABI "${JPEG_VERSION}")
if(NOT BUILD_SHARED_LIBS AND NOT IIVISUALCODEC_JPEG_ABI)
    message(FATAL_ERROR "The JPEG ABI version is required for a static iiVisualCodec package")
endif()
find_package(ZLIB REQUIRED)
find_package(WebP 1 CONFIG REQUIRED)
find_package(TIFF 4.5 REQUIRED)
set(_visual_public_headers
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Core/VisualCodec.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Image/ImageCodec.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Image/ExportOperations.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Spatial/Spatial.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Spatial/PanoramaProjectionConverter.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Video/VideoCodec.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Video/MediaImportProbe.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/USD/UsdCodec.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Vision/Vision.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Vision/VisionOperations.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Vision/YolactInstance.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Vision/YolactNcnn.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Vision/NeuralSegmentation.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Vision/OpenCV.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Vision/OpenCVBridge.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Geometry/Geometry.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Geometry/ReliefExtrusion.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Geometry/MeshPrimitives.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Geometry/SolidExtrusion.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Geometry/SolidBoolean.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Asset3D/Asset3D.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Asset3D/SceneAssetPayload.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/CAD/CadCodec.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/USD/UsdGeometry.h"
)
foreach(_header IN LISTS _visual_public_headers)
    get_filename_component(_name "${_header}" NAME)
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/include/iiVisualCodec/${_name}"
        CONTENT "#pragma once\n#include \"${_header}\"\n")
endforeach()
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/include/iiImageCodec/ImageCodec.h"
    CONTENT "#pragma once\n#include \"${CMAKE_CURRENT_SOURCE_DIR}/src/Compatibility/ImageCodec.h\"\n")
function(visual_library target component)
    add_library(${target} ${ARGN})
    add_library(iiVisualCodec::${component} ALIAS ${target})
    target_compile_features(${target} PUBLIC cxx_std_23)
    target_link_libraries(${target} PRIVATE $<BUILD_INTERFACE:iiSDKCore::Contracts>)
    target_include_directories(${target} PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
        PRIVATE src/Core src/Image)
    set_target_properties(${target} PROPERTIES POSITION_INDEPENDENT_CODE ON CXX_EXTENSIONS OFF EXPORT_NAME ${component} WINDOWS_EXPORT_ALL_SYMBOLS ON)
    if(BUILD_SHARED_LIBS)
        if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
            set_target_properties(${target} PROPERTIES FRAMEWORK TRUE FRAMEWORK_VERSION A
                MACOSX_FRAMEWORK_IDENTIFIER "com.iisacc.${target}")
        elseif(APPLE)
            set_property(TARGET ${target} APPEND PROPERTY INSTALL_RPATH "@loader_path")
        elseif(UNIX AND NOT EMSCRIPTEN)
            set_property(TARGET ${target} APPEND PROPERTY INSTALL_RPATH "$ORIGIN")
        endif()
        if(EMSCRIPTEN)
            target_compile_options(${target} PRIVATE -fPIC -sSIDE_MODULE=1)
            target_link_options(${target} PRIVATE -sSIDE_MODULE=1)
        endif()
    endif()
    if(IIVISUALCODEC_SANITIZE AND CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(${target} PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(${target} PUBLIC -fsanitize=address,undefined)
    endif()
    install(TARGETS ${target} EXPORT iiVisualCodec${component}Targets
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} FRAMEWORK DESTINATION ${CMAKE_INSTALL_LIBDIR})
    install(EXPORT iiVisualCodec${component}Targets NAMESPACE iiVisualCodec:: DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/iiVisualCodec)
endfunction()
visual_library(iiVisualCodecImage Image src/Image/ImageCodec.cpp src/Image/ExportOperations.cpp src/Image/Jpeg.c
    src/Image/Extended.cpp src/Image/Metadata.cpp src/Image/Thumbnail.cpp)
if(APPLE)
    target_sources(iiVisualCodecImage PRIVATE src/Image/ColorMac.cpp)
    target_link_libraries(iiVisualCodecImage PRIVATE "-framework CoreGraphics" "-framework CoreFoundation")
elseif(WIN32)
    target_sources(iiVisualCodecImage PRIVATE src/Image/ColorWindows.cpp)
    target_link_libraries(iiVisualCodecImage PRIVATE windowscodecs ole32)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT ANDROID)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(ColorManagement REQUIRED IMPORTED_TARGET lcms2)
    target_sources(iiVisualCodecImage PRIVATE src/Image/ColorLinux.cpp)
    target_link_libraries(iiVisualCodecImage PRIVATE PkgConfig::ColorManagement)
else()
    target_sources(iiVisualCodecImage PRIVATE src/Image/ColorUnsupported.cpp)
endif()
target_link_libraries(iiVisualCodecImage PRIVATE PNG::PNG JPEG::JPEG TIFF::TIFF ZLIB::ZLIB WebP::webp)
target_include_directories(iiVisualCodecImage PRIVATE third_party/stb)
visual_library(iiVisualCodecSpatial Spatial src/Spatial/Spatial.cpp src/Spatial/PanoramaProjectionConverter.cpp)
target_link_libraries(iiVisualCodecSpatial PUBLIC iiVisualCodec::Image)
visual_library(iiVisualCodecVision Vision src/Vision/Vision.cpp src/Vision/VisionOperations.cpp src/Vision/YolactInstance.cpp)
target_link_libraries(iiVisualCodecVision PUBLIC iiVisualCodec::Image)
# Embed the serial, private Manifold kernel directly in Geometry. The vendored
# adapter has operation-local IDs and no shared mutable configuration or cache.
# OBJECT linkage keeps static consumers independent of a private CMake target.
set(_solid_kernel_root "${CMAKE_CURRENT_SOURCE_DIR}/third_party/manifold")
set(_solid_kernel_sources boolean3 boolean_result constructors csg_tree edge_op execution_impl
    face_op impl manifold minkowski polygon properties quickhull sdf smoothing sort subdivision tree2d)
list(TRANSFORM _solid_kernel_sources PREPEND "${_solid_kernel_root}/src/")
list(TRANSFORM _solid_kernel_sources APPEND ".cpp")
add_library(iiVisualCodecSolidKernel OBJECT ${_solid_kernel_sources})
target_compile_features(iiVisualCodecSolidKernel PRIVATE cxx_std_23)
target_include_directories(iiVisualCodecSolidKernel PRIVATE "${_solid_kernel_root}/include")
target_compile_definitions(iiVisualCodecSolidKernel PRIVATE MANIFOLD_PAR=-1 MANIFOLD_NO_IOSTREAM MANIFOLD_NO_FILESYSTEM)
set_target_properties(iiVisualCodecSolidKernel PROPERTIES POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
if(IIVISUALCODEC_SANITIZE AND CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(iiVisualCodecSolidKernel PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
endif()
visual_library(iiVisualCodecGeometry Geometry src/Geometry/Geometry.cpp src/Geometry/ReliefExtrusion.cpp src/Geometry/MeshPrimitives.cpp src/Geometry/SolidExtrusion.cpp src/Geometry/SolidBoolean.cpp src/Geometry/SolidRepair.cpp $<TARGET_OBJECTS:iiVisualCodecSolidKernel>)
target_include_directories(iiVisualCodecGeometry PRIVATE "${_solid_kernel_root}/include")
target_compile_definitions(iiVisualCodecGeometry PRIVATE MANIFOLD_PAR=-1 MANIFOLD_NO_IOSTREAM MANIFOLD_NO_FILESYSTEM)
target_link_libraries(iiVisualCodecGeometry PUBLIC iiVisualCodec::Image)
install(FILES "${_solid_kernel_root}/LICENSE" "${_solid_kernel_root}/AUTHORS"
    DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/iiVisualCodec-Manifold)
set(IIVISUALCODEC_COMPONENTS Image Spatial Vision Geometry)
if(IIVISUALCODEC_NCNN)
    find_package(ncnn CONFIG REQUIRED)
    visual_library(iiVisualCodecNeuralSegmentation NeuralSegmentation src/Vision/NeuralSegmentation.cpp src/Vision/YolactNcnn.cpp)
    target_link_libraries(iiVisualCodecNeuralSegmentation PUBLIC iiVisualCodec::Vision PRIVATE ncnn)
    list(APPEND IIVISUALCODEC_COMPONENTS NeuralSegmentation)
endif()
if(IIVISUALCODEC_3D)
    find_package(assimp 6 CONFIG REQUIRED)
    visual_library(iiVisualCodecAsset3D Asset3D src/Asset3D/Asset3D.cpp src/Asset3D/SceneAssetPayload.cpp)
    target_link_libraries(iiVisualCodecAsset3D PUBLIC iiVisualCodec::Geometry PRIVATE assimp::assimp)
    list(APPEND IIVISUALCODEC_COMPONENTS Asset3D)
endif()
if(IIVISUALCODEC_CAD)
    find_package(OpenCASCADE 8.0.1 EXACT CONFIG REQUIRED COMPONENTS FoundationClasses ModelingData ModelingAlgorithms Visualization ApplicationFramework DataExchange)
    visual_library(iiVisualCodecCAD CAD src/CAD/CadCodec.cpp)
    if(WIN32)
        # OCCT 8.0.1 uses M_PI and M_PI_2 in inline geometry methods. The
        # Windows CRT needs the opt-in before the first math header, including
        # OCCT's precompiled headers. The public CAD API has no such dependency.
        target_compile_definitions(iiVisualCodecCAD PRIVATE _USE_MATH_DEFINES)
        if(BUILD_SHARED_LIBS)
            # Only DLL consumers import the public calls. CMake defines
            # iiVisualCodecCAD_EXPORTS for the shared library producer.
            target_compile_definitions(iiVisualCodecCAD INTERFACE IIVISUALCODEC_CAD_DLL=1)
        endif()
    endif()
    target_include_directories(iiVisualCodecCAD SYSTEM PRIVATE ${OpenCASCADE_INCLUDE_DIR})
    target_link_libraries(iiVisualCodecCAD PUBLIC iiVisualCodec::Geometry PRIVATE TKDESTEP TKDEIGES TKMesh TKPrim TKBO TKTopAlgo TKShHealing)
    list(APPEND IIVISUALCODEC_COMPONENTS CAD)
endif()
if(IIVISUALCODEC_OPENCV)
    find_package(OpenCV 4.14 CONFIG REQUIRED COMPONENTS core imgproc features2d video)
    visual_library(iiVisualCodecOpenCV OpenCV src/Vision/OpenCV.cpp)
    target_link_libraries(iiVisualCodecOpenCV PUBLIC iiVisualCodec::Vision ${OpenCV_LIBS})
    list(APPEND IIVISUALCODEC_COMPONENTS OpenCV)
endif()
if(IIVISUALCODEC_VIDEO)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(VisualFFmpeg REQUIRED IMPORTED_TARGET libavformat>=62 libavcodec>=62 libavutil>=60 libswscale>=9)
    visual_library(iiVisualCodecVideo Video src/Video/VideoCodec.cpp src/Video/MediaImportProbe.cpp)
    target_link_libraries(iiVisualCodecVideo PUBLIC iiVisualCodec::Spatial PRIVATE PkgConfig::VisualFFmpeg)
    list(APPEND IIVISUALCODEC_COMPONENTS Video)
endif()
if(IIVISUALCODEC_USD)
    find_package(pxr CONFIG REQUIRED)
    visual_library(iiVisualCodecUSD USD src/USD/UsdCodec.cpp src/USD/UsdGeometry.cpp)
    target_link_libraries(iiVisualCodecUSD PUBLIC iiVisualCodec::Spatial iiVisualCodec::Geometry PRIVATE usd usdGeom usdShade usdUtils)
    list(APPEND IIVISUALCODEC_COMPONENTS USD)
endif()
if(IIVISUALCODEC_PYTHON)
    find_package(Python3 COMPONENTS Interpreter Development.Module REQUIRED)
    set(PYBIND11_FINDPYTHON ON)
    set(PYBIND11_TEST OFF)
    set(_visual_pybind_source "${CMAKE_CURRENT_SOURCE_DIR}/resources/dependencies/sources/pybind11-3.0.1")
    if(NOT EXISTS "${_visual_pybind_source}/CMakeLists.txt")
        message(FATAL_ERROR "Prepare Python bindings with: python3 -B tools/prepare_python_bindings.py (or set IIVISUALCODEC_PYTHON=OFF)")
    endif()
    add_subdirectory("${_visual_pybind_source}" "${CMAKE_CURRENT_BINARY_DIR}/pybind11" EXCLUDE_FROM_ALL)
    pybind11_add_module(iivisualcodec MODULE src/Python/VisualOperations.cpp)
    target_compile_features(iivisualcodec PRIVATE cxx_std_23)
    target_include_directories(iivisualcodec PRIVATE src/Image)
    target_link_libraries(iivisualcodec PRIVATE iiVisualCodec::Image iiVisualCodec::Spatial iiVisualCodec::Vision iiVisualCodec::Geometry)
    target_compile_definitions(iivisualcodec PRIVATE
        IIVISUALCODEC_PYTHON_VIDEO=$<BOOL:${IIVISUALCODEC_VIDEO}>
        IIVISUALCODEC_PYTHON_ASSET3D=$<BOOL:${IIVISUALCODEC_3D}>
        IIVISUALCODEC_PYTHON_NCNN=$<BOOL:${IIVISUALCODEC_NCNN}>)
    if(IIVISUALCODEC_NCNN)
        target_link_libraries(iivisualcodec PRIVATE iiVisualCodec::NeuralSegmentation)
    endif()
    if(IIVISUALCODEC_VIDEO)
        target_link_libraries(iivisualcodec PRIVATE iiVisualCodec::Video)
    endif()
    if(IIVISUALCODEC_3D)
        target_link_libraries(iivisualcodec PRIVATE iiVisualCodec::Asset3D)
    endif()
    if(APPLE)
        set_property(TARGET iivisualcodec APPEND PROPERTY INSTALL_RPATH "@loader_path/..")
    elseif(UNIX)
        set_property(TARGET iivisualcodec APPEND PROPERTY INSTALL_RPATH "$ORIGIN/..")
    endif()
    install(TARGETS iivisualcodec LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}/python RUNTIME DESTINATION ${CMAKE_INSTALL_LIBDIR}/python)
    install(FILES "${_visual_pybind_source}/LICENSE" DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/iiVisualCodec-pybind11)
endif()
add_library(iiVisualCodec INTERFACE)
add_library(iiVisualCodec::iiVisualCodec ALIAS iiVisualCodec)
foreach(component IN LISTS IIVISUALCODEC_COMPONENTS)
    target_link_libraries(iiVisualCodec INTERFACE iiVisualCodec::${component})
endforeach()
add_library(iiImageCodec INTERFACE)
add_library(iiImageCodec::iiImageCodec ALIAS iiImageCodec)
target_link_libraries(iiImageCodec INTERFACE iiVisualCodec::Image)
if(BUILD_TESTING)
    add_executable(iiVisualCodec_yolact_instance tests/YolactInstance.cpp)
    target_link_libraries(iiVisualCodec_yolact_instance PRIVATE iiVisualCodec::Vision)
    add_test(NAME iiVisualCodec.yolact_instance COMMAND iiVisualCodec_yolact_instance)
    if(IIVISUALCODEC_NCNN)
        # C++ inference tests are independent of optional Python bindings.
        add_executable(iiVisualCodec_yolact_ncnn tests/YolactNcnn.cpp)
        target_link_libraries(iiVisualCodec_yolact_ncnn PRIVATE iiVisualCodec::NeuralSegmentation)
        set(IIVISUALCODEC_INSTANCE_TEST_GRAPH "" CACHE FILEPATH "Explicit local YOLACT test graph")
        set(IIVISUALCODEC_INSTANCE_TEST_WEIGHTS "" CACHE FILEPATH "Explicit local YOLACT test weights")
        set(IIVISUALCODEC_INSTANCE_TEST_PHOTO "" CACHE FILEPATH "Explicit 384x288 RGB instance test photo")
        set(IIVISUALCODEC_INSTANCE_TEST_LAYOUT "" CACHE STRING "Optional explicit test graph layout")
        if(IIVISUALCODEC_INSTANCE_TEST_GRAPH AND IIVISUALCODEC_INSTANCE_TEST_WEIGHTS)
            set(_visual_instance_test_args "${IIVISUALCODEC_INSTANCE_TEST_GRAPH}" "${IIVISUALCODEC_INSTANCE_TEST_WEIGHTS}")
            if(IIVISUALCODEC_INSTANCE_TEST_PHOTO)
                list(APPEND _visual_instance_test_args "${IIVISUALCODEC_INSTANCE_TEST_PHOTO}")
                if(IIVISUALCODEC_INSTANCE_TEST_LAYOUT)
                    list(APPEND _visual_instance_test_args "${IIVISUALCODEC_INSTANCE_TEST_LAYOUT}")
                endif()
            elseif(IIVISUALCODEC_INSTANCE_TEST_LAYOUT)
                message(FATAL_ERROR "An instance test graph layout requires a photo fixture")
            endif()
            add_test(NAME iiVisualCodec.yolact_ncnn COMMAND iiVisualCodec_yolact_ncnn ${_visual_instance_test_args})
            set_tests_properties(iiVisualCodec.yolact_ncnn PROPERTIES TIMEOUT 900)
        endif()
        add_executable(iiVisualCodec_neural_segmentation tests/NeuralSegmentation.cpp)
        target_link_libraries(iiVisualCodec_neural_segmentation PRIVATE iiVisualCodec::NeuralSegmentation)
        set(IIVISUALCODEC_NEURAL_TEST_RESOURCES "" CACHE PATH "Explicit verified local segmentation model resources")
        if(IIVISUALCODEC_NEURAL_TEST_RESOURCES)
            add_test(NAME iiVisualCodec.neural_segmentation COMMAND iiVisualCodec_neural_segmentation
                "${IIVISUALCODEC_NEURAL_TEST_RESOURCES}/subject-conversion/subject.ncnn.param"
                "${IIVISUALCODEC_NEURAL_TEST_RESOURCES}/subject-conversion/subject.ncnn.bin"
                "${IIVISUALCODEC_NEURAL_TEST_RESOURCES}/sky-skysegsmall_sim-opt-fp16.param"
                "${IIVISUALCODEC_NEURAL_TEST_RESOURCES}/sky-skysegsmall_sim-opt-fp16.bin"
                "${IIVISUALCODEC_NEURAL_TEST_RESOURCES}/subject-reference-alpha-mask.bin")
            set_tests_properties(iiVisualCodec.neural_segmentation PROPERTIES TIMEOUT 900)
        endif()
    endif()
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    set(_visual_user_home "$ENV{HOME}")
    if(_visual_user_home STREQUAL "")
        set(_visual_user_home "$ENV{USERPROFILE}")
    endif()
    set(IIVISUALCODEC_TEST_PROVIDER_PYTHON_DIR
        "${_visual_user_home}/.local/SDK/iiFileProvider/share/iiFileProvider/python"
        CACHE PATH "iiFileProvider Python adapter used by the resource test runner")
    unset(_visual_user_home)
    function(visual_resource_test name)
        add_test(NAME "${name}" COMMAND "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/resource_runner.py"
            "${IIVISUALCODEC_TEST_PROVIDER_PYTHON_DIR}"
            "${CMAKE_CURRENT_SOURCE_DIR}/resources" ${ARGN})
    endfunction()
    if(NOT BUILD_SHARED_LIBS)
        visual_resource_test(iiVisualCodec.jpeg_package_abi "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/jpeg_package_abi.py" "${CMAKE_COMMAND}"
            "${CMAKE_CURRENT_BINARY_DIR}/iiVisualCodecConfig.cmake" "${IIVISUALCODEC_JPEG_ABI}" "@WORK@")
        # This executable contains an independent stb implementation and must
        # link and run alongside the codec's private static implementation.
        add_executable(iiVisualCodec_stb_link_isolation tests/stb_link_isolation.cpp)
        target_include_directories(iiVisualCodec_stb_link_isolation PRIVATE third_party/stb)
        target_link_libraries(iiVisualCodec_stb_link_isolation PRIVATE iiVisualCodec::Image)
        add_test(NAME iiVisualCodec.stb_link_isolation COMMAND iiVisualCodec_stb_link_isolation)
    endif()
    add_test(NAME iiVisualCodec.resource_runner COMMAND "${CMAKE_COMMAND}" -E env
        "PYTHONPATH=${IIVISUALCODEC_TEST_PROVIDER_PYTHON_DIR}" "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_resource_runner.py")
    if(UNIX)
        visual_resource_test(iiVisualCodec.resource_links "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_resource_links.py" "${CMAKE_COMMAND}"
            "${IIVISUALCODEC_TEST_PROVIDER_PYTHON_DIR}" "@WORK@")
        visual_resource_test(iiVisualCodec.install_defaults "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_install_native.py" "${CMAKE_COMMAND}"
            "${IIVISUALCODEC_TEST_PROVIDER_PYTHON_DIR}" "@WORK@")
    endif()
    # Inspect the generated CAD compilation contract without running a target
    # executable. This also works when Windows is the cross-compilation target.
    set(_visual_layout_args "-DSOURCE_ROOT=${CMAKE_CURRENT_SOURCE_DIR}")
    if(WIN32 AND IIVISUALCODEC_CAD)
        list(APPEND _visual_layout_args "-DWINDOWS_CAD=ON"
            "-DCAD_LOCAL=$<TARGET_PROPERTY:iiVisualCodecCAD,COMPILE_DEFINITIONS>"
            "-DCAD_PUBLIC=$<TARGET_PROPERTY:iiVisualCodecCAD,INTERFACE_COMPILE_DEFINITIONS>")
    endif()
    add_test(NAME iiVisualCodec.source_layout COMMAND ${CMAKE_COMMAND}
        ${_visual_layout_args} -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/source_layout.cmake")
    foreach(contract IN ITEMS contracts color thumbnail spatial)
        add_executable(iiVisualCodec_${contract} tests/${contract}.cpp)
        target_link_libraries(iiVisualCodec_${contract} PRIVATE iiVisualCodec::Spatial)
        add_test(NAME iiVisualCodec.${contract} COMMAND iiVisualCodec_${contract})
    endforeach()
    if(APPLE)
        target_link_libraries(iiVisualCodec_color PRIVATE "-framework CoreGraphics" "-framework CoreFoundation")
    endif()
    if(BUILD_SHARED_LIBS AND NOT CMAKE_CROSSCOMPILING)
        foreach(_component IN LISTS IIVISUALCODEC_COMPONENTS)
            add_test(NAME "iiVisualCodec.shared_type.${_component}" COMMAND "${CMAKE_COMMAND}"
                "-DTARGET_TYPE=$<TARGET_PROPERTY:iiVisualCodec${_component},TYPE>"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/shared_target_type.cmake")
        endforeach()
        foreach(_component IN ITEMS Image Spatial)
            # The link audit must inspect a binary that actually calls the
            # component; linkers may omit an unused transitive shared library.
            if(_component STREQUAL "Spatial")
                set(_link_test_target iiVisualCodec_spatial)
            else()
                set(_link_test_target iiVisualCodec_contracts)
            endif()
            add_test(NAME "iiVisualCodec.shared_link.${_component}" COMMAND "${CMAKE_COMMAND}"
                "-DIMAGE=$<TARGET_FILE:${_link_test_target}>"
                "-DEXPECTED=$<TARGET_FILE:iiVisualCodec${_component}>"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/shared_link.cmake")
        endforeach()
    endif()
    add_executable(iiVisualCodec_vision tests/vision.cpp)
    target_link_libraries(iiVisualCodec_vision PRIVATE iiVisualCodec::Vision)
    add_test(NAME iiVisualCodec.vision COMMAND iiVisualCodec_vision)
    add_executable(iiVisualCodec_module_import tests/module_import.cpp)
    target_link_libraries(iiVisualCodec_module_import PRIVATE iiVisualCodec::iiVisualCodec)
    target_compile_definitions(iiVisualCodec_module_import PRIVATE
        IIVISUALCODEC_TEST_VIDEO=$<BOOL:${IIVISUALCODEC_VIDEO}>
        IIVISUALCODEC_TEST_ASSET3D=$<BOOL:${IIVISUALCODEC_3D}>)
    add_test(NAME iiVisualCodec.module_import COMMAND iiVisualCodec_module_import)
    add_executable(iiVisualCodec_vision_operations tests/vision_operations.cpp)
    target_link_libraries(iiVisualCodec_vision_operations PRIVATE iiVisualCodec::Vision)
    add_test(NAME iiVisualCodec.vision_operations COMMAND iiVisualCodec_vision_operations)
    add_executable(iiVisualCodec_panorama_conversion tests/panorama_conversion.cpp)
    target_link_libraries(iiVisualCodec_panorama_conversion PRIVATE iiVisualCodec::Spatial)
    add_test(NAME iiVisualCodec.panorama_conversion COMMAND iiVisualCodec_panorama_conversion)
    add_executable(iiVisualCodec_image_export_operations tests/image_export_operations.cpp)
    target_link_libraries(iiVisualCodec_image_export_operations PRIVATE iiVisualCodec::Image)
    add_test(NAME iiVisualCodec.image_export_operations COMMAND iiVisualCodec_image_export_operations)
    add_executable(iiVisualCodec_geometry tests/geometry.cpp)
    target_link_libraries(iiVisualCodec_geometry PRIVATE iiVisualCodec::Geometry)
    add_test(NAME iiVisualCodec.geometry COMMAND iiVisualCodec_geometry)
    add_executable(iiVisualCodec_relief_extrusion tests/relief_extrusion.cpp)
    target_link_libraries(iiVisualCodec_relief_extrusion PRIVATE iiVisualCodec::Geometry)
    add_test(NAME iiVisualCodec.relief_extrusion COMMAND iiVisualCodec_relief_extrusion)
    find_package(Threads REQUIRED)
    add_executable(iiVisualCodec_solid_boolean tests/solid_boolean.cpp)
    target_link_libraries(iiVisualCodec_solid_boolean PRIVATE iiVisualCodec::Geometry Threads::Threads)
    add_test(NAME iiVisualCodec.solid_boolean COMMAND iiVisualCodec_solid_boolean)
    if(IIVISUALCODEC_PYTHON)
        if(IIVISUALCODEC_VIDEO)
            add_test(NAME iiVisualCodec.python_audio_decode COMMAND "${CMAKE_COMMAND}" -E env
                "PYTHONPATH=$<TARGET_FILE_DIR:iivisualcodec>" "${Python3_EXECUTABLE}" -B
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/python_audio_decode.py")
        endif()
        add_test(NAME iiVisualCodec.python_visual_operations COMMAND "${CMAKE_COMMAND}" -E env
            "PYTHONPATH=$<TARGET_FILE_DIR:iivisualcodec>" "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/python_visual_operations.py")
        add_test(NAME iiVisualCodec.python_yolact_instance COMMAND "${CMAKE_COMMAND}" -E env
            "PYTHONPATH=$<TARGET_FILE_DIR:iivisualcodec>" "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/python_yolact_instance.py")
        if(IIVISUALCODEC_NCNN AND IIVISUALCODEC_INSTANCE_TEST_GRAPH AND IIVISUALCODEC_INSTANCE_TEST_WEIGHTS)
            add_test(NAME iiVisualCodec.python_yolact_ncnn COMMAND "${CMAKE_COMMAND}" -E env
                "PYTHONPATH=$<TARGET_FILE_DIR:iivisualcodec>" "${Python3_EXECUTABLE}" -B
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/python_yolact_ncnn.py"
                "${IIVISUALCODEC_INSTANCE_TEST_GRAPH}" "${IIVISUALCODEC_INSTANCE_TEST_WEIGHTS}"
                "${IIVISUALCODEC_INSTANCE_TEST_LAYOUT}")
            set_tests_properties(iiVisualCodec.python_yolact_ncnn PROPERTIES TIMEOUT 900)
        endif()
        if(IIVISUALCODEC_NCNN AND IIVISUALCODEC_NEURAL_TEST_RESOURCES)
            add_test(NAME iiVisualCodec.python_neural_segmentation COMMAND "${CMAKE_COMMAND}" -E env
                "PYTHONPATH=$<TARGET_FILE_DIR:iivisualcodec>" "${Python3_EXECUTABLE}" -B
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/python_neural_segmentation.py"
                "${IIVISUALCODEC_NEURAL_TEST_RESOURCES}/subject-conversion/subject.ncnn.param"
                "${IIVISUALCODEC_NEURAL_TEST_RESOURCES}/subject-conversion/subject.ncnn.bin"
                "${IIVISUALCODEC_NEURAL_TEST_RESOURCES}/sky-skysegsmall_sim-opt-fp16.param"
                "${IIVISUALCODEC_NEURAL_TEST_RESOURCES}/sky-skysegsmall_sim-opt-fp16.bin")
            set_tests_properties(iiVisualCodec.python_neural_segmentation PROPERTIES TIMEOUT 900)
        endif()
    endif()
    if(IIVISUALCODEC_3D)
        add_executable(iiVisualCodec_asset3d tests/asset3d.cpp)
        target_link_libraries(iiVisualCodec_asset3d PRIVATE iiVisualCodec::Asset3D)
        visual_resource_test(iiVisualCodec.asset3d "$<TARGET_FILE:iiVisualCodec_asset3d>" "@WORK@")
        add_executable(iiVisualCodec_scene_payload tests/scene_payload.cpp)
        target_link_libraries(iiVisualCodec_scene_payload PRIVATE iiVisualCodec::Asset3D)
        add_test(NAME iiVisualCodec.scene_payload COMMAND iiVisualCodec_scene_payload)
    endif()
    if(IIVISUALCODEC_CAD)
        add_executable(iiVisualCodec_cad tests/cad.cpp)
        target_link_libraries(iiVisualCodec_cad PRIVATE iiVisualCodec::CAD)
        visual_resource_test(iiVisualCodec.cad "$<TARGET_FILE:iiVisualCodec_cad>" "@WORK@")
        set_tests_properties(iiVisualCodec.cad PROPERTIES TIMEOUT 90)
    endif()
    if(IIVISUALCODEC_OPENCV)
        add_executable(iiVisualCodec_opencv tests/opencv.cpp)
        target_link_libraries(iiVisualCodec_opencv PRIVATE iiVisualCodec::OpenCV)
        visual_resource_test(iiVisualCodec.opencv "$<TARGET_FILE:iiVisualCodec_opencv>" "@WORK@")
    endif()
    if(IIVISUALCODEC_VIDEO)
        add_executable(iiVisualCodec_video tests/video.cpp)
        target_link_libraries(iiVisualCodec_video PRIVATE iiVisualCodec::Video)
        visual_resource_test(iiVisualCodec.video "$<TARGET_FILE:iiVisualCodec_video>" "@WORK@")
        add_executable(iiVisualCodec_media_probe tests/media_probe.cpp)
        target_link_libraries(iiVisualCodec_media_probe PRIVATE iiVisualCodec::Video)
        add_test(NAME iiVisualCodec.media_probe COMMAND iiVisualCodec_media_probe)
        add_executable(iiVisualCodec_video_display tests/video_display.cpp)
        target_link_libraries(iiVisualCodec_video_display PRIVATE iiVisualCodec::Video)
        target_compile_definitions(iiVisualCodec_video_display PRIVATE
            IIVISUALCODEC_VIDEO_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/resources/video")
        add_test(NAME iiVisualCodec.video.display COMMAND iiVisualCodec_video_display)
        add_executable(iiVisualCodec_video_interop tests/video_interop.cpp)
        target_link_libraries(iiVisualCodec_video_interop PRIVATE iiVisualCodec::Video)
    endif()
    if(IIVISUALCODEC_USD)
        add_executable(iiVisualCodec_usd tests/usd.cpp)
        target_link_libraries(iiVisualCodec_usd PRIVATE iiVisualCodec::USD)
        visual_resource_test(iiVisualCodec.usd "$<TARGET_FILE:iiVisualCodec_usd>" "@WORK@")
        set_tests_properties(iiVisualCodec.usd PROPERTIES TIMEOUT 60)
    endif()
    if(IIVISUALCODEC_3D AND IIVISUALCODEC_CAD AND IIVISUALCODEC_USD)
        add_executable(iiVisualCodec_geometry_pipeline example/geometry.cpp)
        target_link_libraries(iiVisualCodec_geometry_pipeline PRIVATE iiVisualCodec::CAD iiVisualCodec::Asset3D iiVisualCodec::USD)
        add_test(NAME iiVisualCodec.geometry_pipeline COMMAND iiVisualCodec_geometry_pipeline)
    endif()
    add_executable(iiVisualCodec_legacy tests/legacy.cpp)
    target_link_libraries(iiVisualCodec_legacy PRIVATE iiImageCodec::iiImageCodec)
    add_test(NAME iiVisualCodec.legacy COMMAND iiVisualCodec_legacy)
    visual_resource_test(iiVisualCodec.dependencies "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/dependencies.py")
    add_test(NAME iiVisualCodec.audio_backend_dependencies COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/audio_backend_dependencies.py")
endif()
install(FILES ${_visual_public_headers} DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/iiVisualCodec)
install(FILES src/Compatibility/ImageCodec.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/iiImageCodec)
configure_package_config_file(cmake/iiVisualCodecConfig.cmake.in "${CMAKE_CURRENT_BINARY_DIR}/iiVisualCodecConfig.cmake"
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/iiVisualCodec)
write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/iiVisualCodecConfigVersion.cmake"
    VERSION ${PROJECT_VERSION} COMPATIBILITY SameMajorVersion)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/iiVisualCodecConfig.cmake" "${CMAKE_CURRENT_BINARY_DIR}/iiVisualCodecConfigVersion.cmake"
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/iiVisualCodec)
configure_package_config_file(cmake/iiImageCodecConfig.cmake.in "${CMAKE_CURRENT_BINARY_DIR}/iiImageCodecConfig.cmake"
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/iiImageCodec)
write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/iiImageCodecConfigVersion.cmake"
    VERSION 0.1.0 COMPATIBILITY SameMajorVersion)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/iiImageCodecConfig.cmake" "${CMAKE_CURRENT_BINARY_DIR}/iiImageCodecConfigVersion.cmake"
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/iiImageCodec)
install(FILES README.md LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/iiVisualCodec)
install(DIRECTORY docs/ DESTINATION ${CMAKE_INSTALL_DATADIR}/iiVisualCodec/docs)
install(DIRECTORY third_party/stb/ DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/iiVisualCodec-stb
    FILES_MATCHING PATTERN "LICENSE*" PATTERN "README*")

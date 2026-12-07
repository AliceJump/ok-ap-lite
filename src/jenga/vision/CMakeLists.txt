cmake_minimum_required(VERSION 3.24)
project(okap_vision LANGUAGES C CXX)

if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "okap-vision requires an x64 Windows toolchain")
endif()

# Build both optional DLLs against this tree. Only the map target links feature
# descriptors and geometric registration; the ordinary vision package keeps its current modules.
set(BUILD_LIST "core,imgproc,photo,flann,features2d,calib3d" CACHE STRING "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(OPENCV_PYTHON_SKIP_DETECTION ON CACHE BOOL "" FORCE)
set(BUILD_WITH_STATIC_CRT ON CACHE BOOL "" FORCE)
foreach(option IN ITEMS BUILD_DOCS BUILD_EXAMPLES BUILD_TESTS BUILD_PERF_TESTS
        BUILD_opencv_apps BUILD_JAVA BUILD_opencv_python_tests BUILD_PACKAGE
        WITH_IPP WITH_ITT WITH_OPENCL WITH_OPENCLAMDBLAS WITH_OPENCLAMDFFT
        WITH_ADE WITH_EIGEN WITH_LAPACK WITH_DIRECTX WITH_MSMF WITH_DSHOW
        WITH_FFMPEG WITH_GSTREAMER WITH_JPEG WITH_PNG WITH_TIFF WITH_OPENJPEG
        WITH_JASPER WITH_OPENEXR WITH_WEBP WITH_QUIRC WITH_VTK WITH_TBB
        CV_TRACE OPENCV_GENERATE_PKGCONFIG)
    set(${option} OFF CACHE BOOL "" FORCE)
endforeach()
set(CPU_BASELINE "SSE2" CACHE STRING "" FORCE)
set(CPU_DISPATCH "" CACHE STRING "" FORCE)
set(OPENCV_ENABLE_NONFREE OFF CACHE BOOL "" FORCE)
set(OPENCV_SKIP_PYTHON_LOADER ON CACHE BOOL "" FORCE)
set(OPENCV_DNN_OPENCL OFF CACHE BOOL "" FORCE)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(BUILD_ZLIB ON CACHE BOOL "" FORCE)

if(MINGW OR CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    add_compile_options(-Oz -ffunction-sections -fdata-sections)
elseif(MSVC)
    add_compile_options(/Gy /Gw)
endif()

add_subdirectory("${OKAP_OPENCV_SOURCE}" opencv EXCLUDE_FROM_ALL)
set(root "${CMAKE_CURRENT_SOURCE_DIR}/../../..")
add_library(okap_vision SHARED version.cpp)
# Each feature owns its C ABI exports. They share one copy of OpenCV.
file(GLOB feature_sources CONFIGURE_DEPENDS
    "${root}/src/jenga/vision/*_plugin.cpp"
    "${root}/src/daily/*_plugin.cpp")
target_sources(okap_vision PRIVATE ${feature_sources}
    "${root}/src/map/vision/registration.cpp"
    "${root}/src/map/vision/arrow.cpp"
    "${root}/src/route/vision/route_vision_plugin.cpp")
target_compile_features(okap_vision PRIVATE cxx_std_17)
target_compile_definitions(okap_vision PRIVATE OKAP_BUILD_MAP OKAP_BUILD_ROUTE NOMINMAX WIN32_LEAN_AND_MEAN)
target_include_directories(okap_vision PRIVATE
    "${root}/src" "${OKAP_GENERATED_INCLUDE}"
    "${OKAP_OPENCV_SOURCE}/3rdparty/zlib" "${CMAKE_BINARY_DIR}/opencv/3rdparty/zlib"
    "${OKAP_OPENCV_SOURCE}/modules/core/include" "${OKAP_OPENCV_SOURCE}/modules/imgproc/include"
    "${OKAP_OPENCV_SOURCE}/modules/photo/include"
    "${OKAP_OPENCV_SOURCE}/modules/features2d/include" "${OKAP_OPENCV_SOURCE}/modules/flann/include"
    "${OKAP_OPENCV_SOURCE}/modules/calib3d/include"
    "${CMAKE_BINARY_DIR}" "${CMAKE_BINARY_DIR}/opencv")
target_link_libraries(okap_vision PRIVATE opencv_calib3d opencv_features2d opencv_flann opencv_photo opencv_imgproc opencv_core zlib)
if(MINGW)
    target_link_options(okap_vision PRIVATE -static-libgcc -static-libstdc++ -Wl,--gc-sections -s)
elseif(MSVC)
    target_link_options(okap_vision PRIVATE /OPT:REF,ICF)
endif()
set_target_properties(okap_vision PROPERTIES PREFIX "" OUTPUT_NAME "okap-vision"
    RUNTIME_OUTPUT_DIRECTORY "${OKAP_OUTPUT_DIRECTORY}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${OKAP_OUTPUT_DIRECTORY}")

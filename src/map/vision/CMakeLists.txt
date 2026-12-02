# Map matching is a separate component; ordinary vision tasks only link core/imgproc/photo.
add_library(okap_map SHARED registration.cpp arrow.cpp)
target_compile_features(okap_map PRIVATE cxx_std_17)
target_compile_definitions(okap_map PRIVATE OKAP_BUILD_MAP NOMINMAX WIN32_LEAN_AND_MEAN)
target_include_directories(okap_map PRIVATE
    "${OKAP_OPENCV_SOURCE}/modules/core/include" "${OKAP_OPENCV_SOURCE}/modules/imgproc/include"
    "${OKAP_OPENCV_SOURCE}/modules/features2d/include" "${OKAP_OPENCV_SOURCE}/modules/flann/include"
    "${OKAP_OPENCV_SOURCE}/modules/calib3d/include" "${CMAKE_BINARY_DIR}" "${CMAKE_BINARY_DIR}/opencv")
target_link_libraries(okap_map PRIVATE opencv_calib3d opencv_features2d opencv_flann opencv_imgproc opencv_core)
if(MINGW)
    target_link_options(okap_map PRIVATE -static-libgcc -static-libstdc++ -Wl,--gc-sections -s)
endif()
set_target_properties(okap_map PROPERTIES PREFIX "" OUTPUT_NAME "okap-map"
    RUNTIME_OUTPUT_DIRECTORY "${OKAP_OUTPUT_DIRECTORY}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${OKAP_OUTPUT_DIRECTORY}")

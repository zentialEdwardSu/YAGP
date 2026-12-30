# Build this directory as a standalone consumer of the installed SDK.
cmake_minimum_required(VERSION 3.25)
project(YagpHost LANGUAGES C)
find_package(YAGP CONFIG REQUIRED)

add_executable(host_dll host.c ../app.manifest)
target_link_libraries(host_dll PRIVATE YAGP::shared)
add_custom_command(TARGET host_dll POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:YAGP::shared>" "$<TARGET_FILE_DIR:host_dll>"
    VERBATIM)

add_executable(host_static host.c ../app.manifest)
set_property(TARGET host_static PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
target_link_libraries(host_static PRIVATE YAGP::static)

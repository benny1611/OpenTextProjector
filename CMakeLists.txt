cmake_minimum_required(VERSION 3.21)

set(CMAKE_POLICY_VERSION_MINIMUM 3.5)

# Automatically bootstrap vcpkg if the toolchain file is provided
if(DEFINED ENV{VCPKG_ROOT} AND NOT DEFINED CMAKE_TOOLCHAIN_FILE)
    set(CMAKE_TOOLCHAIN_FILE "$ENV{VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake" CACHE STRING "")
endif()

project(OpenTextProjector C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Installed binaries look for bundled shared libraries next to themselves
# (must be set before the targets are created)
if(APPLE)
    set(CMAKE_INSTALL_RPATH "@executable_path")
elseif(UNIX)
    set(CMAKE_INSTALL_RPATH "$ORIGIN")
endif()

# ---------------------------------------------------------
# 1. DEPENDENCY MANAGEMENT (FetchContent & System Packages)
# ---------------------------------------------------------
include(FetchContent)

find_package(Threads REQUIRED)

# --- Graphics & Windowing ---
find_package(OpenGL REQUIRED)
find_package(glad CONFIG REQUIRED)
find_package(glfw3 CONFIG REQUIRED)
find_package(glm CONFIG REQUIRED)

# Fetch FreeType (Great for text rendering)
FetchContent_Declare(
    freetype
    GIT_REPOSITORY https://github.com/freetype/freetype.git
    GIT_TAG        VER-2-13-2
)
FetchContent_MakeAvailable(freetype)

# --- Original Dependencies (Poco & Bcrypt) ---
# Poco's Crypto/NetSSL modules need OpenSSL on every platform.
#   macOS (Homebrew): configure with -DOPENSSL_ROOT_DIR=$(brew --prefix openssl@3)
#   Linux: install libssl-dev (or use vcpkg)
find_package(OpenSSL REQUIRED)

FetchContent_Declare(
    poco
    GIT_REPOSITORY https://github.com/pocoproject/poco.git
    GIT_TAG        poco-1.13.3-release
)
set(ENABLE_TESTS OFF CACHE BOOL "Disable Poco tests" FORCE)
set(ENABLE_DATA_MYSQL OFF CACHE BOOL "Disable MySQL" FORCE)
set(ENABLE_DATA_ODBC OFF CACHE BOOL "Disable ODBC" FORCE)
set(ENABLE_DATA_POSTGRESQL OFF CACHE BOOL "Disable PostgreSQL" FORCE)
FetchContent_MakeAvailable(poco)

# Fetch Bcrypt.cpp sources but define it manually to avoid name collision with Windows bcrypt.dll
FetchContent_Declare(
    bcrypt_external
    GIT_REPOSITORY https://github.com/hilch/Bcrypt.cpp.git
    GIT_TAG        master
)

FetchContent_GetProperties(bcrypt_external)
if(NOT bcrypt_external_POPULATED)
    FetchContent_Populate(bcrypt_external)

    # Collect the source files manually
    file(GLOB BCRYPT_SOURCES
        "${bcrypt_external_SOURCE_DIR}/src/*.cpp"
        "${bcrypt_external_SOURCE_DIR}/src/*.c"
    )

    # Create a target with a safe, non-conflicting name
    add_library(bcrypt_cpp STATIC ${BCRYPT_SOURCES})
    target_include_directories(bcrypt_cpp PUBLIC "${bcrypt_external_SOURCE_DIR}/include")
endif()

# --- Media: FFmpeg (video playback + WebRTC streaming) ---
# Needs: libavformat, libavcodec, libswscale, libavutil.
#   vcpkg (all platforms): the FindFFMPEG module that vcpkg installs is used first, because it also
#                          pulls in the dependencies of static FFmpeg builds.
#   Fallback (no vcpkg):   pkg-config. apt: libavformat-dev libavcodec-dev libswscale-dev libavutil-dev,
#                          brew: ffmpeg pkg-config
set(OTP_FFMPEG_TARGET "")
find_package(FFMPEG QUIET)
if(FFMPEG_FOUND OR FFMPEG_LIBRARIES)
    message(STATUS "FFmpeg found via find_package(FFMPEG)")
else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(FFMPEG_PC REQUIRED IMPORTED_TARGET libavformat libavcodec libswscale libavutil)
    set(OTP_FFMPEG_TARGET PkgConfig::FFMPEG_PC)
    message(STATUS "FFmpeg found via pkg-config")
endif()

# Fetch libdatachannel
FetchContent_Declare(
    datachannel
    GIT_REPOSITORY https://github.com/paullouisageneau/libdatachannel.git
    GIT_TAG        v0.24.3
)
set(NO_WEBSOCKETS OFF CACHE BOOL "" FORCE)
set(NO_TESTS ON CACHE BOOL "" FORCE)
set(NO_EXAMPLES ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(datachannel)

# =========================================================
# 1.5. LOCAL IMGUI TARGET DEFINITION (OpenGL 2)
# =========================================================
set(IMGUI_DIR "${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/imgui")

add_library(imgui STATIC
    "${IMGUI_DIR}/imgui.cpp"
    "${IMGUI_DIR}/imgui_draw.cpp"
    "${IMGUI_DIR}/imgui_tables.cpp"
    "${IMGUI_DIR}/imgui_widgets.cpp"
    "${IMGUI_DIR}/backends/imgui_impl_glfw.cpp"
    "${IMGUI_DIR}/backends/imgui_impl_opengl2.cpp"
)

# PUBLIC includes make sure your main executable automatically
# finds headers like <imgui.h> when it links against 'imgui'
target_include_directories(imgui PUBLIC
    "${IMGUI_DIR}"
    "${IMGUI_DIR}/backends"
)

# ImGui backends rely on GLFW and OpenGL functionalities
target_link_libraries(imgui PRIVATE glfw OpenGL::GL)
if(APPLE)
    target_compile_definitions(imgui PRIVATE GL_SILENCE_DEPRECATION)
endif()


# ---------------------------------------------------------
# 2. EXECUTABLE & LINKING
# ---------------------------------------------------------
# CONFIGURE_DEPENDS: CMake re-scans on every build, so new files (VideoManager.cpp, ...) are picked up
# without having to re-run CMake by hand.
file(GLOB_RECURSE SRC_FILES CONFIGURE_DEPENDS "src/*.cpp" "src/*.h" "src/*.hpp")

source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}" FILES ${SRC_FILES})
add_executable(${PROJECT_NAME} ${SRC_FILES})

target_link_libraries(${PROJECT_NAME} PRIVATE
    # Core backend tools
    Poco::Foundation Poco::Net Poco::NetSSL Poco::Util Poco::Data Poco::DataSQLite Poco::Crypto Poco::JWT Poco::JSON
    bcrypt_cpp
    Threads::Threads

    # Graphics & Windowing & Fonts
    OpenGL::GL
    glfw
    freetype
    glad::glad
    imgui
    glm::glm

    # Media Streaming & WebRTC
    datachannel
)

if(OTP_FFMPEG_TARGET)
    target_link_libraries(${PROJECT_NAME} PRIVATE ${OTP_FFMPEG_TARGET})
else()
    target_include_directories(${PROJECT_NAME} PRIVATE ${FFMPEG_INCLUDE_DIRS})
    target_link_directories(${PROJECT_NAME} PRIVATE ${FFMPEG_LIBRARY_DIRS})
    target_link_libraries(${PROJECT_NAME} PRIVATE ${FFMPEG_LIBRARIES})
endif()

# Per-platform compiler settings
if(MSVC)
    # /utf-8: source and execution charset UTF-8 (the text renderer deals with UTF-8)
    # /MP: parallel compilation
    target_compile_options(${PROJECT_NAME} PRIVATE /utf-8 /MP)
    # NOMINMAX: windows.h must not define min/max macros (breaks std::min/std::max and Poco)
    target_compile_definitions(${PROJECT_NAME} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
elseif(APPLE)
    # The renderer uses the fixed-function OpenGL pipeline, which macOS flags as deprecated (it still works)
    target_compile_definitions(${PROJECT_NAME} PRIVATE GL_SILENCE_DEPRECATION)
endif()

# ---------------------------------------------------------
# DEVELOPMENT QUALITY OF LIFE & PACKAGING
# ---------------------------------------------------------
if(WIN32)
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "$<TARGET_RUNTIME_DLLS:${PROJECT_NAME}>"
        "$<TARGET_FILE_DIR:${PROJECT_NAME}>"
        COMMAND_EXPAND_LISTS
        COMMENT "Copying runtime DLLs to the build directory for local debugging..."
    )

    get_filename_component(OPENSSL_ROOT_DIR "${OPENSSL_INCLUDE_DIR}" DIRECTORY)
    set(OPENSSL_BIN_DIR "${OPENSSL_ROOT_DIR}/bin")
    if(EXISTS "${OPENSSL_BIN_DIR}")
        add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${OPENSSL_BIN_DIR}"
            "$<TARGET_FILE_DIR:${PROJECT_NAME}>"
            COMMENT "Force-copying OpenSSL DLLs to build directory..."
        )
    endif()
endif()

add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
    "${CMAKE_CURRENT_SOURCE_DIR}/OpenTextProjector.properties"
    "$<TARGET_FILE_DIR:${PROJECT_NAME}>/OpenTextProjector.properties"
    COMMENT "Copying properties file to build directory..."
)

# resources/ contains fonts/ and videos/ (create resources/videos/ and drop your video files in there)
add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
    "${CMAKE_CURRENT_SOURCE_DIR}/resources"
    "$<TARGET_FILE_DIR:${PROJECT_NAME}>/resources"
    COMMENT "Copying resources folder to build directory..."
)

# Bundle the shared libraries the program links against, but never the operating system's own
if(WIN32)
    set(OTP_DEP_EXCLUDES
        PRE_EXCLUDE_REGEXES "api-ms-.*" "ext-ms-.*"
        POST_EXCLUDE_REGEXES ".*[/\\\\]system32[/\\\\].*\\.dll")
elseif(APPLE)
    set(OTP_DEP_EXCLUDES POST_EXCLUDE_REGEXES "^/System/Library" "^/usr/lib")
else()
    set(OTP_DEP_EXCLUDES POST_EXCLUDE_REGEXES "^/lib" "^/usr/lib" "^/lib64")
endif()

install(TARGETS ${PROJECT_NAME}
    RUNTIME_DEPENDENCY_SET otp_runtime_deps
    RUNTIME DESTINATION bin
)
install(RUNTIME_DEPENDENCY_SET otp_runtime_deps
    ${OTP_DEP_EXCLUDES}
    LIBRARY DESTINATION bin
    RUNTIME DESTINATION bin
)
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/OpenTextProjector.properties" DESTINATION bin)
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/resources" DESTINATION bin)

# CPack Configurations
set(CPACK_PACKAGE_NAME "OpenTextProjector")
set(CPACK_PACKAGE_VENDOR "benny1611")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "A simple program to show text and video on screen remotely")
set(CPACK_PACKAGE_VERSION "0.0.1")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
set(CPACK_PACKAGE_EXECUTABLES "${PROJECT_NAME};Simple Text Projector")
set(CPACK_CREATE_DESKTOP_LINKS "${PROJECT_NAME}")

if(WIN32)
    set(CPACK_GENERATOR "NSIS")
    set(CPACK_NSIS_MODIFY_PATH ON)
elseif(APPLE)
    set(CPACK_GENERATOR "DragNDrop")
elseif(UNIX)
    set(CPACK_GENERATOR "DEB;RPM")
endif()

include(CPack)

if(MSVC)
    set_target_properties(${PROJECT_NAME} PROPERTIES
        VS_DEBUGGER_WORKING_DIRECTORY "$<TARGET_FILE_DIR:${PROJECT_NAME}>"
    )
endif()

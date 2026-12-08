include(FetchContent)

# libssh2: taken from the system or vcpkg when available, otherwise built from source
# (which needs the OpenSSL development files).
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(libssh2
    URL https://github.com/libssh2/libssh2/releases/download/libssh2-1.11.1/libssh2-1.11.1.tar.gz
    EXCLUDE_FROM_ALL
    FIND_PACKAGE_ARGS CONFIG
)
FetchContent_MakeAvailable(libssh2)

if(TARGET libssh2::libssh2)
    set(WINSSH_LIBSSH2 libssh2::libssh2)
elseif(TARGET libssh2::libssh2_static)
    set(WINSSH_LIBSSH2 libssh2::libssh2_static)
elseif(TARGET libssh2::libssh2_shared)
    set(WINSSH_LIBSSH2 libssh2::libssh2_shared)
else()
    set(WINSSH_LIBSSH2 libssh2_static)
endif()

add_library(winssh_core STATIC
    src/ssh/SshSession.cpp
    src/ssh/SshShell.cpp
    src/transfer/Operation.cpp
    src/transfer/Patch.cpp
    src/vfs/LocalFileSystem.cpp
    src/vfs/SftpFileSystem.cpp
)

target_include_directories(winssh_core PUBLIC include)
find_package(Threads REQUIRED) # worker threads of the copy operation
target_link_libraries(winssh_core PRIVATE ${WINSSH_LIBSSH2} PUBLIC Threads::Threads)
if(WIN32)
    target_link_libraries(winssh_core PRIVATE ws2_32)
endif()

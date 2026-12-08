include(FetchContent)
FetchContent_Declare(Catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2.git
    GIT_TAG v3.7.1
    GIT_SHALLOW ON
    FIND_PACKAGE_ARGS 3 CONFIG
)
FetchContent_MakeAvailable(Catch2)
if(catch2_SOURCE_DIR)
    list(APPEND CMAKE_MODULE_PATH ${catch2_SOURCE_DIR}/extras)
endif()

add_executable(winssh_tests
    copy_test.cpp
    local_fs_test.cpp
    patch_test.cpp
    sftp_integration_test.cpp
)
target_link_libraries(winssh_tests PRIVATE winssh_core Catch2::Catch2WithMain)

include(Catch)
catch_discover_tests(winssh_tests)

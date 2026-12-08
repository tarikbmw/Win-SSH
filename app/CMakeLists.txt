find_package(Qt6 6.4 REQUIRED COMPONENTS Widgets Concurrent)

# Xcode 26 no longer has the AGL framework, but Qt before 6.9.2 still links
# it: when Qt cannot find AGL it falls back to the literal "-framework AGL",
# and the link fails with "ld: framework 'AGL' not found". Nothing uses AGL,
# so drop that fallback. With an older Xcode Qt links AGL by its full path
# and this changes nothing.
if(APPLE AND TARGET WrapOpenGL::WrapOpenGL)
    get_target_property(WINSSH_GL_LIBS WrapOpenGL::WrapOpenGL INTERFACE_LINK_LIBRARIES)
    if(WINSSH_GL_LIBS)
        list(REMOVE_ITEM WINSSH_GL_LIBS "-framework AGL")
        set_target_properties(WrapOpenGL::WrapOpenGL PROPERTIES
            INTERFACE_LINK_LIBRARIES "${WINSSH_GL_LIBS}")
    endif()
endif()

qt_standard_project_setup()

# libvterm does the terminal emulation. Its release archive has no CMake
# files, so the library is built here from its sources.
include(FetchContent)
FetchContent_Declare(libvterm
    URL https://www.leonerd.org.uk/code/libvterm/libvterm-0.3.3.tar.gz
    URL_HASH SHA256=09156f43dd2128bd347cbeebe50d9a571d32c64e0cf18d211197946aff7226e0
)
FetchContent_MakeAvailable(libvterm)
file(GLOB VTERM_SOURCES ${libvterm_SOURCE_DIR}/src/*.c)
add_library(vterm STATIC ${VTERM_SOURCES})
target_include_directories(vterm PUBLIC ${libvterm_SOURCE_DIR}/include PRIVATE ${libvterm_SOURCE_DIR}/src)
set_target_properties(vterm PROPERTIES C_STANDARD 99 AUTOMOC OFF)
target_compile_options(vterm PRIVATE $<IF:$<C_COMPILER_ID:MSVC>,/w,-w>) # third-party code: no warnings

qt_add_executable(winssh WIN32 MACOSX_BUNDLE
    main.cpp
    AppSettings.cpp
    AppSettings.h
    FileListModel.cpp
    FileListModel.h
    Language.cpp
    Language.h
    FileOperation.cpp
    FileOperation.h
    FilePanel.cpp
    FilePanel.h
    MainWindow.cpp
    MainWindow.h
    OperationDialog.cpp
    OperationDialog.h
    OperationsPanel.cpp
    OperationsPanel.h
    OperationText.cpp
    OperationText.h
    Profile.h
    ProfileEditDialog.cpp
    ProfileEditDialog.h
    ProfileManagerDialog.cpp
    ProfileManagerDialog.h
    ProfileStore.cpp
    ProfileStore.h
    RemoteConnection.cpp
    RemoteConnection.h
    RemoteEditor.cpp
    RemoteEditor.h
    SettingsDialog.cpp
    SettingsDialog.h
    TerminalWidget.cpp
    TerminalWidget.h
)

# Window, taskbar and Alt+Tab icon, embedded in the program.
# The language packs (resources/lang/*.json) are embedded too.
qt_add_resources(winssh "resources" PREFIX "/" BASE resources FILES
    resources/winssh.png
    resources/lang/en.json
)
# Icon of the .exe file itself, as shown in Windows Explorer.
if(WIN32)
    target_sources(winssh PRIVATE resources/winssh.rc)
endif()

# macOS: the program is the bundle WinSSH.app. Its Finder and Dock icon
# (winssh.icns) is made from winssh.png with the tools that come with macOS.
if(APPLE)
    set(WINSSH_ICONSET ${CMAKE_CURRENT_BINARY_DIR}/winssh.iconset)
    set(WINSSH_ICNS ${CMAKE_CURRENT_BINARY_DIR}/winssh.icns)
    set(WINSSH_PNG ${CMAKE_CURRENT_SOURCE_DIR}/resources/winssh.png)
    set(ICON_COMMANDS)
    foreach(entry 16:16x16 32:16x16@2x 32:32x32 64:32x32@2x 128:128x128 256:128x128@2x
                  256:256x256 512:256x256@2x 512:512x512)
        string(REPLACE ":" ";" entry ${entry})
        list(GET entry 0 pixels)
        list(GET entry 1 name)
        list(APPEND ICON_COMMANDS COMMAND sips -s format png -z ${pixels} ${pixels} ${WINSSH_PNG}
                                         --out ${WINSSH_ICONSET}/icon_${name}.png)
    endforeach()
    add_custom_command(OUTPUT ${WINSSH_ICNS}
        COMMAND ${CMAKE_COMMAND} -E rm -rf ${WINSSH_ICONSET}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${WINSSH_ICONSET}
        ${ICON_COMMANDS}
        COMMAND iconutil -c icns ${WINSSH_ICONSET} -o ${WINSSH_ICNS}
        DEPENDS ${WINSSH_PNG}
        COMMENT "Making winssh.icns"
        VERBATIM
    )
    target_sources(winssh PRIVATE ${WINSSH_ICNS})
    set_source_files_properties(${WINSSH_ICNS} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    set_target_properties(winssh PROPERTIES
        OUTPUT_NAME WinSSH
        MACOSX_BUNDLE_BUNDLE_NAME "WinSSH"
        MACOSX_BUNDLE_GUI_IDENTIFIER "com.bitstore.winssh"
        MACOSX_BUNDLE_ICON_FILE winssh.icns
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
        MACOSX_BUNDLE_COPYRIGHT "Bitstore"
    )
endif()

target_link_libraries(winssh PRIVATE winssh_core vterm Qt6::Widgets Qt6::Concurrent)
target_compile_definitions(winssh PRIVATE WINSSH_VERSION="${PROJECT_VERSION}")

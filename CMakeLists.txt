cmake_minimum_required(VERSION 4.2)

include(common/cmake/prepare.cmake)

project(
    reamculive
    VERSION ${_version}
    LANGUAGES
        C
        CXX
)

set(TESTS_WITHOUT_MAIN ON)
include(common/cmake/reaper-plugin.cmake)

if(WIN32)
    # WDL's UTF-8 versions of the Windows text functions
    add_library(win32_utf8 STATIC "${WDL_DIR}/win32_utf8.c")
    target_link_libraries(win32_utf8 PRIVATE WDL::WDL)
    target_link_libraries(${PROJECT_NAME}_lib PRIVATE win32_utf8)
endif()

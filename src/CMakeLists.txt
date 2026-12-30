file(GLOB_RECURSE SOURCES CONFIGURE_DEPENDS "*.cpp")
list(FILTER SOURCES EXCLUDE REGEX "_test\\.cpp$|/testing/")
list(REMOVE_ITEM SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/main.cpp")

target_sources(${PROJECT_NAME}_lib PRIVATE ${SOURCES})
target_sources(${PROJECT_NAME} PRIVATE main.cpp)
if(WIN32)
    # WDL's UTF-8 versions of the Windows text functions
    add_library(win32_utf8 STATIC "${WDL_DIR}/win32_utf8.c")
    target_link_libraries(win32_utf8 PRIVATE WDL::WDL)
    target_link_libraries(${PROJECT_NAME}_lib PRIVATE win32_utf8)
    target_sources(${PROJECT_NAME} PRIVATE res.rc)
endif()

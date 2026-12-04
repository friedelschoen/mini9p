cmake_minimum_required(VERSION 3.20)

project(mini9p LANGUAGES C)

include(CTest)

option(MINI9P_WERROR "Treat mini9p warnings as errors" ON)
option(MINI9P_TEST_ON_BUILD "Run tests as part of the default build" ON)
option(MINI9P_BUILD_EXAMPLES "Build mini9p examples" ON)
option(MINI9P_BUILD_DOCS "Build mini9p docs" ON)

add_library(mini9p
    mini9p.c 
    mini9p-pool.c
    mini9p-request.c
    mini9p-response.c
    mini9p-vfs.c
)

target_include_directories(mini9p
    PUBLIC include/
)

target_compile_options(mini9p PRIVATE
    -Wall
    -Wextra
    -Wpedantic
)

set_property(TARGET mini9p PROPERTY C_STANDARD 99)

if(MINI9P_WERROR)
    target_compile_options(mini9p PRIVATE -Werror)
endif()

add_library(mini9p::mini9p ALIAS mini9p)

if(BUILD_TESTING)
    add_subdirectory(tests)

    if(MINI9P_TEST_ON_BUILD)
        add_custom_target(check ALL
            COMMAND ${CMAKE_CTEST_COMMAND} --output-on-failure
            DEPENDS mini9p_tests
            WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
            USES_TERMINAL
        )
    endif()
endif()

if(MINI9P_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()

if(MINI9P_BUILD_DOCS)
    add_subdirectory(docs)
endif()

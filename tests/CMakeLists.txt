find_package(PkgConfig REQUIRED)
pkg_check_modules(CHECK REQUIRED IMPORTED_TARGET check)

add_custom_target(mini9p_tests)

function(add_mini9p_test name)
    add_executable(test_${name}
        ${ARGN}
    )

    target_link_libraries(test_${name} PRIVATE
        mini9p
        PkgConfig::CHECK
    )

    add_test(
        NAME ${name}
        COMMAND test_${name}
    )

    add_dependencies(mini9p_tests test_${name})
endfunction()

add_mini9p_test(basic test_basic.c)
add_mini9p_test(async test_async.c)

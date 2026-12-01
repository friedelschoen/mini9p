add_custom_target(mini9p_examples)

function(add_mini9p_example name)
    add_executable(example_${name}
        ${ARGN}
    )

    target_link_libraries(example_${name} PRIVATE
        mini9p
    )

    add_dependencies(mini9p_examples
        example_${name}
    )
endfunction()

add_mini9p_example(server server.c)


test_src = declare_dependency(
    sources: ['../inventory_event_handler.cpp', '../inventory_request.cpp'],
)

tests = ['inventory_event_handler_test', 'inventory_request_test']

foreach t : tests
    test(
        t,
        executable(
            t.underscorify(),
            t + '.cpp',
            implicit_include_directories: false,
            dependencies: [
                gtest,
                libpldm_dep,
                phosphor_logging_dep,
                sdbusplus,
                test_src,
            ],
        ),
        workdir: meson.current_source_dir(),
    )
endforeach

test_src = declare_dependency(sources: ['../inventory_event_handler.cpp'])

tests = ['inventory_event_handler_test']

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
                test_src,
            ],
        ),
        workdir: meson.current_source_dir(),
    )
endforeach

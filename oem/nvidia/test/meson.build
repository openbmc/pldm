oem_nvidia_tests = ['diag_data_test', 'diag_event_test']

foreach t : oem_nvidia_tests
    test(
        t,
        executable(
            t.underscorify(),
            t + '.cpp',
            '../diag_data.cpp',
            '../diag_event.cpp',
            implicit_include_directories: false,
            include_directories: include_directories('../../..'),
            dependencies: [gtest, gmock] + deps,
        ),
        workdir: meson.current_source_dir(),
    )
endforeach

oem_nvidia_tests = {
    'diag_collector_test': [
        '../diag_collector.cpp',
        '../diag_data.cpp',
        '../diag_event.cpp',
        '../../../platform-mc/state_effecter.cpp',
        '../../../platform-mc/state_set.cpp',
    ],
    'diag_data_test': ['../diag_data.cpp'],
    'diag_event_test': ['../diag_event.cpp'],
}

foreach t, sources : oem_nvidia_tests
    test(
        t,
        executable(
            t.underscorify(),
            t + '.cpp',
            sources,
            implicit_include_directories: false,
            include_directories: include_directories('../../..'),
            dependencies: [gtest, gmock] + deps,
        ),
        workdir: meson.current_source_dir(),
    )
endforeach

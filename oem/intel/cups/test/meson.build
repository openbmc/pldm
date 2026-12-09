cups_test_inc = include_directories('../../../..')

test(
    'cups_ut',
    executable(
        'cups_ut',
        files(
            'moving_average_test.cpp',
            'sensor_types_test.cpp',
        ),
        implicit_include_directories: false,
        include_directories: cups_test_inc,
        dependencies: [
            gtest,
        ],
    ),
    workdir: meson.current_source_dir(),
)

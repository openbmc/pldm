cups_test_inc = include_directories('../../../..')

test(
    'cups_ut',
    executable(
        'cups_ut',
        files(
            'cups_aggregator_test.cpp',
            'metrics_test.cpp',
            'moving_average_test.cpp',
            'sensor_types_test.cpp',
            '../cups_aggregator.cpp',
        ),
        implicit_include_directories: false,
        include_directories: cups_test_inc,
        dependencies: [
            gtest,
        ],
    ),
    workdir: meson.current_source_dir(),
)

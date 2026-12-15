test_src = declare_dependency(
    sources: [
        '../inventory_event_handler.cpp',
        '../inventory_request.cpp',
        '../memory_inventory.cpp',
        '../processor_inventory.cpp',
    ],
)

tests = [
    'inventory_event_handler_test',
    'inventory_request_test',
    'memory_inventory_test',
    'processor_inventory_test',
]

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
                nlohmann_json_dep,
                phosphor_dbus_interfaces,
                phosphor_logging_dep,
                sdbusplus,
                test_src,
            ],
        ),
        workdir: meson.current_source_dir(),
    )
endforeach

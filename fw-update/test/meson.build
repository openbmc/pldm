test_deps = [
    gmock,
    gtest,
    libpldm_dep,
    libpldmutils,
    nlohmann_json_dep,
    phosphor_dbus_interfaces,
    phosphor_logging_dep,
    sdbusplus,
    sdeventplus,
]

fw_update_test_lib = static_library(
    'fw_update_test_common',
    fw_update_sources,
    implicit_include_directories: false,
    include_directories: '../../pldmd',
    dependencies: test_deps,
)
test_deps += declare_dependency(link_whole: fw_update_test_lib)

tests = [
    'inventory_manager_test',
    'inventory_refresh_test',
    'aggregate_update_test',
    'package_parser_test',
    'device_updater_test',
    'update_manager_test',
    'device_updater_flow_test',
    'firmware_inventory_manager_test',
    'firmware_inventory_test',
    'condition_collector_test',
    'systemd_interface_test',
    'item_update_manager_test',
    'package_intake_test',
]

foreach t : tests
    test(
        t,
        executable(
            t.underscorify(),
            t + '.cpp',
            cpp_args: t in [
                'device_updater_flow_test',
                'inventory_refresh_test',
                'aggregate_update_test',
            ] ? [
                '-fno-access-control',
            ] : [],
            link_args: t == 'device_updater_flow_test' ? [
                '-Wl,--wrap=sd_event_source_set_time',
            ] : [],
            implicit_include_directories: false,
            include_directories: '../../pldmd',
            dependencies: test_deps,
        ),
        workdir: meson.current_source_dir(),
    )
endforeach

# Claims the xyz.openbmc_project.Logging name to stand in for the logging
# service, so it cannot run alongside a test that commits events of its own.
test(
    'events_test',
    executable(
        'events_test',
        'events_test.cpp',
        cpp_args: ['-fno-access-control'],
        implicit_include_directories: false,
        include_directories: '../../pldmd',
        dependencies: test_deps,
    ),
    workdir: meson.current_source_dir(),
    is_parallel: false,
)

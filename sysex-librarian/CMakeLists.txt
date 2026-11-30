cmake_minimum_required(VERSION 3.24)
project(PulpSysexLibrarian LANGUAGES CXX)

find_package(Pulp CONFIG REQUIRED COMPONENTS midi)

add_executable(pulp-sysex-inspect main.cpp microkorg_transfer.cpp)
target_compile_features(pulp-sysex-inspect PRIVATE cxx_std_20)
target_link_libraries(pulp-sysex-inspect PRIVATE Pulp::midi)

include(GNUInstallDirs)
install(TARGETS pulp-sysex-inspect RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")

include(CTest)
if(BUILD_TESTING)
    find_package(Python3 3.7 REQUIRED COMPONENTS Interpreter)
    add_executable(pulp-sysex-capture-gate-test test_capture_gate.cpp)
    target_compile_features(pulp-sysex-capture-gate-test PRIVATE cxx_std_20)
    add_test(NAME sysex-capture-overlap COMMAND pulp-sysex-capture-gate-test)
    set(capture_fixtures)
    if(CMAKE_SYSTEM_NAME MATCHES "^(Darwin|Linux)$")
        foreach(framing IN ITEMS payload framed)
            add_executable(pulp-sysex-capture-${framing}-fixture
                main.cpp microkorg_transfer.cpp test_capture_input.cpp)
            target_compile_features(pulp-sysex-capture-${framing}-fixture PRIVATE cxx_std_20)
            target_link_libraries(pulp-sysex-capture-${framing}-fixture PRIVATE Pulp::midi)
            target_compile_definitions(pulp-sysex-capture-${framing}-fixture
                PRIVATE PULP_SYSEX_TRANSFER_FIXTURE)
            if(framing STREQUAL "framed")
                target_compile_definitions(pulp-sysex-capture-${framing}-fixture
                    PRIVATE PULP_SYSEX_FIXTURE_FRAMED)
                if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
                    target_compile_definitions(pulp-sysex-capture-${framing}-fixture
                        PRIVATE PULP_SYSEX_TEST_FRAMED_INPUT)
                endif()
            elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
                target_compile_definitions(pulp-sysex-capture-${framing}-fixture
                    PRIVATE PULP_SYSEX_TEST_PAYLOAD_INPUT)
            endif()
            list(APPEND capture_fixtures "$<TARGET_FILE:pulp-sysex-capture-${framing}-fixture>")
        endforeach()
    endif()
    add_test(NAME sysex-dump-inspector
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test_inspector.py"
            "$<TARGET_FILE:pulp-sysex-inspect>" ${capture_fixtures})
    set_tests_properties(sysex-dump-inspector PROPERTIES LABELS "examples;installed-sdk;midi")
    if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
        add_library(pulp-sysex-interrupt-staging SHARED test_interrupt_staging.cpp)
        add_test(NAME sysex-interrupt-staging
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test_inspector.py"
                --interrupt-staging "$<TARGET_FILE:pulp-sysex-capture-payload-fixture>"
                "$<TARGET_FILE:pulp-sysex-interrupt-staging>")
        add_executable(pulp-sysex-coremidi-peer test_microkorg_coremidi.cpp)
        target_compile_features(pulp-sysex-coremidi-peer PRIVATE cxx_std_20)
        target_compile_options(pulp-sysex-coremidi-peer PRIVATE -fblocks)
        target_link_libraries(pulp-sysex-coremidi-peer PRIVATE
            "-framework CoreMIDI" "-framework CoreFoundation")
        add_test(NAME sysex-microkorg-virtual-coremidi
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test_microkorg_coremidi.py"
                "$<TARGET_FILE:pulp-sysex-inspect>" "$<TARGET_FILE:pulp-sysex-coremidi-peer>")
        set_tests_properties(sysex-microkorg-virtual-coremidi PROPERTIES
            LABELS "examples;installed-sdk;midi;virtual-coremidi" TIMEOUT 120)
    endif()
endif()

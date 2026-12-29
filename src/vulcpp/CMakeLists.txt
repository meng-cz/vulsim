add_library(vulcpp_to_vulir STATIC
    ../cppparse/macro_entries.cpp ../cppparse/scanning.cpp
    common.cpp convert.cpp declaration_args.cpp discovery.cpp ir_fields.cpp
    module_parser.cpp pipeline_reader.cpp reader.cpp test_parser.cpp)
target_link_libraries(vulcpp_to_vulir PUBLIC vulir_document)
target_include_directories(vulcpp_to_vulir PRIVATE ../../third_party)

add_executable(vulcpp2ir ../../tools/vulcpp2ir.cpp)
target_link_libraries(vulcpp2ir PRIVATE vulcpp_to_vulir)
target_include_directories(vulcpp2ir PRIVATE ../../third_party)
set_target_properties(vulcpp2ir PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")

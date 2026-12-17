set(SC_TEST_LINK_LIBRARIES sc-archive)

add_sc_test(codecs LABELS unit)
add_sc_test(zip LABELS unit)
add_sc_test(tar LABELS unit)
add_sc_test(compound LABELS unit)
target_compile_definitions(test-compound PRIVATE SC_ARCHIVE_TEST_RESOURCE="${CMAKE_CURRENT_SOURCE_DIR}/resource")

configure_lit_site_cfg(
  ${CMAKE_CURRENT_SOURCE_DIR}/lit.site.cfg.py.in
  ${CMAKE_CURRENT_BINARY_DIR}/lit.site.cfg.py
  MAIN_CONFIG
  ${CMAKE_CURRENT_SOURCE_DIR}/lit.cfg.py
)

# Rebuild the plugin before running the tests.
set(COMPALGO_TEST_DEPENDS CompAlgo)

add_lit_testsuite(check-compalgo "Running the CompAlgo regression tests"
  ${CMAKE_CURRENT_BINARY_DIR}
  DEPENDS ${COMPALGO_TEST_DEPENDS}
)
set_target_properties(check-compalgo PROPERTIES FOLDER "Tests")

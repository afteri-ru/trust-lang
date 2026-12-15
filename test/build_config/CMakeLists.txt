# test/build_config/CMakeLists.txt
# Конфигурационные хелперы сборки (детекция ccache, per-test guard, heavy-phase gate): их поведение —
# часть контракта сборки, поэтому проверяется поведенческим тестом, а не формальным поиском по тексту
# (AGENTS.md §15/§16).

trust_add_test_suite(build_config_tests
    TIMEOUT 120
    LABELS build
    COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/selftest.sh
        ${CMAKE_SOURCE_DIR}
        ${CMAKE_COMMAND}
        ${TRUST_TEST_GUARD}
        ${CMAKE_BINARY_DIR}/cmake/prune_plugin_artifacts.cmake
)
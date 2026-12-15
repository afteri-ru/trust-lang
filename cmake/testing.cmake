# cmake/testing.cmake
# Тестовые данные, регистрация CTest-суитов, запуск нативной lit-цели, структурные гейты среды
# сборки и агрегирующие цели test-binaries/run_tests. Вызывается ПОСЛЕ подключения компонентов.

# -- Общие пути для тестовых данных --
# Определены здесь (до test-поддиректорий), чтобы быть доступными во всех test/CMakeLists.txt
set(TEST_DATA_DIR "${CMAKE_BINARY_DIR}/test_data" CACHE INTERNAL "Test data directory")
set(TEST_SRC      "${CMAKE_SOURCE_DIR}/test/unit/debug/simple_example.src" CACHE INTERNAL "Trust source file")
set(TEST_CPP      "${TEST_DATA_DIR}/.trust/simple_example.cpp" CACHE INTERNAL "Transpiled C++ file")
set(TEST_MAP      "${TEST_DATA_DIR}/.trust/simple_example.map" CACHE INTERNAL "Source map file")
set(TEST_BINARY   "${TEST_DATA_DIR}/simple_example" CACHE INTERNAL "Compiled ELF binary")

# TEMPORARY switch for large architecture refactors (AGENTS.md §10.1, "test isolation").
# Default OFF → tests always build and run. While ON, test suites are excluded from the build;
# the switch MUST be flipped back OFF before the stage completes.
option(TRUST_REFACTOR_SKIP_TESTS "TEMPORARY: exclude test suites from the build during a large architecture refactor" OFF)

if(NOT TRUST_REFACTOR_SKIP_TESTS)
    # -- Enable CTest (must precede add_test in the test subdirectories) --
    enable_testing()

    if(TRUST_BUILD_IMPORT_TOOL)
        add_subdirectory(test/trust_import)
    endif()

    # -- Unit tests --
    add_subdirectory(test/unit)

    # -- LIT tests --
    add_subdirectory(test/lit)

    # -- Link-guard: syntax/ast/session не зависят от module_loader --
    add_subdirectory(test/guards)

    # -- Структурные гейты среды сборки: раскладка, границы компонент, зависимости, публичный API --
    # Проверки архитектурных требований в систему сборки не входят (AGENTS.md §16) — они выполняются тестами.
    # Обвязка — cmake/guard_common.cmake, регистрация — cmake/guard_register.cmake.
    include(${CMAKE_SOURCE_DIR}/cmake/guard_register.cmake)

    # Зависимости кода и граница компонентов обеспечиваются ФИЗИЧЕСКИ (cmake/header_view.cmake):
    # включение чужого internal-заголовка или необъявленной депы — ошибка компиляции, поэтому
    # строковые гейты component_deps_guard/internal_boundary_guard удалены.

    # Публичный API компонента = только объявленные в манифесте заголовки корня; каждый подкаталог
    # классифицирован. (Проверка «заголовок используется снаружи» удалена как гигиеническая: связь
    # компонентов физическая — см. cmake/header_view.cmake.)
    trust_add_guard(public_api_guard cmake/check_public_api.cmake FIXTURE test/guards/fixture_public_api)

    # Раскладка подкаталогов: реализация вне корня src/<component>/ (кроме одно-TU компонентов),
    # каждый подкаталог объявлен (INTERNAL_DIRS/PUBLIC_DIRS), корень компонента не публикуется.
    trust_add_guard(subdir_layout_guard cmake/check_subdir_layout.cmake FIXTURE test/guards/fixture_subdir_layout)

    # Вид компонента (KIND) согласован с объявлением; *.cppm не лежат вне компонента;
    # PUBLIC_COMPILE_OPTIONS не ослабляет диагностику (среда сборки, AGENTS.md §16).
    trust_add_guard(component_kind_guard cmake/check_component_kind.cmake FIXTURE test/guards/fixture_component_kind)

    # Хуки (.clinerules/hooks): классы правил PreToolUse (блокировка/информирование) и запись tasklog.
    trust_add_test_suite(hooks_selftest
        TIMEOUT 120
        LABELS hooks
        COMMAND bash ${CMAKE_SOURCE_DIR}/test/hooks/selftest.sh
    )

    # Обёртка сборки: файлы статуса именованного сеанса — только в подкаталоге каталога сборки.
    add_subdirectory(test/build_status)

    # Конфигурационные хелперы сборки: контракт детекции ccache (предупреждение при отсутствии).
    add_subdirectory(test/build_config)

    # -- VSCode extension tests --
    add_subdirectory(test/vscode)

    # -- Examples (после unit/lit/vscode) --
    # examples/ contains standalone programs (run/pause individually, e.g. for
    # debugging) - NOT lit tests. Each is run one-by-one via `trustc --run`.
    # Registered here (after unit/lit/vscode) and gated by the `examples_deps` fixture.
    add_subdirectory(test/examples)

    # -- Playground integration (после examples) --
    # Реальная цепочка server→worker→lsp→worker→server. Запускается только после
    # examples_tests (фикстура integration_deps).
    add_subdirectory(test/integration)

    # -- Distribution archive / Debian package tests (see test/package/CMakeLists.txt) --
    # Registered in the LAST test subdirectory, so their CTest numbers are the final ones
    # (after integration_tests). They still run only after the unit/lit/vscode suites pass
    # (FIXTURES_REQUIRED package_deps).
    # Built and tested ONLY when TRUST_BUILD_PACKAGE=ON (see cmake/package.cmake).
    if(TRUST_BUILD_PACKAGE)
        add_subdirectory(test/package)
    endif()

    # -- Top-level test targets (определяются ПОСЛЕ всех add_subdirectory, чтобы DEPENDS
    # на все тестовые/плейграунд target'ы были валидны) --
    # Список тестовых бинарников - ЕДИНСТВЕННОЕ место определения зависимостей тестов.
    # Задачи редактора (VSCode tasks.json) ссылаются ТОЛЬКО на готовые target'ы
    # (test-binaries / run_tests), а НЕ перечисляют бинарники вручную.
    # trust-dap НЕ входит в сборку тестов (собирается отдельно и только при TRUST_BUILD_DAP=ON).
    set(_run_tests_targets unit_tests trustc trust-lsp trust-playground integration generate_lit_cfg_py)
    if(TRUST_BUILD_IMPORT_TOOL AND TARGET trust-import AND TARGET trust_import_tests)
        list(APPEND _run_tests_targets trust-import trust_import_tests)
    endif()

    # The standard library package and all registered provider packages must exist before
    # anything that runs the pipeline (LSP, playground, unit tests, integration harness).
    add_dependencies(unit_tests trust_packages)
    add_dependencies(integration trust_packages)

    # Только сборка тестовых бинарников (без запуска ctest).
    # Обычная агрегирующая цель: сборка идёт ОДНИМ вызовом cmake --build, поэтому политика
    # параллелизма (cmake/parallelism.cmake) применяется ровно один раз — в обёртке trust-build.sh.
    add_custom_target(test-binaries
        DEPENDS ${_run_tests_targets}
        COMMENT "Test binaries (unit/lit/vscode/integration), no ctest"
    )

    # Плагин `tensor` (always built) входит в `all`, но НЕ в линк-замыкание тестовых бинарников.
    # Лит-тест codegen/tensor/run.src загружает его В РАНТАЙМ «рядом с trustc» (runtime locator).
    # Без явной зависимости сборка только test-binaries после clean дала бы missing plugin.
    if(TARGET tensor)
        add_dependencies(test-binaries tensor)
    endif()

    # Собирает тестовые бинарники и запускает ВСЕ проверки: CTest-суиты (unit/lit-гейты/vscode/
    # examples/integration), затем НАТИВНУЮ lit-цель `lit_tests` (единственный способ запуска lit —
    # живой вывод). `--no-tests=error`: пустой набор — FAIL, а не «ложно зелёный» прогон.
    add_custom_target(run_tests
        COMMAND ${CMAKE_CTEST_COMMAND} --test-dir ${CMAKE_BINARY_DIR} --output-on-failure --no-tests=error -j ${TRUST_TEST_JOBS_EFFECTIVE}
        COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --target lit_tests
        DEPENDS test-binaries
        USES_TERMINAL
        COMMENT "Build test binaries, then run CTest suites and the native lit run"
    )
else()
    message(STATUS "TRUST_REFACTOR_SKIP_TESTS=ON: test suites are excluded from the build (temporary — architecture refactor)")
endif()
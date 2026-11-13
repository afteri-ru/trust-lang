# include/stdlib/CMakeLists.txt
# Standard library container: `stdlib_lib` (header-only interface) plus the core and
# provider packages in subdirectories. `include/stdlib` itself is NOT a package: each
# package is a directory with its own trust.toml (`core/`, `tensor/`).
# The packages are added by the root CMakeLists.txt after the `trust` target exists.

trust_component(stdlib
    KIND package_container
    INTERFACE
    PUBLIC_DIRS core tensor
    LINK_PUBLIC trust_include_dirs
)

# stdlib — КОНТЕЙНЕР стандартной библиотеки: пакеты (`core/`, `tensor/`) регистрируются
# ВЛАДЕЛЬЦЕМ (здесь), а не корневым CMakeLists.txt: корень не знает внутренностей stdlib.
# Порядок безопасен: цель `trust` создана до подключения компонентов; каждый пакет сам
# регистрирует свой target в TRUST_PACKAGE_TARGETS.
add_subdirectory(core)
add_subdirectory(tensor)

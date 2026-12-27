# include/stdlib/CMakeLists.txt
# Standard library container: `stdlib_lib` (header-only interface) plus the core and
# provider packages in subdirectories. `include/stdlib` itself is NOT a package: each
# package is a directory with its own trust.toml (`core/`, `tensor/`).
# The packages are added by the root CMakeLists.txt after the `trustc` target exists.

trust_component(stdlib
    KIND package_container
    INTERFACE
    PUBLIC_DIRS core
    LINK_PUBLIC trust_contract_include_dirs
)

# stdlib — КОНТЕЙНЕР стандартной библиотеки: пакет `core/` (`stdlib.trust`, включает и модуль tensor)
# регистрируется ВЛАДЕЛЬЦЕМ (здесь), а не корневым CMakeLists.txt.
add_subdirectory(core)

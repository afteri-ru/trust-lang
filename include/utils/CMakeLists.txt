# include/utils/CMakeLists.txt
# Utils - общие вспомогательные утилиты (единственный источник `FAULT`/`EXPECT`, пул строк,
# debug-трассировка; реализация сгруппирована по internal-подкаталогам io/proc/digest/strings/trace).

trust_component(utils
    # Публичная поверхность toolkit'а: эти каталоги тянут ПУБЛИЧНЫЕ заголовки (utils.hpp, strings.hpp,
    # import_masks.hpp), поэтому они публичны по факту; digest/ice — реализация (src-only).
    PUBLIC_DIRS io proc strings trace
    INTERNAL_DIRS digest ice
    PUBLIC_HEADERS
        utils.hpp error.hpp ice.hpp hash.hpp build_record.hpp string_interner.hpp import_masks.hpp partial_switch.hpp
        dynamic_library.hpp
        string_view_hash.hpp strings.hpp operator_spelling.hpp graph.hpp
    SOURCES
        proc/cache.cpp proc/backtrace.cpp proc/elf.cpp proc/time.cpp
        io/io.cpp io/file_io.cpp io/zstd_compress.cpp
        digest/hash.cpp ice/ice.cpp
    LINK_PUBLIC PkgConfig::ZSTD trust_contract_include_dirs
    LINK_PRIVATE trust_llvm_dirs LLVMSupport
)

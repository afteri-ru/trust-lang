#pragma once

// ЕДИНСТВЕННЫЙ источник предопределённых макросов (@_..._ и др.), разделённый по природе
// на ДВЕ категории:
//   - TRUST_VALUE_MACROS   - «значение-макросы»: фиксированные значения, вычислимые на парсере
//                            (версия, FILE/LINE/DATE/TIME/COUNTER/MD5/TIMESTAMP, ROOT_DIR).
//                            Раскрываются на парсере, в т.ч. внутри {% %}.
//   - TRUST_CONTEXT_MACROS - «контекст-макросы» (информация анализатора): имена/значения, зависящие
//                            от контекста функции/пространства имён/класса/модуля. Проходят через
//                            парсер транзитными маркерами (MACRO_CONTEXT/NAMESPACE/NAME/MODULE) и
//                            разрешаются на этапе анализатора (NameResolutionPass); часть
//                            (@_MODULE_NAME_) статически вычислима на парсере.
// Прагмы (директивы/опции парсера) - отдельный список TRUST_PRAGMA_MACROS (pragma_macro_x.hpp).
// X-macro: X(Name, "name", ("description")). Описание берётся в скобки, чтобы запятые в тексте
// не разбивали аргумент макроса. Используется для генерации enum, таблиц имён/описаний и
// раскрытия - рассинхрон между реестром и реализацией исключён по построению.

#define TRUST_VALUE_MACROS(X)                                                                                            \
    X(TrustVersionMajor, "@_TRUST_VERSION_MAJOR_", ("Major version"))                                                    \
    X(TrustVersionMinor, "@_TRUST_VERSION_MINOR_", ("Minor version"))                                                    \
    X(TrustVersionPatch, "@_TRUST_VERSION_PATCH_", ("Patch version"))                                                    \
    X(TrustVersion, "@_TRUST_VERSION_", ("Version in format 'X.Y.Z'"))                                                   \
    X(TrustGitHash, "@_TRUST_GIT_HASH_", ("Short git hash"))                                                             \
    X(TrustVersionFull, "@_TRUST_VERSION_FULL_", ("Version with git hash"))                                              \
    X(TrustDateBuild, "@_TRUST_DATE_BUILD_", ("Date build"))                                                             \
    X(File, "@_FILE_", ("Current file name"))                                                                            \
    X(FileName, "@_FILE_NAME_", ("Current file name"))                                                                   \
    X(Line, "@_LINE_", ("Line number in current file"))                                                                  \
    X(FileLine, "@_FILE_LINE_", ("Line number in current file"))                                                         \
    X(FileMd5, "@_FILE_MD5_", ("MD5 hash for current file"))                                                             \
    X(FileTimestamp, "@_FILE_TIMESTAMP_", ("Timestamp current file"))                                                    \
    X(Date, "@_DATE_", ("Current date"))                                                                                 \
    X(Time, "@_TIME_", ("Current time"))                                                                                 \
    X(Timestamp, "@_TIMESTAMP_", ("Current timestamp"))                                                                  \
    X(TimestampISO, "@_TIMESTAMP_ISO_", ("Current timestamp as ISO format"))                                             \
    X(Counter, "@_COUNTER_", ("Monotonically increasing counter from zero"))                                             \
    X(TargetTriple, "@_TARGET_TRIPLE_", ("Target platform triple (empty = host)"))                                       \
    X(TargetOs, "@_TARGET_OS_", ("Target OS name: windows | linux | darwin (host when the triple is empty)"))            \
    X(TargetArch, "@_TARGET_ARCH_", ("Target CPU architecture: x86_64 | aarch64 | ... (host when the triple is empty)")) \
    X(TargetCppStandard, "@_TARGET_CPP_STANDARD_", ("Target C++ standard level (--cpp-standard)")) \
    X(RootDir, "@_ROOT_DIR_", ("Root directory with the main program module"))

#define TRUST_CONTEXT_MACROS(X)                                                                                                                              \
    X(NamespaceFull, "@::", ("Full name of the current namespace"))                                                                                          \
    X(ModuleFull, "$\\\\", ("Full name of the current module name"))                                                                                         \
    X(Class, "@_CLASS_", ("Current class name"))                                                                                                             \
    X(Namespace, "@_NAMESPACE_", ("Current namespace"))                                                                                                      \
    X(Function, "@_FUNCTION_", ("Current function name"))                                                                                                    \
    X(FuncDName, "@_FUNCDNAME_", ("C++ name of the current function (identifier codec)"))                                                                    \
    X(FuncSig, "@_FUNCSIG_", ("Signature of current function"))                                                                                              \
    X(ModuleName, "@_MODULE_NAME_", ("Current module name (without extension, relative to the project/package root; '\\' -> '_', '_' -> '__')"))             \
    X(BareNamespace, "@$$", ("Current namespace (bare)"))                                                                                                    \
    X(CheckArea, "@_CHECK_AREA_",                                                                                                                            \
      ("Restrict the enclosing macro/site to an allowed syntactic area: @_CHECK_AREA_(<area> [, <behavior>] [, <attr>...]). The marker is validated by the " \
       "analyzer and emits no code."))                                                                                                                       \
    X(Debug, "@_DEBUG_",                                                                                                                                     \
      ("Control the FILTER for debug messages produced by the compiler via TRUST_DEBUG (dev builds only): @_DEBUG_(<masks>) enables output for the given "   \
       "keyword/mask list, @_DEBUG_() disables it. Does NOT affect @_DEBUG_SCOPE_ dumps. In a release build the macro emits no output."))                    \
    X(DebugScope, "@_DEBUG_SCOPE_",                                                                                                                          \
      ("Print the current analyzer STATE at this point (dev builds only), independently of the @_DEBUG_ message filter: @_DEBUG_SCOPE_([<name-mask>...] [, " \
       "key=value...]). Positional arguments are ONLY name-mask filters (empty call = full dump); named options: level=current|all, types=on|off, max=<N>, " \
       "count=only. Option values may be unquoted (level=all, max=10). Unsupported names/values are reported at parse time with the full option list. In a " \
       "release build the macro emits no output."))

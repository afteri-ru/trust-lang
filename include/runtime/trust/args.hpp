// trust/args.hpp - разбор аргументов командной строки скомпилированной trust-программы.
// Delivery: package file `include/trust/args.hpp` inside share/trust/stdlib.trust (available via -Istdlib/include).
// Назначение: генерируемый `main(int argc, char* argv[])` отделяет аргументы среды по
// единому префиксу (по умолчанию `--trust:` - зарезервировано для будущей настройки
// рантайма через trust::runtime::configure) и из оставшихся строит ДВА словаря:
//   - `argv` - позиционные аргументы (элементы Dict с пустым именем; доступ argv[0],
//     argv.size(), перебор через while + pop_front);
//   - `args` - именованные опции: `--key=value`, `--key value`, `--flag` -> "true"
//     (доступ args['key'] по строковому ключу).
// Переменные окружения (TRUST_*) рантайм читает сам через getenv() и в сигнатуру не
// передаёт.

#pragma once

#include "builtin/dict.hpp"
#include "trust/runtime_help.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace trust::runtime {

namespace detail {
/// C++17-совместимая замена `std::string[_view]::starts_with` (C++20).
inline bool startsWith(std::string_view s, std::string_view prefix) noexcept {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}
inline bool startsWith(const std::string& s, std::string_view prefix) noexcept {
    return startsWith(std::string_view(s), prefix);
}
} // namespace detail

/// Разобранные аргументы командной строки.
struct ParsedArgs {
    trust::Dict argv;             ///< Позиционные аргументы (элементы с пустым именем, индексный доступ).
    trust::Dict args;             ///< Именованные опции (`--key=value` / `--key value` / `--flag`).
    std::vector<std::string> env; ///< Аргументы с префиксом env_prefix (напр. "--trust:") -
                                  ///< зарезервированы для будущей настройки рантайма.
};

/// Отделяет аргументы среды по env_prefix и строит словари argv/args из остальных.
/// argv[0] (имя программы) пропускается. Значения всех элементов - строки (StrChar).
inline ParsedArgs parseArgs(int argc, char* argv[], const std::string_view env_prefix) {
    ParsedArgs out;
    constexpr uint32_t kStrCharTag = trust::kStrCharTypeKind;
    bool after_ddash = false; // всё после `--` - позиционные аргументы
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (!after_ddash && arg == "--") {
            after_ddash = true;
            continue;
        }
        if (!after_ddash && !env_prefix.empty() && detail::startsWith(arg, env_prefix)) {
            out.env.push_back(arg);
            continue;
        }
        if (!after_ddash && arg.size() > 2 && detail::startsWith(arg, "--")) {
            // Именованная опция `--key=value` / `--key value` / `--flag`.
            const std::string body = arg.substr(2);
            const std::size_t eq = body.find('=');
            if (eq != std::string::npos) {
                out.args.push_back(body.substr(0, eq), trust::Any(trust::QualType::fromTypeId(trust::TypeId::fromKind(kStrCharTag)), body.substr(eq + 1)));
            } else {
                out.args.push_back(body, trust::Any(trust::QualType::fromTypeId(trust::TypeId::fromKind(kStrCharTag)), std::string("true")));
            }
            continue;
        }
        // Позиционный аргумент -> элемент Dict с пустым именем.
        out.argv.push_back(std::string(), trust::Any(trust::QualType::fromTypeId(trust::TypeId::fromKind(kStrCharTag)), arg));
    }
    return out;
}

/// Применяет ОБЩИЕ системные опции среды (префикс `--trust:`, собранные parseArgs в `env`) ДО
/// аргументов программы. Системные опции в программу не передаются. Поддерживается:
///   --trust:tensor-device=cpu|auto|cuda[:N]|roc[:N]  -> TRUST_TENSOR_DEVICE (loader выбирает устройство);
///   --trust:tensor-provider=<variant>|auto            -> TRUST_TENSOR_PROVIDER (loader выбирает плагин);
///   --trust:tensor-path=<dir>[:<dir>...]             -> TRUST_TENSOR_PATH (каталоги поиска нативных
///     библиотек провайдера; тот же механизм, что и для device/provider);
///   --trust:help                                     -> печать справки (printRuntimeHelp) и выход.
inline void applySystemOptions(const std::vector<std::string>& env) {
    constexpr std::string_view prefix = "--trust:";
    constexpr std::string_view help = "help";
    constexpr std::string_view device_key = "tensor-device=";
    constexpr std::string_view provider_key = "tensor-provider=";
    constexpr std::string_view path_key = "tensor-path=";
    for (const std::string& arg : env) {
        const std::string_view opt(arg);
        if (!detail::startsWith(opt, prefix)) {
            continue;
        }
        const std::string_view body = opt.substr(prefix.size());
        if (body == help) {
            printRuntimeHelp();
            std::exit(0);
        } else if (detail::startsWith(body, device_key)) {
            const std::string value(body.substr(device_key.size()));
            if (!value.empty()) {
                ::setenv("TRUST_TENSOR_DEVICE", value.c_str(), 1);
            }
        } else if (detail::startsWith(body, provider_key)) {
            const std::string value(body.substr(provider_key.size()));
            if (!value.empty()) {
                ::setenv("TRUST_TENSOR_PROVIDER", value.c_str(), 1);
            }
        } else if (detail::startsWith(body, path_key)) {
            const std::string value(body.substr(path_key.size()));
            if (!value.empty()) {
                ::setenv("TRUST_TENSOR_PATH", value.c_str(), 1);
            }
        }
    }
}

} // namespace trust::runtime

// trust/args.hpp - разбор аргументов командной строки скомпилированной trust-программы.
// Delivery: package file `include/trust/args.hpp` inside share/trust/stdlib.trust (available via -Istdlib/include).
// Назначение: генерируемый `main(int argc, char* argv[])` отделяет аргументы среды по
// единому префиксу (по умолчанию `--trust:` - зарезервировано для будущей настройки
// рантайма через trust::runtime::configure) и из оставшихся строит ДВА словаря:
//   - `argv` - позиционные аргументы (элементы Dict с пустым именем; доступ argv[0],
//     argv.size(), перебор через @while + pop_front);
//   - `args` - именованные опции: `--key=value`, `--key value`, `--flag` -> "true"
//     (доступ args['key'] по строковому ключу).
// Переменные окружения (TRUST_*) рантайм читает сам через getenv() и в сигнатуру не
// передаёт.

#pragma once

#include "builtin/dict.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

extern "C" {
/// Provided by the tensor runtime loader (libtrust_tensor). Declared WEAK so a program that does not
/// link the tensor runtime still compiles and links (the symbol resolves to null).
const char* trust_tensor_backends(void) __attribute__((weak));
}

namespace trust::runtime {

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
        if (!after_ddash && !env_prefix.empty() && arg.starts_with(env_prefix)) {
            out.env.push_back(arg);
            continue;
        }
        if (!after_ddash && arg.size() > 2 && arg.starts_with("--")) {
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

/// Печатает справку по системным опциям среды (`--trust:`) и список УСТАНОВЛЕННЫХ вариантов
/// tensor-бэкенда (если tensor-рантайм слинкован). Для `--trust:help`.
inline void printRuntimeHelp() {
    std::printf("trust runtime system options:\n");
    std::printf("  --trust:tensor-device=auto|cpu|cuda[:N]|roc[:N]\n");
    std::printf("  --trust:tensor-backend=<variant>|auto\n");
    std::printf("  --trust:tensor-path=<dir>[:<dir>...]   (env TRUST_TENSOR_PATH)\n");
    std::printf("  --trust:help\n");
    if (trust_tensor_backends != nullptr) {
        const char* list = trust_tensor_backends();
        std::printf("  installed tensor backend variants: %s\n", (list != nullptr && *list != '\0') ? list : "(none)");
    }
}

/// Применяет ОБЩИЕ системные опции среды (префикс `--trust:`, собранные parseArgs в `env`) ДО
/// аргументов программы. Системные опции в программу не передаются. Поддерживается:
///   --trust:tensor-device=cpu|auto|cuda[:N]|roc[:N]  -> TRUST_TENSOR_DEVICE (loader выбирает устройство);
///   --trust:tensor-backend=<variant>|auto            -> TRUST_TENSOR_BACKEND (loader выбирает плагин);
///   --trust:tensor-path=<dir>[:<dir>...]             -> TRUST_TENSOR_PATH (каталоги поиска нативных
///     библиотек бэкенда; тот же механизм, что и для device/backend);
///   --trust:help                                     -> печать справки (printRuntimeHelp) и выход.
inline void applySystemOptions(const std::vector<std::string>& env) {
    constexpr std::string_view prefix = "--trust:";
    constexpr std::string_view help = "help";
    constexpr std::string_view device_key = "tensor-device=";
    constexpr std::string_view backend_key = "tensor-backend=";
    constexpr std::string_view path_key = "tensor-path=";
    for (const std::string& arg : env) {
        const std::string_view opt(arg);
        if (!opt.starts_with(prefix)) {
            continue;
        }
        const std::string_view body = opt.substr(prefix.size());
        if (body == help) {
            printRuntimeHelp();
            std::exit(0);
        } else if (body.starts_with(device_key)) {
            const std::string value(body.substr(device_key.size()));
            if (!value.empty()) {
                ::setenv("TRUST_TENSOR_DEVICE", value.c_str(), 1);
            }
        } else if (body.starts_with(backend_key)) {
            const std::string value(body.substr(backend_key.size()));
            if (!value.empty()) {
                ::setenv("TRUST_TENSOR_BACKEND", value.c_str(), 1);
            }
        } else if (body.starts_with(path_key)) {
            const std::string value(body.substr(path_key.size()));
            if (!value.empty()) {
                ::setenv("TRUST_TENSOR_PATH", value.c_str(), 1);
            }
        }
    }
}

} // namespace trust::runtime

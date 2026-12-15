#pragma once

// Контракт бэкенда: value-типы стадий (запрос, цели, артефакты, окружение).
// Инварианты:
//   * контракт не знает про оркестратор (`Pipeline`) и агрегат прогона (`PipelineResult`);
//     стадия получает `BackendRequest` и пишет результат в `StageOutputs`;
//   * реализации стадий живут у владельцев (C++ — `pipeline` + `transpiler`, LLVM — `pipeline` +
//     `llvmgen`, SMT — `solver`), поэтому LLVM-бэкенд добавляется реализацией контракта без правок `Pipeline`;
//   * `StageOutcome::NoWork` («контрактов нет») не останавливает конвейер, `Error` останавливает
//     только при `stopOnFailure`.

#include "analysis/modes.hpp"
#include "driver/options.hpp"
#include "ir/cfg.hpp"
#include "ir/hir_module.hpp"
#include "location/decl_id.hpp"
#include "location/location.hpp"
#include "representation/table.hpp"
#include "session/run_services.hpp"
#include "solver/smt_ast.hpp"

#include <filesystem>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace trust {

class ModuleLoader;
class TargetContract;

namespace backend {

/// C++-артефакт, произведённый C++-бэкендом.
struct CppArtifact {
    MapperFile index;                        ///< output-запись в source map
    std::filesystem::path path;              ///< путь назначения (пусто - только в памяти)
    std::vector<std::string> packageHeaders; ///< рантайм-заголовки, реально использованные кодом
    std::vector<std::string> linkLibs;       ///< `-l<имя>` из `@[link("имя")]`
    std::string entryParams;                 ///< C++-типы параметров entry (без имён, через ", ")
    bool sawEntry = false;                   ///< в ходе генерации эмитилась entry-функция
    bool saved = false;                      ///< файл записан по CppTarget::path
};

/// Заголовок модуля (`<enc>.hppt`) — интерфейсная проекция модуля для клиентов.
struct HeaderArtifact {
    MapperFile index;                        ///< output-запись в source map
    std::filesystem::path path;              ///< путь назначения
    std::vector<std::string> packageHeaders; ///< рантайм-заголовки, использованные интерфейсом
    std::vector<std::string> linkLibs;       ///< `-l<имя>` из нативных деклараций интерфейса
    /// Узлы (AST) объявлений, чьё ПОЛНОЕ определение уже эмитировано в заголовке: типы и
    /// generic/constexpr free-функции. Единица трансляции модуля их не повторяет (иначе
    /// redefinition); прочие функции/переменные в заголовке только объявлены.
    std::vector<const AstNodeBase*> publishedDeclarations;
    /// Идентичности ВСЕХ объявлений, эмитированных в заголовок (в т.ч. прототипов): `.cppt`
    /// не повторяет их default-аксессоры (redefinition).
    std::set<DeclId> headerDeclIds;
    bool saved = false; ///< файл записан по path
};

/// Куда положить C++-артефакт.
struct CppTarget {
    MapperFile index;           ///< обязательный output-файл в source map
    std::filesystem::path path; ///< путь назначения; пусто - артефакт только в памяти
    /// Не сохранять главный TU по `path` (запись делает оркестратор после дописывания тел
    /// пользовательских модулей пакета — один TU на пакет). `false` — обычное сохранение стадией.
    bool deferSave = false;
};

/// Куда положить SMT-артефакт.
struct SmtTarget {
    std::filesystem::path path; ///< путь назначения (`.smt2`); пусто - только в памяти
};

/// SMT-артефакт, произведённый SMT-стадией.
struct SmtArtifact {
    solver::SmtScript script;
    bool saved = false; ///< файл записан по SmtTarget::path
};

/// Запрос гейта доказательств: присутствие цели = `--verify` включён.
struct VerifyTarget {
    std::filesystem::path certificatePath; ///< пусто - сертификат не пишется
    std::string inputHash;                 ///< md5 главного файла для сертификата
};

/// Запрос стаб-стадии (R37): присутствие = стадия запускается.
struct NoopTarget {};

/// Вход LLVM-бэкенда: путь объектного файла (пусто — только IR в памяти).
struct LlvmTarget {
    std::filesystem::path objectPath;
};

/// Артефакт LLVM-стадии: текстовый IR (для `--emit-llvm`) и путь записанного объекта.
struct LlvmArtifact {
    std::string ir;                   ///< текстовый LLVM IR
    std::filesystem::path objectPath; ///< записанный объектный файл (пусто — не эмитился)
};

enum class StageOutcome {
    Done,   ///< стадия выполнила работу (артефакт произведён/записан)
    NoWork, ///< стадии нечего делать (например, контрактов нет); другие стадии продолжаются
    Error,  ///< ошибка уже диагностирована; остановка зависит от stopOnFailure
};

/// Окружение стадии, предоставляемое оркестратором (сама стадия владельцем окружения не является).
/// Стадия получает read-model порт (`RunServices`, R12/E4) — НЕ мутабельный `Context` (R39).
struct BackendServices {
    RunServices services;
    const PipelineOpts& opts;
    ModuleLoader& loader;
};

/// Запрос стадии: производные представления, режимы и цели. Указатели невладеющие: данные живут
/// в агрегате прогона, которым владеет оркестратор. `nullptr` = представление не построено
/// (прогон без семантики/после ICE): стадия, которой оно нужно, не запускается — оркестратор
/// сообщает внутреннюю ошибку, а не молча пропускает работу.
struct BackendRequest {
    const HirModule* hir = nullptr;
    const flow::MirModule* mir = nullptr;
    const analysis::BehavioralModes& modes;
    ModuleIndex mainModuleIndex{};
    std::optional<CppTarget> cpp;       ///< запрос C++/codegen-стадии
    std::optional<LlvmTarget> llvm;     ///< запрос LLVM-стадии
    std::optional<SmtTarget> smt;       ///< запрос SMT-стадии
    std::optional<VerifyTarget> verify; ///< запрос гейта доказательств
    std::optional<NoopTarget> noop;     ///< запрос стаб-стадии (--noop-backend)
    /// Факт представления значений (владелец — стадия `Optimize`); `nullptr` — не передан
    /// (бэкенд использует языковой тип слота). Читатель — ТОЛЬКО C++-кодоген; solver работает
    /// на языковых типах и факт не читает (R39).
    const representation::RepresentationTable* representations = nullptr;
    /// Интерфейсная проекция ГЛАВНОГО модуля (пакет program): его публикуемые заголовком
    /// определения/объявления. Главный TU конфигурируется как единица пакета (`#include`
    /// пакетного заголовка + пропуск публикуемых объявлений). `nullptr` — обычный главный TU.
    const HeaderArtifact* mainHeader = nullptr;
    /// Классификатор заголовков ПАКЕТОВ (`module` → `.hppt` пакета): сайты импортов включают
    /// заголовок ТОЛЬКО кросс-пакетный. `nullptr` — нет импортов (прогон без C++-импортов).
    const std::function<std::string(ModuleIndex)>* packageHeaderOf = nullptr;
    /// Целевой контракт стадии (R37/E20): невладеющая ссылка на per-run владельца значений
    /// (`TargetContract`). Стадия читает контракт, а не `PipelineOpts`; `nullptr` — контракт не
    /// передан (стадия, которой он нужен, сообщает внутреннюю ошибку, а не подставляет значение).
    const TargetContract* target = nullptr;
};

/// Результаты стадий, которые описывает сам контракт. Оркестратор переносит их в свой агрегат
/// после конвейера: стадия не знает про `PipelineResult` (R12/R39).
struct StageOutputs {
    std::optional<CppArtifact> cpp;   ///< основная кодогенерация (C++/LLVM)
    std::optional<LlvmArtifact> llvm; ///< нативная LLVM-кодогенерация
    std::optional<SmtArtifact> smt;   ///< артефакт SMT-стадии
};

/// Запрос C++-кодогенерации юнита (используется C++-стадией и генерацией артефактов модулей).
struct CodegenRequest {
    const HirModule& hir;
    const CppTarget& target;
    std::optional<std::string> entryFunctionName;
    std::string programRecord;
    const HeaderArtifact* moduleHeader = nullptr;
    /// Поведенческие режимы кодогена — данные стадии (R39), разрешены один раз за прогон.
    const analysis::BehavioralModes& modes;
    /// Факт представления значений (владелец — стадия `Optimize`); `nullptr` — факт не передан, кодоген
    /// выводит C++-тип из языкового типа слота.
    const representation::RepresentationTable* representations = nullptr;
    /// Не сохранять артефакт в `target.path` (эмиссия в общий индекс нескольких модулей): запись
    /// делает вызывающий один раз после всех эмиссий. `false` — обычное сохранение C++-стадией.
    bool deferSave = false;
    /// Препендить `#include` пакетного заголовка (модульная единица). `false` — тело модуля
    /// дописывается в TU, чей пакетный заголовок уже включён (один TU на пакет).
    bool prependSelfInclude = true;
    /// Классификатор заголовков ПАКЕТОВ (`module` → `.hppt` пакета): сайты импортов включают
    /// заголовок ТОЛЬКО кросс-пакетный. `nullptr` — не задан (нет импортов).
    const std::function<std::string(ModuleIndex)>* packageHeaderOf = nullptr;
};

} // namespace backend
} // namespace trust

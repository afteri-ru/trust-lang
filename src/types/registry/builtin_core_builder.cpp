// Seed-строитель общего иммутабельного ядра встроенных типов (см. builtin_core_builder.hpp).
// Регистрация идёт над локальным набором зон; TypeSystem получает уже готовое ядро.
#include "types/registry/builtin_core_builder.hpp"

#include "types/registry/builtin_seed_zones.hpp"

#include "diag/diag.hpp"
#include "diag/options.hpp"
#include "types/func/fn_identity.hpp"
#include "types/group.hpp"
#include "types/names/storage_key.hpp"
#include "types/names/type_names.hpp"
#include "types/registry/annotation_facts.hpp"
#include "types/registry/builtin_registry.hpp"
#include "types/registry/method_table.hpp"
#include "types/registry/named_type_registrar.hpp"
#include "types/registry/structural_interner.hpp"
#include "types/registry/type_code_cache.hpp"
#include "types/registry/type_name_index.hpp"
#include "types/registry/type_printer.hpp"
#include "utils/strings.hpp"
#include "types/registry/type_store.hpp"
#include "types/type/data_payload.hpp"
#include "types/type_read.hpp"
#include "analysis/builtin_catalog.hpp"
#include "utils/error.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace trust {

namespace {

/// Сид записей встроенных операций в единый реестр `Callable` ([call.single-entity-and-axes]): intrinsic и runtime-символы.
/// Tensor-методы — обычные синтетические объявления методов (`CallableOverload`) с зависимой
/// сигнатурой. Источник — нейтральный каталог `analysis/builtin_catalog.hpp`.
void seedBuiltinCallables(CallableRegistry& callables, StructuralInterner& interner, const TypeReadModel& read) {
    for (size_t i = 0; i < static_cast<size_t>(IntrinsicId::kCount); ++i) {
        const auto id = static_cast<IntrinsicId>(i);
        callables.addBuiltin(BuiltinOp{intrinsicDeclId(id), id});
    }
    for (size_t i = 0; i < static_cast<size_t>(RuntimeSymbolId::kCount); ++i) {
        const auto id = static_cast<RuntimeSymbolId>(i);
        callables.addBuiltin(BuiltinOp{runtimeSymbolDeclId(id), id, runtimeSymbolArgumentLowering(id)});
    }
    // Обычная целевая функция `std::format` — синтетическое объявление (не BuiltinOp).
    CallableOverload stdFormat;
    stdFormat.decl = builtinStdFormatDeclId();
    stdFormat.signature = interner.getOrCreateFunctionType(read.getType(type_generic::Auto), {}, read.getType(type_generic::Auto));
    stdFormat.signatureDependent = true;
    stdFormat.argumentLowering = ArgumentLowering::kPrintFormatArgs;
    callables.add(std::move(stdFormat));
}

} // namespace

TypeId BuiltinCoreBuilder::registerBuiltinType(BuiltinSeedZones& z, std::string_view name, Group group, uint8_t data, std::string_view cpp_name, bool markAttrs,
                                               std::optional<TypeClass> typeClass, bool templateMarker) {
    if (isAbstractGroup(group)) {
        EXPECT(data == 0 && "abstract group must have data=0");
    } else if (data == 0) {
        // Alias: data=0 for a normally-concrete group - allowed.
    } else {
        EXPECT(data != 0 && "concrete group must have data!=0");
    }

    EXPECT(!z.names.find(exportedKeyOf(name)).has_value() && "duplicate builtin type name");

    // TypeClass — отдельный факт жизненного цикла C++-представления. Для конкретных типов он НЕ
    // выводится из Data: у строк Data — код семейства, у Dict/Rational — вид, а не тривиальность.
    const TypeClass tc = typeClass.value_or(isAbstractGroup(group) ? TypeClass::kNonTrivial : TypeClass::kTrivial);
    TypeKind kind = makeBuiltinTypeKind(group, data, tc);
    if (markAttrs) {
        kind = setAttrsFlag(kind); // признак «тип несёт атрибуты» (напр. политики sync)
    }
    // Маркер БАЗОВОГО шаблона (напр. `:std::basic_string`): шаблонность — ортогональный бит; данные —
    // `NativeTemplateTypeData` без аргументов (форма «абстрактный шаблон»), инстансы — через
    // ЕДИНЫЙ `getOrCreateNativeTemplateType` (как `Optional`/`map`).
    if (templateMarker) {
        kind = setTemplateFlag(kind);
    }
    TypeDescriptor desc{std::string(utils::shortNameOf(name)), // имя хранится коротким (namespace — проекция ключа)
                        {},                                    // attrs (builtin have no attrs)
                        {},                                    // sourceRange (builtin have no source)
                        INVALID_TYPE_ID,                       // baseType - builtin types are not aliases
                        templateMarker ? TypeData{NativeTemplateTypeData{INVALID_TYPE_ID, {}}} : TypeData{SimpleTypeData{}}};
    const TypeId id = z.store.push(kind, std::move(desc), exportedKeyOf(name));
    z.names.bind(exportedKeyOf(name), id, TypeNameIndex::KeyPool::kProcess);
    if (!cpp_name.empty()) {
        z.names.bind(exportedKeyOf(cpp_name), id, TypeNameIndex::KeyPool::kProcess);
    }
    // Целевые C++-факты встроенных интринсиков (C++-имя/include) — в компоненте `target`
    // (сид-таблица `target::builtinCppSeed()`, засевает `Pipeline`); дескриптор их не несёт.
    return id;
}

BuiltinTypeCore BuiltinCoreBuilder::build() {
    DiagnosticEngine diag;
    Options opts(diag);
    TypeStore store;
    TypeNameIndex names(diag, opts, store);
    BuiltinRegistry builtins(store);
    TypePrinter printer(store, builtins);
    TypeCodeCache codes;
    FunctionIdentity identity(store, printer, codes);
    CallableRegistry callables;
    MethodTable methods(store, identity, callables);
    TypeAnnotationFacts annotations;
    TypeReadModel read(store, names, printer, builtins, methods, callables, annotations, codes);
    StructuralInterner interner(read, store, names, diag, opts);
    NamedTypeRegistrar registrar(store, names, diag, opts);

    BuiltinSeedZones zones{store, names, registrar, builtins, methods, interner, read};
    registerBuiltinTypes(zones);
    seedBuiltinCallables(callables, interner, read);

    BuiltinTypeCore core;
    core.descriptors = store.takeDescriptors();
    core.name_to_id = names.takeUserMap();
    core.tcharStringType = zones.tcharStringId;
    core.builtinCount = core.descriptors.size();
    // Таблица интернирования seed-структурных типов: инстансы продолжают её (иначе та же
    // структура получила бы второй TypeId, нарушая инвариант «один экземпляр на структуру»).
    core.structural = interner.takeStructuralTable();
    core.callables = std::move(callables);
    return core;
}

} // namespace trust

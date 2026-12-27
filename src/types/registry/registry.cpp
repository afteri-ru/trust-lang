#include "types/type_system.hpp"

#include "diag/diag.hpp"
#include "diag/options.hpp"
#include "types/names.hpp"
#include "types/registry/builtin_core_builder.hpp"

namespace trust {

namespace {

/// Ключ метки «асинхронного вида»: абстрактный шаблон/класс или цель алиаса (инстанциация →
/// владелец). Объявление пишет метку по тому же ключу, поэтому поиск с инстанциации её находит.
TypeId asyncMarkKey(const TypeStore& store, TypeId id) noexcept {
    const TypeId canonical = store.desugaredTypeId(id);
    if (canonical == INVALID_TYPE_ID) {
        return INVALID_TYPE_ID;
    }
    if (store.isNativeTemplateType(canonical)) {
        return store.desugaredTypeId(store.nativeTemplateOwner(canonical));
    }
    if (const auto inst = store.instanceOf(canonical)) {
        return store.desugaredTypeId(inst->templateOf);
    }
    return canonical;
}

/// Типовой аргумент 0 (результат шаблонного вида); у не-шаблонного типа результата нет — `Void`.
TypeId firstTemplateArgOrVoid(const TypeStore& store, const TypeReadModel& read, TypeId canonical) {
    if (store.isNativeTemplateType(canonical)) {
        const auto& args = store.nativeTemplateArgs(canonical);
        return args.empty() ? read.getType(type::Void) : args.front();
    }
    if (const auto inst = store.instanceOf(canonical)) {
        return inst->templateArgs.empty() ? read.getType(type::Void) : inst->templateArgs.front();
    }
    return read.getType(type::Void);
}

} // namespace

bool TypeSystem::isCoroutineFrameType(TypeId id) const {
    const TypeId key = asyncMarkKey(m_store, id);
    return key != INVALID_TYPE_ID && m_coroutineFrameTypes.contains(key);
}

bool TypeSystem::isAwaitableType(TypeId id) const {
    // Ожидаемость — отдельный факт (`operator co_await`), НЕ следствие frame-типа: генераторы
    // являются frame-типами, но не awaitable, а awaiter-объекты — наоборот.
    const TypeId canonical = m_store.desugaredTypeId(id);
    if (canonical == INVALID_TYPE_ID) {
        return false;
    }
    // builtin `Awaitable` — язык-маркер awaiter-объекта (результата нет).
    if (canonical == m_read.getType(type_category::Awaitable)) {
        return true;
    }
    const TypeId key = asyncMarkKey(m_store, id);
    return key != INVALID_TYPE_ID && m_awaitableTypes.contains(key);
}

bool TypeSystem::isYieldableFrameType(TypeId id) const {
    const TypeId key = asyncMarkKey(m_store, id);
    if (key == INVALID_TYPE_ID) {
        return false;
    }
    const auto entry = m_coroutineFrameTypes.find(key);
    return entry != m_coroutineFrameTypes.end() && entry->second == FrameProtocol::Sequence;
}

TypeId TypeSystem::frameResultTypeOf(TypeId id) const {
    const TypeId key = asyncMarkKey(m_store, id);
    if (key == INVALID_TYPE_ID || !m_coroutineFrameTypes.contains(key)) {
        return INVALID_TYPE_ID;
    }
    return firstTemplateArgOrVoid(m_store, m_read, m_store.desugaredTypeId(id));
}

TypeId TypeSystem::awaitedTypeOf(TypeId id) const {
    if (!isAwaitableType(id)) {
        return INVALID_TYPE_ID;
    }
    if (isCoroutineFrameType(id)) {
        return frameResultTypeOf(id);
    }
    // Awaiter-объект вне frame-типы: результат шаблонного awaiter'а — аргумент 0, иначе Void.
    return firstTemplateArgOrVoid(m_store, m_read, m_store.desugaredTypeId(id));
}

TypeSystem::TypeSystem(DiagnosticEngine& diag, const Options& opts)
: m_diag(diag)
, m_opts(opts)
, m_names(diag, opts, m_store)
, m_builtins(m_store)
, m_printer(m_store, m_builtins)
, m_identity(m_store, m_printer, m_codes)
, m_registrar(m_store, m_names, diag, opts)
, m_callables()
, m_methods(m_store, m_identity, m_callables)
, m_read(m_store, m_names, m_printer, m_builtins, m_methods, m_callables, m_annotations, m_codes)
, m_interner(m_read, m_store, m_names, diag, opts) {
    m_store.resetToBuiltin(builtinCore());
    m_names.setBuiltinCore(m_store.builtinCore());
    // Seed записей вызываемых сущностей ядра ([call.single-entity-and-axes]/D-C2): единый реестр прогона. Ядро immutable,
    // каждый экземпляр получает свою копию записей (reset() возвращает к ней).
    m_callables.resetFrom(builtinCore().callables);
    // Продолжаем интернирование seed-структурных типов (единый TypeId на структуру).
    m_interner.reset(m_store.builtinCore()->structural);
    // On-demand материализация членов record-специализаций (C++-модель неявной инстанциации).
    m_methods.setMemberMaterializer(&m_interner);
}

// Seed-строитель ядра — зона BuiltinCoreBuilder: корень только разделяет готовое ядро.
const BuiltinTypeCore& TypeSystem::builtinCore() {
    // thread-safe (C++11 magic static): ядро строится один раз на процесс.
    static const BuiltinTypeCore core = BuiltinCoreBuilder::build();
    return core;
}

void TypeSystem::reset() {
    // Иммутабельное ядро встроенных типов разделяется всеми экземплярами (BuiltinTypeCore).
    m_store.resetToBuiltin(builtinCore());
    m_names.clearUser();
    m_names.setBuiltinCore(m_store.builtinCore());
    // Единый реестр записей возвращается к builtin-состоянию (seed ядра + per-instance overlay).
    m_callables.resetFrom(builtinCore().callables);
    // Структурное интернирование продолжается таблицей ядра: seed-структурные типы сохраняют
    // тот же TypeId (одна структура - один TypeId).
    m_interner.reset(m_store.builtinCore()->structural);
    m_codes.clear(); // коды вычисляются из текущих дескрипторов/имён
    m_annotations.reset();
    m_coroutineFrameTypes.clear();
    m_awaitableTypes.clear();
    m_templateConditions.clear();
    m_methods.clearBuiltinMethods();
    // Единственная точка инвалидации производных снимков (SemanticModel): снимок, снятый до
    // reset(), при следующем обращении обнаружит расхождение поколения ([fact.lazy-projection]).
    ++m_generation;
}

void TypeSystem::addTemplateCondition(TypeId templateId, TemplateCondition condition) {
    m_templateConditions[m_store.desugaredTypeId(templateId)].push_back(condition);
}

const std::vector<TemplateCondition>& TypeSystem::templateConditionsOf(TypeId templateId) const {
    static const std::vector<TemplateCondition> kEmpty;
    const auto it = m_templateConditions.find(m_store.desugaredTypeId(templateId));
    return it == m_templateConditions.end() ? kEmpty : it->second;
}

} // namespace trust

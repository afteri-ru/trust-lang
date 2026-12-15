// Канонические имена всех встроенных типов: string_view-константы, сгруппированные по namespace:
//   trust::type           - конкретные встроенные типы (Data != 0)
//   trust::type_generic   - generic/абстрактные группы (Any + алиасы групп)
//   trust::type_category  - абстрактные категории типов (Struct, Function, Class, ...)

#pragma once

#include <string_view>

namespace trust::type {

inline constexpr std::string_view Void = "Void";
inline constexpr std::string_view None = "None";

inline constexpr std::string_view Bool = "Bool";

inline constexpr std::string_view Int8 = "Int8";
inline constexpr std::string_view Int16 = "Int16";
inline constexpr std::string_view Int32 = "Int32";
inline constexpr std::string_view Int64 = "Int64";

inline constexpr std::string_view UInt8 = "UInt8";
inline constexpr std::string_view UInt16 = "UInt16";
inline constexpr std::string_view UInt32 = "UInt32";
inline constexpr std::string_view UInt64 = "UInt64";

inline constexpr std::string_view Float16 = "Float16";
inline constexpr std::string_view Float32 = "Float32";
inline constexpr std::string_view Float64 = "Float64";

inline constexpr std::string_view BFloat16 = "BFloat16";

inline constexpr std::string_view Complex32 = "Complex32";
inline constexpr std::string_view Complex64 = "Complex64";

// Строковые типы: правило имён `<Element>` / `Str<Element>`. C++-классы генерируются из
// stdlib/builtin/string.src; TChar/StrTChar — предобъявление БЕЗ встроенной реализации
// (C++-проекцию выбирает код программы через provider-модуль).
// Абстрактный builtin-шаблон семейства строк: `Str<Elem>`, где Elem — Char/Char8/Char16/Char32/WChar/TChar.
// Инстансы — структурные типы Group::kStrings с Data = код семейства; плоские имена ниже — их имена.
inline constexpr std::string_view Str = "Str";
inline constexpr std::string_view StrChar = "StrChar";     // элемент Char   (std::string)
inline constexpr std::string_view StrChar8 = "StrChar8";   // элемент Char8  (std::u8string)
inline constexpr std::string_view StrChar16 = "StrChar16"; // элемент Char16 (std::u16string)
inline constexpr std::string_view StrChar32 = "StrChar32"; // элемент Char32 (std::u32string)
inline constexpr std::string_view StrWChar = "StrWChar";   // элемент WChar  (std::wstring)
inline constexpr std::string_view StrTChar = "StrTChar";   // элемент TChar  (выбор программы)
// Системная строка — builtin-алиас широкой (всегда std::wstring).
inline constexpr std::string_view StrSysChar = "StrSysChar";

// Символьные типы: C++ `char`/`char8_t`/`char16_t`/`char32_t`/`wchar_t`. Отдельные базовые типы,
// НЕ алиасы Int8..Int32: одна группа kChars, Data = код семейства (не ширина), символ — не число.
inline constexpr std::string_view Char = "Char";
inline constexpr std::string_view Char8 = "Char8";
inline constexpr std::string_view Char16 = "Char16";
inline constexpr std::string_view Char32 = "Char32";
inline constexpr std::string_view WChar = "WChar";
// TChar — предобъявление БЕЗ встроенной реализации: C++-проекция задаётся кодом программы.
inline constexpr std::string_view TChar = "TChar";
// Системный символ — builtin-алиас WChar (всегда wchar_t).
inline constexpr std::string_view SysChar = "SysChar";

inline constexpr std::string_view Rational = "Rational";

// Та же группа kArbitraryPrecision, что и у Rational (Data: Rational=1, BigInteger=2).
inline constexpr std::string_view BigInteger = "BigInteger";

// Отмена асинхронной операции (async-слой): ПРЕДОБЪЯВЛЕНИЕ БЕЗ реализации; C++-имя/заголовок
// `trust::OperationCancelled` приходят из async-модуля stdlib (`async.src` → cancellation.hpp).
// Отмена видна ожидающему как это исключение (без silent fallback).
inline constexpr std::string_view OperationCancelled = "OperationCancelled";

// Тип значения `:$0` — рантайм-дескриптор типа (`typeid(*this)`). C++-имя/заголовок
// `trust::RuntimeTypeInfo` приходят из stdlib/builtin/typeinfo.src (при регистрации — предобъявление).
inline constexpr std::string_view TypeInfo = "TypeInfo";

// Единое значение статической рефлексии (аналог C++26 `std::meta::info`): тип, член, перечислитель,
// атрибут. C++-имя/заголовок `trust::MetaInfo` приходят из stdlib/builtin/metainfo.src.
inline constexpr std::string_view MetaInfo = "MetaInfo";

inline constexpr std::string_view Dict = "Dict";
inline constexpr std::string_view Dictionary = "Dictionary";

inline constexpr std::string_view Tensor = "Tensor";
inline constexpr std::string_view DenseTensor = "DenseTensor";
inline constexpr std::string_view SparseTensor = "SparseTensor";

inline constexpr std::string_view Array = "Array";
// Динамический контейнер (C++ std::vector<Elem>): отдельный встроенный тип, НЕ «const/mutable Array».
inline constexpr std::string_view Vector = "Vector";

// View-срез над последовательностью (`Array`/`Str`): user-level native-шаблон, объявленный в
// stdlib (`builtin/sequence_view.src`); C++-имя `trust::TSeqView<Elem>`. Разрешается через findType
// при построении типа-результата среза (не предобъявлен в ядре — грузится `\std()`).
inline constexpr std::string_view TSeqView = "TSeqView";

// Группа Group::kAccessPolicy; C++-имя (trust::Access*) приходит из stdlib/core/mem.src
// (при регистрации — forward-интерфейс). Имя в реестре = РЕАЛЬНОЕ имя класса:
// 2-й аргумент reftype (`@[reftype("shared", AccessMutex)@]`) резолвится через findType.
inline constexpr std::string_view AccessMutex = "AccessMutex";
inline constexpr std::string_view AccessRwMutex = "AccessRwMutex";
inline constexpr std::string_view AccessSingleThread = "AccessSingleThread";
/// Обёртка синхронизированной сильной ссылки (cppName trust::AccessShared). Имя берётся из реестра
/// (findType/emitTypeName), НЕ хардкодится строкой в кодогенерации.
inline constexpr std::string_view AccessShared = "AccessShared";

/// Обёртка СТАТИЧЕСКОГО эксклюзивного владения (cppName trust::StaticUnique; inline zero-cost).
/// Имя берётся из реестра (findType/emitTypeName), НЕ хардкодится строкой.
inline constexpr std::string_view StaticUnique = "StaticUnique";

/// Владельцы handle-API видов ссылок (`shared`/`weak`): builtin-маркеры для .src-реализации
/// методов ссылочной обёртки (`has_value`/`reset`). Не являются номинальными шаблонами типов:
/// идентичность `shared<T>`/`weak<T>` — `RefType` (+ `RefTypeData` для политики/deleter/impl).
inline constexpr std::string_view SharedHandle = "SharedHandle";
inline constexpr std::string_view WeakHandle = "WeakHandle";

// Группа Group::kDeleterPolicy; C++-имя (trust::FreeDeleter) приходит из stdlib/core/mem.src.
// Имя в реестре = РЕАЛЬНОЕ имя
// класса: аргумент атрибута `@[deleter(FreeDeleter)@]` резолвится через findType.
inline constexpr std::string_view FreeDeleter = "FreeDeleter";
inline constexpr std::string_view FileDeleter = "FileDeleter";

inline constexpr std::string_view Byte = "Byte";
inline constexpr std::string_view Word = "Word";
inline constexpr std::string_view DWord = "DWord";
inline constexpr std::string_view DDWord = "DDWord";
inline constexpr std::string_view Single = "Single";
inline constexpr std::string_view Double = "Double";
// Текстовые алиасы встроенных типов (регистрируются вместе с ядром).
inline constexpr std::string_view String = "String";   // StrChar
inline constexpr std::string_view Integer = "Integer"; // Int64

} // namespace trust::type

namespace trust::type_generic {

inline constexpr std::string_view Any = "Any";
// Внутренний sentinel «тип не выведен» (НЕ пользовательский тип, до кодогена не доходит).
inline constexpr std::string_view Auto = "Auto";

inline constexpr std::string_view Integers = "Integers";
inline constexpr std::string_view Numbers = "Numbers";
inline constexpr std::string_view Strings = "Strings";
inline constexpr std::string_view Tensors = "Tensors";

} // namespace trust::type_generic

namespace trust::type_category {

inline constexpr std::string_view Struct = "Struct";
inline constexpr std::string_view Enum = "Enum";
// C-ABI перечисление: эмитится как C/C++ `enum` (фиксированный underlying), не `struct : trust::Enum`.
inline constexpr std::string_view CEnum = "CEnum";
inline constexpr std::string_view Variant = "Variant";
inline constexpr std::string_view Tuple = "Tuple";
inline constexpr std::string_view Optional = "Optional";
inline constexpr std::string_view Expected = "Expected";
inline constexpr std::string_view Allocator = "allocator";

inline constexpr std::string_view Function = "Function";
inline constexpr std::string_view Closure = "Closure";
inline constexpr std::string_view Coroutine = "Coroutine";
inline constexpr std::string_view Generator = "Generator";
inline constexpr std::string_view Method = "Method";
inline constexpr std::string_view Delegate = "Delegate";

inline constexpr std::string_view Class = "Class";
inline constexpr std::string_view Interface = "Interface";
// Системные ИНТЕРФЕЙСЫ-core (стандартная функциональность на intrinsics): ядро языка знает их как
// встроенные маркеры. Наличие члена проверяется ОБЩИМ путём (intrinsic-операторы + объявленные
// операторы), а не перечислением типов. Пользовательские интерфейсы объявляются в `.src`.
inline constexpr std::string_view IComparable = "IComparable"; // требует `<` (упорядоченность)
inline constexpr std::string_view IEquatable = "IEquatable";   // требует `==`

inline constexpr std::string_view Range = "Range";
inline constexpr std::string_view Slice = "Slice";
inline constexpr std::string_view View = "View";
inline constexpr std::string_view Forward = "Forward";
inline constexpr std::string_view Bidirectional = "Bidirectional";
inline constexpr std::string_view RandomAccess = "RandomAccess";

inline constexpr std::string_view Duration = "Duration";
inline constexpr std::string_view TimePoint = "TimePoint";

inline constexpr std::string_view Future = "Future";
inline constexpr std::string_view Awaitable = "Awaitable";

inline constexpr std::string_view Thread = "Thread";
inline constexpr std::string_view Mutex = "Mutex";
inline constexpr std::string_view Condition = "Condition";

// Базовый класс исключений (Group kExceptions). Trust-имя — БЕЗ namespace; C++-имя/алиас
// `std::exception` задаёт stdlib/core/exceptions.src (`catch(:std::exception)` → `catch (std::exception&)`).
inline constexpr std::string_view Exception = "Exception";
inline constexpr std::string_view Error = "Error";

inline constexpr std::string_view EllipsisAny = "EllipsisAny";
inline constexpr std::string_view EllipsisTyped = "EllipsisTyped";

inline constexpr std::string_view Arithmetics = "Arithmetics";
inline constexpr std::string_view Native = "Native";
inline constexpr std::string_view TemplateParam = "TemplateParam";

} // namespace trust::type_category
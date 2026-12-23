// Модель импорта: сущности C++-заголовка, отобранные для вывода в интерфейсный модуль TrustLang,
// и диапазоны стандартов C++, в которых каждая сущность видна. Единственный ключ идентичности
// сущности — `EntityKey` (квалифицированное C++-имя + сигнатура); второго хранилища нет ([fact.owner]).
#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "trust_import/attributes.hpp"
#include "trust_import/standards.hpp"

namespace trust_import {

/// Заголовок, необходимый объявлению, и окно стандартов, в котором он доступен.
struct HeaderRequirement {
    std::string m_path;
    StandardRange m_range;
};

/// Неперенесённый C++-атрибут для диагностики (не входит в итоговый вывод).
struct AttributeFinding {
    std::string m_file;
    unsigned m_line = 0;
    unsigned m_column = 0;
    std::string m_entity;
    std::string m_attribute;
    std::string m_reason;
};

/// Перенесённый атрибут TrustLang.
struct TrustAttribute {
    std::string m_name;
};

/// Параметр функции/метода/конструктора.
struct ParamDecl {
    std::string m_name;
    std::string m_cpp_type;   ///< C++-тип как напечатал clang (для диагностик)
    std::string m_trust_type; ///< trust-тип после отображения
};

/// Вид сущности: определяет форму вывода.
enum class EntityKind { Class, Enum, Typedef, Function, Variable };

/// Один член нативного класса.
struct MemberDecl {
    enum class Kind { Constructor, Method, Field, StaticField, MemberType };

    Kind m_kind = Kind::Method;
    std::string m_name;
    std::string m_plain_name; ///< имя без сигила константности (`size` из `size^`)
    std::string m_cpp_type;   ///< C++-тип поля/возврата
    std::string m_trust_type; ///< trust-тип поля/возврата
    std::vector<ParamDecl> m_params;
    bool m_is_const = false;
    bool m_is_static = false;
    std::vector<CppStandard> m_visible_standards; ///< стандарты, где член виден
    StandardRange m_range;                        ///< диапазон видимости члена
    std::vector<TrustAttribute> m_attributes;     ///< перенесённые атрибуты
    std::string m_documentation;                  ///< документирующий комментарий C++ (ведущий)
    std::string m_trailing_documentation;         ///< хвостовой документирующий комментарий C++
};

/// Сущность модели.
struct Entity {
    EntityKind m_kind = EntityKind::Function;
    std::string m_cpp_qualified_name; ///< квалифицированное C++-имя (`ns::Cls`, `ns::freefn`)
    std::string m_trust_name;         ///< trust-имя (то же квалифицированное имя)
    bool m_is_operator = false;       ///< свободный оператор: trust-имя — системное dunder-имя без C++-цели
    std::string m_signature;          ///< сигнатура для различения перегрузок
    std::vector<ParamDecl> m_params;
    std::string m_cpp_return_type;
    std::string m_trust_return_type;
    std::string m_cpp_underlying_type; ///< для typedef и enum
    std::string m_trust_underlying_type;
    std::vector<MemberDecl> m_members;                 ///< для класса
    std::vector<std::string> m_template_params;        ///< типовые параметры шаблона
    std::vector<HeaderRequirement> m_required_headers; ///< заголовки и их окна, необходимые объявлению
    std::vector<TrustAttribute> m_attributes;          ///< перенесённые атрибуты
    std::vector<CppStandard> m_visible_standards;      ///< стандарты, где сущность видна
    /// Один диапазон видимости: разрыв в наборе стандартов для ОДНОЙ сигнатуры невыразим
    /// (компилятор отвергает повторное объявление того же trust-имени).
    StandardRange m_range;
    std::string m_documentation;          ///< документирующий комментарий C++ (ведущий)
    std::string m_trailing_documentation; ///< хвостовой документирующий комментарий C++
};

/// Ключ идентичности: квалифицированное имя + сигнатура. Один ключ — одна сущность.
[[nodiscard]] std::string entityKey(const Entity& entity);

/// Итоговая модель модуля.
struct ImportModule {
    std::vector<std::string> m_header_paths; ///< импортируемые корневые заголовки
    std::string m_module_path;               ///< логический путь модуля (`trust_mylib`)
    std::vector<std::string> m_links;        ///< библиотеки для `@[link(...)]`
    std::vector<CppStandard> m_requested_standards;
    std::vector<Entity> m_entities;
};

/// Доступность корневого заголовка в стандартах (окно будущего `@[include]`).
struct HeaderAvailability {
    std::string m_path;
    std::vector<CppStandard> m_standards;
};

/// Фрагмент одного прогона: сущности, видимые под одним стандартом.
struct Fragment {
    CppStandard m_standard;
    std::vector<Entity> m_entities;
    std::vector<AttributeFinding> m_findings;
};

} // namespace trust_import
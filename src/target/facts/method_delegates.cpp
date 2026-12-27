// Реализация хранилища делегатов нативных методов (см. заголовок).
#include "target/method_delegates.hpp"

#include <utility>

namespace trust {

namespace {

// Единый кодек формы доступа из spelling'а делегата ([fact.owner]): `operator[]`/`operator()` — C++-формы
// оператора; иное имя — вызов именованного члена. Многомерную подписочную форму кодоген
// выбирает по числу индексов (C++23), поэтому отдельный spelling не нужен.
[[nodiscard]] SubscriptForm subscriptFormFromMember(std::string_view delegate) noexcept {
    if (delegate == "operator[]") {
        return SubscriptForm::kSubscript;
    }
    if (delegate == "operator()") {
        return SubscriptForm::kCall;
    }
    if (delegate == "seq_at") {
        // Свободная рантайм-функция индексации (`trust::seq_at`): проверяемая, с отрицательным
        // отсчётом от конца. Делегат `%seq_at` — логический ключ целевого факта ([target.facts-owner]).
        return SubscriptForm::kFreeFunction;
    }
    return SubscriptForm::kMemberMethod;
}

} // namespace

void MethodDelegates::set(TypeId owner, std::string method, std::string delegate) {
    Binding binding;
    binding.form = subscriptFormFromMember(delegate);
    binding.cppName = std::move(delegate);
    m_byOwner[owner][std::move(method)] = std::move(binding);
}

const std::string* MethodDelegates::findByOwner(TypeId owner, std::string_view method) const noexcept {
    const auto it = m_byOwner.find(owner);
    if (it == m_byOwner.end()) {
        return nullptr;
    }
    const auto mit = it->second.find(std::string(method));
    return mit == it->second.end() ? nullptr : &mit->second.cppName;
}

SubscriptForm MethodDelegates::subscriptFormOf(TypeId owner, std::string_view method) const noexcept {
    const auto it = m_byOwner.find(owner);
    if (it == m_byOwner.end()) {
        return SubscriptForm::kMemberMethod;
    }
    const auto mit = it->second.find(std::string(method));
    return mit == it->second.end() ? SubscriptForm::kMemberMethod : mit->second.form;
}

} // namespace trust

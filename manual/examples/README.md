# Примеры для портирования (manual/examples)

Эти файлы поставляются вместе с руководством в каталоге `manual/examples` дистрибутива.
Здесь — полный рабочий код примеров; разделы руководства (§8 «Интеграция с C/C++») ссылаются на них.

Запуск (stdlib поставляется компилятором; локальный C/C++-заголовок лежит рядом, поэтому `-I .`):

```sh
trustc -I . --run <файл>.src
# либо собрать и запустить:
trustc -I . -o program <файл>.src && ./program
```

> Строки `# RUN:` / `# CHECK:` в `.src` — служебные метаданные тестового харнесса; для запуска
> примера они не нужны (это комментарии).

| Сценарий | Файлы |
|---|---|
| C-enum как ABI-тип (генерация, `@[export("TAG")@]`) | `cenum_codegen.src` |
| C-enum интероп с существующим заголовком (opaque enum) | `cenum_interop_run.src`, `legacy_enum.hpp` |
| `union` и битовые поля (без отдельных trust-типов) | `legacy_union_bits_run.src`, `legacy_union_bits.hpp` |
| C-callback: указатель на функцию (`@[reftype("ptr")@] Function<...>`) | `callback_c_function_pointer_run.src`, `legacy_callback.h` |
| Импорт нативного класса без обёртки (`::-`) | `native_alias_import_run.src` |
| Замена ОДНОГО метода внешнего C++-класса (тонкий C++-адаптер + `@[export@]`), остальные методы остаются C++ | `method_replace_adapter_run.src`, `legacy_checksum.hpp` |
| Визитор без CRTP (виртуальная диспетчеризация вместо `static_cast<D*>(this)`) | `visitor_no_crtp_run.src` |
| Нативный полиморфизм без объявленных баз: `~>` → runtime-`dynamic_cast` + `-Wunproven-downcast` | `cast_native_downcast_run.src`, `legacy_visitor.hpp` |
| Allocator-aware строка через алиас в заголовке проекта | `allocator_string_import_run.src`, `legacy_sass.hpp` |
| STL-классы без адаптера (`\\stdcpp\...`) | `stdcpp_run.src` |
| Линковка с внешней библиотекой (`@[link("m")@]`) | `link.src` |
| Адрес функции как значение (`&f`) | `lambda_function_address.src` |
| Владение внешним ресурсом (deleter, RAII) | `free.src` |
| Совместное/слабое владение (`shared`/`weak`) | `shared.src` |
| Групповой захват ссылок («нулевая стоимость» доступа к членам) | `with_group_capture.src` |
| Keyword-операторы проверки типа/членов и кастов (`is`/`has`/`implements`/`as`) | `keyword_macros_run.src` |
| Условная компиляция для разных систем (`@_OPTION_SWITCH_` по `@_TARGET_OS_`, без препроцессора) | `platform_select_run.src`, `platform_open.hpp` |
| Односимвольный строковый литерал в позиции `:Char` (все семьи, `:Char(...)`, аргумент, `push_back`, сравнение) | `string_single_char_literal_run.src` |
| Выбор реализации по feature-флагу (`@_OPTION_TRUE_`/`@_OPTION_FALSE_` с ``...``) | `feature_select_run.src` |
| Целевые value-макросы `@_TARGET_OS_`/`@_TARGET_CPP_STANDARD_` (проекции `--target`/`--cpp-standard`) | `stdcpp_filesystem.src` |
| Нативные C++-исключения: `e.what()` (`\\stdcpp\stdexcept`) | `exc_what.src` |
| rethrow (`throw;` → C++ `throw;`) нативного исключения из `{% %}` во внешний C++ `catch` | `rethrow_native.src` |
| Обратная связь: handle-API weak/shared (`has_value`/`reset`), истёкшая weak | `weak_liveness_api_run.src`, `weak_field_reset_projection_run.src` |
| Обратная связь: цепочка после разыменования (`(*r).field.method()`, `(*r).field[i]`) | `chain_member_after_deref_run.src` |
| Обратная связь: имя метода совпадает с DSL-макросом — dot-сигил `.has(...)` | `has_member_dot_ok.src` |
| Обратная связь: перенос C++ namespace в `Ns:: { ... }` (без перекрытия C-символа) | `cpp_namespace_round_migration_run.src` |
| Обратная связь: квалифицированный вызов `Ns::f` изнутри того же `Ns::` | `ns_qualified_call_run.src` |
| Семантика `std::span` (`subspan(first[,count])`/`first`/`last`) | `strspan_sub_semantics_run.src` |
| `std::string → std::string → std::filesystem::path` (нетранзитивный импорт, явная конверсия) | `strchar_to_std_string_recipe_run.src` |
| `ref<T>` в параметре-значении/касте `:T(x)` (копия значения) | `ref_param_value_run.src` |
| Ковариантность `shared<Derived>→shared<Base>` в аргументе конструктора | `shared_covariance_ctor_run.src` |
| In-place создание `shared` (`&* x := :T(args)`, без временного объекта/копии) | `shared_inplace_ctor_run.src` |
| In-place `AccessShared` (синхронизированная ссылка: `ref_from_emplace`/`ref_from_emplace_as<Owner, Actual>`) | `sync_shared_emplace_run.src` |
| Языковой `shared_from_this`/`weak_from_this` (`@[enable_shared_from_this@]`) | `shared_from_this_run.src` |
| Миграция intrusive `SharedImpl`/`SharedObj` (in-place `shared`, `weak`-обратные рёбра, ковариантный `detach`-аналог) | `shared_impl_migration_run.src` |
| Научная запись с целой мантиссой (`1e-12`, `2E+3`) | `float_sci_literal_run.src` |
| Смешанная сборка: TrustLang-модуль → `--static-lib` → существующий C++ ([pipeline.declarative]; см. §7.6) | `mixed_build_add.src`, `mixed_build_main.cpp` |
| Безопасные приёмы времени жизни представлений (view от параметра, возврат `shared`, перепривязка view) | `dependent_lifetime_recipe_run.src` |
| Обратная связь: прямой C++-ABI экспорт с `std::string` (`\\stdcpp\string()` + `@[export("ns::f")@]`) | `std_string_abi_export.src` |
| Обратная связь: `*p` для `ref<shared<T>>` (снятие одного уровня ссылки через `lock`, без копии хендла) | `ref_shared_deref_run.src` |
| Обратная связь: многострочный `##` doc-комментарий в теле класса | `doc_comment_multiline_class.src` |
| Обратная связь: метод на `const T&`-получателе помечен `@[const@]` | `const_ref_method_fixed.src` |
| Контейнер как `ref`-параметр: generic-алиас (`:Ints ::- :std::vector<Int32>`) и мутации из вызывающего | `ref_container_alias_run.src` |

Безопасная альтернатива `union` в самом языке — tagged union `:Variant` (см. раздел «Словари и наборы»).

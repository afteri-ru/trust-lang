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
| rethrow (`@throw;` → C++ `throw;`) нативного исключения из `{% %}` во внешний C++ `catch` | `rethrow_native.src` |

Безопасная альтернатива `union` в самом языке — tagged union `:Variant` (см. раздел «Словари и наборы»).
#!/usr/bin/env bash
# Интеграция: trust-import генерирует .src из C++-заголовка, результат сверяется с эталоном,
# а установленный trustc подтверждает контракт cpp_std и компилируемость поддерживаемых форм.
set -euo pipefail

TRUST_IMPORT=$1
WORK=$2
DATA=$3
TRUSTC=$4

rm -rf "$WORK"
mkdir -p "$WORK"
cp "$DATA/multistd.hpp" "$WORK/"
cd "$WORK"

fail() { echo "FAILED: $1" >&2; exit 1; }

# 1) Полный прогон по всем стандартам.
# Имя файла обязано совпадать с логическим путём модуля — этого требует trustc.
"$TRUST_IMPORT" multistd.hpp -o trust_multistd.src --module trust_multistd -q || fail "generation from multistd.hpp"
test -f trust_multistd.src || fail "module file not created"

grep -q '^\\\\trust_multistd;' trust_multistd.src || fail "module header line"
grep -q '@\[include("multistd.hpp")@\]' trust_multistd.src || fail "include attribute"

# Член, видимый только с C++17/C++20, обязан нести cpp_std; общий член — без атрибута.
grep -q 'cpp_std("c++17")' trust_multistd.src || fail "c++17-only member not marked with cpp_std"
grep -q 'cpp_std("c++20")' trust_multistd.src || fail "c++20-only member not marked with cpp_std"
grep -qE '^    \.always\^\(\): Int32 := \.\.\.;' trust_multistd.src || fail "unconditional member must not carry cpp_std"

# 2) Сверка с эталоном формата.
diff -u "$DATA/multistd.expected.src" trust_multistd.src || fail "output differs from reference"

# 3) Сужение набора стандартов меняет диапазоны: в наборе c++11..c++17 метод since17 виден только
#    в последнем стандарте, поэтому получает верхнюю границу.
"$TRUST_IMPORT" multistd.hpp -o narrow.src --module trust_multistd --std c++11,c++14,c++17 -q || fail "narrowed run"
grep -q 'cpp_std("c++17", "c++20")' narrow.src || fail "narrowed set must bound c++17-only member"
grep -q 'cpp_std("c++20")' narrow.src && fail "c++20-only member must not appear in a c++11..c++17 scan"

# 3a) Несмежный набор стандартов для одной сущности невыразим — явная ошибка, не тихий выбор.
set +e
"$TRUST_IMPORT" multistd.hpp -o gap.src --module trust_multistd --std c++11,c++20 -q 2> gap.err
GAP_RC=$?
set -e
test "$GAP_RC" -ne 0 || fail "non-contiguous standard set must fail"
grep -q 'non-contiguous C++ standards' gap.err || fail "unexpected gap diagnostic: $(cat gap.err)"

# 4) --emit-full-ranges печатает cpp_std даже при полном покрытии.
"$TRUST_IMPORT" multistd.hpp -o full.src --module trust_multistd --emit-full-ranges -q || fail "full-range run"
grep -q 'cpp_std("c++11")' full.src || fail "--emit-full-ranges must emit cpp_std"

# 5) --dry-run не создаёт файл.
"$TRUST_IMPORT" multistd.hpp -o dry.src --dry-run -q > dry.out || fail "dry run"
grep -q 'trust_multistd;' dry.out || fail "dry run must print the module"
test ! -f dry.src || fail "--dry-run must not write the module"

# 6) --no-classes убирает нативные классы.
"$TRUST_IMPORT" multistd.hpp -o noclass.src --module trust_multistd --no-classes -q || fail "--no-classes run"
grep -q 'native class:' noclass.src && fail "--no-classes must not emit native classes"
grep -q '::- %demo::Widget' noclass.src && fail "--no-classes must not emit the native class declaration"

# 7) Сгенерированный модуль ЦЕЛИКОМ компилируется trustc (форма `::-`).
grep -q ' ::- ' trust_multistd.src || fail "generator must emit the supported ::- import form"
"$TRUSTC" -q --cpp-standard c++20 --emit-cpp -I. trust_multistd.src -o module.cppt || fail "trustc rejects the generated module"
# Нативный класс — проекция C++-типа, а не генерируемая обёртка: ни `struct`, ни `class` для него
# не эмитится (проверяется на самом модуле, где объявлен только интерфейс).
grep -qE '^(struct|class) demo::Widget' module.cppt && fail "native class must not be re-declared as a wrapper"

# Семантика доступна импортёру: клиентский модуль использует тип и метод из сгенерированного модуля.
cat > client.src <<'CLIENT'
\\client;
\\trust_multistd();
@main():Int32 := { $w: demo::Widget := 0; $n: Int32 := $w.always(); return $n; }
CLIENT
"$TRUSTC" -q --cpp-standard c++20 --emit-cpp -I. client.src -o client.cppt || fail "importing module is unusable by a client"
grep -q 'demo::Widget w' client.cppt || fail "client must use the native C++ type directly"

# 8) Контракт cpp_std отвергает ИСПОЛЬЗОВАНИЕ члена, видимого только в позднем стандарте.
#    Проверка выполняется клиентом: объявление члена само по себе не диагностируется, а обращение
#    к нему под меньшим --cpp-standard отвергается.
cat > client20.src <<'CLIENT20'
\\client20;
\\trust_multistd();
@main():Int32 := { $w: demo::Widget := 0; $n: Int32 := $w.since20(); return $n; }
CLIENT20
set +e
"$TRUSTC" -q --cpp-standard c++17 --emit-cpp -I. client20.src -o client20.cppt 2> client20.err
RC20=$?
set -e
if [ "$RC20" -eq 0 ]; then
    fail "trustc must reject the c++20-only member under --cpp-standard c++17"
fi
grep -q 'since20 requires c++20 or newer' client20.err || fail "unexpected diagnostic: $(cat client20.err)"

# 9) Тот же клиент под --cpp-standard c++20 принимается: диапазон соответствует требованию.
"$TRUSTC" -q --cpp-standard c++20 --emit-cpp -I. client20.src -o client20ok.cppt || fail "c++20 member must be accepted under --cpp-standard c++20"

# 10) Справочные перечни — часть контракта CLI, без входного заголовка.
"$TRUST_IMPORT" --list-attributes > attributes.list || fail "--list-attributes"
grep -q 'virtual -> @\[virtual\]' attributes.list || fail "attribute catalogue must list the supported conversion"
grep -q 'nodiscard' attributes.list || fail "attribute catalogue must list unsupported attributes"
"$TRUST_IMPORT" --list-standards > standards.list || fail "--list-standards"
for standard_name in c++11 c++14 c++17 c++20 c++23 c++26; do
    grep -q "$standard_name" standards.list || fail "standards catalogue misses $standard_name"
done

# 11) Каждый поддерживаемый стандарт принимает сгенерированный модуль.
for standard_name in c++11 c++14 c++17 c++20 c++23 c++26; do
    "$TRUSTC" -q --cpp-standard "$standard_name" --emit-cpp -I. trust_multistd.src -o "module_${standard_name}.cppt" \
        || fail "generated module rejected under $standard_name"
done

# 12) Атрибуты: переносится только virtual; остальные перечисляются по одному разу и опускаются.
cp "$DATA/attributes.hpp" .
"$TRUST_IMPORT" attributes.hpp --module trust_attrs -o trust_attrs.src -q 2> attributes.err || fail "attribute import"
grep -q '@\[virtual@\] \.run\^(value: Int32): Int32 := \.\.\.;' trust_attrs.src || fail "virtual method must carry @[virtual]"
for unsupported_attr in nodiscard deprecated always_inline noreturn maybe_unused; do
    grep -q "C++ attribute '$unsupported_attr' not imported" attributes.err || fail "missing diagnostic for $unsupported_attr"
    grep -q "@\[$unsupported_attr@\]" trust_attrs.src && fail "$unsupported_attr must not be emitted"
done
test "$(grep -c "attribute 'nodiscard' not imported" attributes.err)" -eq 1 || fail "unsupported attribute diagnostics must be deduplicated across standards"
"$TRUSTC" -q --cpp-standard c++20 --emit-cpp -I. trust_attrs.src -o attrs_module.cppt || fail "module with converted virtual attribute"
cat > attrs_client.src <<'CLIENT'
\\attrs_client;
\\trust_attrs();
:Derived ::= :attrs::Service {
    @[override@] run(value:Int32):Int32 := { return value + 1; };
};
@main():Int32 := { $d: Derived := 0; return $d.run(2); }
CLIENT
"$TRUSTC" -q --cpp-standard c++20 --emit-cpp -I. attrs_client.src -o attrs_client.cppt || fail "client must override a native virtual method"

# 13) Несколько корней: функция из одного заголовка использует тип из другого; оба заголовка
#     обязаны попасть в объявление, транзитивные системные заголовки — нет.
cp "$DATA/header_types.hpp" "$DATA/header_api.hpp" .
"$TRUST_IMPORT" header_api.hpp header_types.hpp --std c++20 --module trust_headers -o trust_headers.src -q || fail "multi-header import"
awk '/# native function: hdr::take/{seen=1} seen{print} seen && /:= %hdr::take/{exit}' trust_headers.src > take.block
grep -q '@\[include("header_api.hpp")@\]' take.block || fail "function must include its declaring header"
grep -q '@\[include("header_types.hpp")@\]' take.block || fail "function must include the header owning its parameter type"
grep -q 'hdr::take(value: Int32): Int32' take.block || fail "alias parameter must resolve to its canonical type"
test "$(grep -c '@\[include("header_types.hpp")@\]' trust_headers.src)" -eq 2 || fail "required header must be attached only where needed"
"$TRUSTC" -q --cpp-standard c++20 --emit-cpp -I. trust_headers.src -o headers_module.cppt || fail "module with multiple root headers"

# 14) Окно стандарта заголовка выражается в @[include] и соблюдается компилятором.
cp "$DATA/std_window.hpp" .
"$TRUST_IMPORT" std_window.hpp --module trust_windowed -o trust_windowed.src -q 2> window.err || fail "standard-window import"
grep -q '@\[include("std_window.hpp", "c++17")@\]' trust_windowed.src || fail "header standard window missing"
"$TRUSTC" -q --cpp-standard c++20 --emit-cpp -I. trust_windowed.src -o window20.cppt || fail "header window must accept c++20"
cat > window_client.src <<'CLIENT'
\\window_client;
\\trust_windowed();
@main():Int32 := { $v: windowed::Value := 0; $n: Int32 := $v.get(); return $n; }
CLIENT
set +e
"$TRUSTC" -q --cpp-standard c++11 --emit-cpp -I. window_client.src -o window11.cppt 2> window11.err
WINDOW11_RC=$?
set -e
test "$WINDOW11_RC" -ne 0 || fail "header window must reject c++11 use"
grep -q 'requires c++17 or newer' window11.err || fail "unexpected header-window diagnostic: $(cat window11.err)"

# 15) Изменение переносимого атрибута между стандартами невыразимо одной декларацией.
cp "$DATA/attr_divergence.hpp" .
set +e
"$TRUST_IMPORT" attr_divergence.hpp --module trust_divergent -o trust_divergent.src -q 2> divergence.err
DIVERGENCE_RC=$?
set -e
test "$DIVERGENCE_RC" -ne 0 || fail "divergent imported attribute contract must fail"
grep -q 'different imported attribute contract in different C++ standards' divergence.err || fail "unexpected divergence diagnostic: $(cat divergence.err)"

# 16) Нативный шаблон класса: типовой параметр переносится в сигнатуры членов, модуль и клиент
#     с инстанциацией компилируются (форма соответствует поставляемым нативным шаблонам).
cp "$DATA/template_form.hpp" .
"$TRUST_IMPORT" template_form.hpp --std c++20 --module trust_tpl -o trust_tpl.src -q || fail "class template import"
grep -q '<T> tmpl::Box ::- %tmpl::Box<T> {' trust_tpl.src || fail "template declaration form"
grep -q '\.get^(): T := \.\.\.;' trust_tpl.src || fail "template return type"
grep -q '\.set(value: @\[reftype("ref")@\] T): Void := \.\.\.;' trust_tpl.src || fail "template reference parameter"
grep -q '\.peek(): @\[reftype("ptr")@\] T := \.\.\.;' trust_tpl.src || fail "template pointer return"
"$TRUSTC" -q --cpp-standard c++20 --emit-cpp -I. trust_tpl.src -o template_module.cppt || fail "template module"
cat > template_client.src <<'CLIENT'
\\template_client;
\\trust_tpl();
@main():Int32 := { $b: tmpl::Box<Int32> := 0; $v: Int32 := $b.get(); return $v; }
CLIENT
"$TRUSTC" -q --cpp-standard c++20 --emit-cpp -I. template_client.src -o template_client.cppt || fail "template client"
grep -q 'tmpl::Box<int32_t> b' template_client.cppt || fail "template client must instantiate the native template"

# 17) Документирующие комментарии C++ переносятся полностью (ведущие и хвостовые).
cp "$DATA/comments.hpp" .
"$TRUST_IMPORT" comments.hpp --std c++20 --module trust_comments -o trust_comments.src -q || fail "comments import"
grep -q '^## A widget\.$' trust_comments.src || fail "class leading doc comment missing"
grep -q '^## Second line with explanation\.$' trust_comments.src || fail "multiline class doc comment missing"
grep -q '^    ## Returns the size of the widget\.$' trust_comments.src || fail "method doc comment missing"
grep -q 'legacy: Int32 := \.\.\.; ##< Use size() instead\.' trust_comments.src || fail "trailing doc comment missing"
grep -q '^## Detailed explanation is preserved in full\.$' trust_comments.src || fail "free function doc comment missing"
"$TRUSTC" -q --cpp-standard c++20 --emit-cpp -I. trust_comments.src -o comments_module.cppt || fail "module with doc comments"

# 18) Член-типы и публичные унаследованные члены разворачиваются в импортируемый класс.
cp "$DATA/inherit.hpp" .
"$TRUST_IMPORT" inherit.hpp --std c++20 --module trust_inherit -o trust_inherit.src -q || fail "inheritance import"
grep -q ':value_type ::- :Int32;' trust_inherit.src || fail "member type alias missing"
awk '/# native class: inh::Derived/{seen=1} seen{print}' trust_inherit.src > derived.block
grep -q 'baseField: Int32 := \.\.\.;' derived.block || fail "inherited field missing in Derived"
grep -q 'baseMethod^(x: Int32): Int32 := \.\.\.;' derived.block || fail "inherited method missing in Derived"
grep -q 'baseMethod^(x: Int32, y: Int32): Int32 := \.\.\.;' derived.block || fail "own overload missing in Derived"
"$TRUSTC" -q --cpp-standard c++20 --emit-cpp -I. trust_inherit.src -o inherit_module.cppt || fail "module with inherited members and member type"

# 19) @[dependent@] выводится по типу/имени класса или метода (без CLI-аннотаций).
cp "$DATA/dependent.hpp" .
"$TRUST_IMPORT" dependent.hpp --std c++20 --module trust_dep -o trust_dep.src -q || fail "dependent inference import"
grep -Fq '@[dependent@]' trust_dep.src || fail "dependent attribute must be inferred"
awk '/# native class: dep::IterBox/{seen=1} seen{if ($0 ~ /# native class:/ && $0 !~ /IterBox/) exit; print}' trust_dep.src > iterbox.block
grep -Fxq '@[dependent@]' iterbox.block || fail "iterator-like class must be dependent"
grep -Fq '.begin(): @[reftype("ptr")@] Int32 := ...;' iterbox.block || fail "begin must be imported"
awk '/# native class: dep::Container/{seen=1} seen{if ($0 ~ /# native class:/ && $0 !~ /Container/) exit; print}' trust_dep.src > container.block
grep -Fq '.data^(): @[reftype("ptr")@] Char^ := ...;' container.block || fail "data view method must be imported"
grep -Fq '@[dependent@] .data^()' container.block || fail "data() returning pointer must be dependent"
grep -Fq '@[dependent@] .count^()' container.block && fail "plain count() must not be dependent"
"$TRUSTC" -q --cpp-standard c++20 --emit-cpp -I. trust_dep.src -o dep_module.cppt || fail "module with inferred dependent attributes"


# 20) Операторы C++ (член/свободные) и конверсия оператора Bool.
cp "$DATA/operators.hpp" .
"$TRUST_IMPORT" operators.hpp --std c++20 --module trust_operators -o trust_operators.src -q || fail "operators import"
grep -Fq '`[]`(i: Int32): Int32 := ...;' trust_operators.src || fail "operator[] missing"
grep -Fq '`==`(other: @[reftype("ref")@] ops::Num^): Bool := ...;' trust_operators.src || fail "member operator== missing"
grep -Fq '`+`(value: Int32): Int32 := ...;' trust_operators.src || fail "member operator+ missing"
grep -Fq 'Bool(): Bool := ...;' trust_operators.src || fail "conversion operator missing"
grep -Fq '_eq_(a: @[reftype("ref")@] ops::Num^, b: Int32): Bool := ...;' trust_operators.src || fail "free operator== missing"
"$TRUSTC" -q --cpp-standard c++20 --emit-cpp -I. trust_operators.src -o operators_module.cppt || fail "operators module"

# 21) Проекции: явное исключение непредставимого члена и синтез wrapper с ##-комментарием.
cp "$DATA/container.hpp" .
cat > projections.txt <<'RULES'
exclude container::Raw::begin
wrapper container::Raw::begin | .begin(): Int32 := %trust::raw_begin; | Wrapper generated by projection rule; see manual/trust-import.md
exclude container::Raw::end
RULES
"$TRUST_IMPORT" container.hpp --std c++20 --module trust_container --projections projections.txt -o trust_container.src -q || fail "projections import"
awk '/# native class: container::Raw/{seen=1} seen{if ($0 ~ /# native class:/ && $0 !~ /container::Raw/) exit; print}' trust_container.src > raw.block
grep -Fq '## Wrapper generated by projection rule; see manual/trust-import.md' raw.block || fail "projection wrapper comment missing"
grep -Fq '.begin(): Int32 := %trust::raw_begin;' raw.block || fail "projection wrapper declaration missing"
grep -Fq '.end()' raw.block && fail "excluded member end() must not be emitted"
grep -Fq '[reftype("ptr")@] Int32 := ...;' raw.block && fail "raw iterator begin() must be excluded"
"$TRUSTC" -q --cpp-standard c++20 --emit-cpp -I. trust_container.src -o container_module.cppt || fail "container module with projection"

echo "OK: trust-import integration"

# test/guards/fixture_subdir_layout
# Негативная фикстура subdir_layout_guard. Нарушает механические правила гейта:
#   A) TU в корне src/demo/ (в манифесте нет флага ROOT_TU);
#   B) подкаталог src/demo/misc/ не объявлен ни в INTERNAL_DIRS, ни в PUBLIC_DIRS.
# Гейт на этой фикстуре обязан завершаться ошибкой (selftest WILL_FAIL).

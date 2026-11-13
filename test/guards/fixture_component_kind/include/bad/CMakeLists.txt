# Фикстура для component_kind_guard (негативный self-test, WILL_FAIL).
# Намеренные нарушения:
#   A) include/orphan.cppm — C++-модульный файл вне компонента;
#   C) компонент `bad` объявлен KIND library, но не имеет SOURCES.
trust_component(bad
    KIND library
)
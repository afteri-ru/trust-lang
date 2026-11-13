# include/trust/CMakeLists.txt
# Компонент-декларация пространства имён `trust`: библиотечной цели нет; каталог содержит
# генерируемый заголовок версии `trust/version.h` (см. cmake/version.cmake) и README.
# Манифест объявлен для единообразия проверок среды сборки (public_api_guard).

trust_component(trust
    KIND declaration
    NO_LIB
)
# Сторонние компоненты

Зависимости подключаются через FetchContent с закреплённым SHA-256 (ADR-014), список версий —
ADR-008 «Уже подключены». Здесь лежат тексты лицензий, которые нужно распространять вместе с
движком, когда компонент встроен в двоичный файл.

| Компонент | Лицензия | Где используется | Текст |
|---|---|---|---|
| Noto Sans Regular (шрифт интерфейса, встроен в `vfengine.dll`) | SIL Open Font License 1.1 | `ui/` (ADR-034) | `NotoSans-OFL.txt` |
| RmlUi 6.3 (встроен в `vfengine.dll`) | MIT | интерфейс игр, `ui/game_ui` (ADR-064) | `RmlUi-LICENSE.txt` |
| FreeType 2.15.0 (встроен в `vfengine.dll`) | FreeType License | буквы интерфейса игр (ADR-064) | `FreeType-FTL.txt` |

Остальные зависимости (SDL3, Dear ImGui, flecs, yyjson, toml++, zstd, stb, Vulkan-Headers, volk, VMA,
vk-bootstrap, Tracy) — MIT, zlib, BSD, Apache-2.0 или public domain; их лицензии лежат в исходниках,
которые скачивает CMake (`build/*/_deps/`). Список с лицензиями показывает окно «О VoxForge».

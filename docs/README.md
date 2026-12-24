# Документация VoxForge

## Архитектура (как устроено и почему)
| Глава | Тема |
|---|---|
| [00-vision](architecture/00-vision.md) | цели, приоритеты, принципы P1–P10, не-цели, допущения |
| [01-overview](architecture/01-overview.md) | бинарники, слои, модули, кадр, структура репо |
| [02-cpp-rust-boundary](architecture/02-cpp-rust-boundary.md) | C ABI, «движок владеет состоянием», системы, hot reload |
| [03-ecs-and-simulation](architecture/03-ecs-and-simulation.md) | ECS, тик, фазы, tick LOD, детерминизм, команды, события |
| [04-voxel-world](architecture/04-voxel-world.md) | координаты, чанки 32³, палитры, каналы, правки, стриминг |
| [05-rendering](architecture/05-rendering.md) | Vulkan, мешинг, vertex pulling, MDI, срез по Z, свет, LOD |
| [06-world-systems](architecture/06-world-systems.md) | свет, клеточные автоматы, жидкости, навигация, физика, генерация |
| [07-threading-memory](architecture/07-threading-memory.md) | потоки, задачи, синхронизация, аллокаторы, профилирование |
| [08-persistence-content](architecture/08-persistence-content.md) | сейвы, контент TOML, бейк ассетов, моды |
| [09-ai-integration](architecture/09-ai-integration.md) | команды, JSON-RPC, MCP, ASCII-зрение, сценарии, реплеи |
| [10-game-modes](architecture/10-game-modes.md) | режимы, вариативность, игры в отдельных репозиториях |
| [11-voxel-editor](architecture/11-voxel-editor.md) | редактор воксельных моделей: функции, команды для ИИ, этапы (план) |
| [12-audio](architecture/12-audio.md) | звук: паки, события, источники, микшер, проверка через `audio.log` |

## Правила (как писать код)
[C++](rules/cpp.md) · [Rust](rules/rust.md) · [FFI](rules/ffi.md) ·
[Производительность](rules/performance.md) · [Процесс](rules/workflow.md)

## Прочее
- [Известные ошибки движков](antipatterns.md)
- [Журнал решений (ADR) и открытые вопросы](decisions.md)
- [Дорожная карта](roadmap.md)
- [Плейбуки для ИИ](ai/playbooks/)
- [Шаблон README модуля](module-readme-template.md)
- `generated/` — выгрузки реестров (`cargo xtask dump-api`; руками не правятся)

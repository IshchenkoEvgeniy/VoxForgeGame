# VoxForge

Воксельный движок на **C++20** с играми на **Rust**, рассчитанный на производительность,
вариативность и плотную интеграцию с ИИ-агентами.

Игры живут в своих репозиториях рядом с движком; первая — VoxColony (`../VoxColony`).
```
C:\games\VoxForgeGame   этот репозиторий: движок, крейты vf*, vfctl, vf-mcp
C:\games\VoxColony      игра: свой Cargo workspace, сценарии, контент, дизайн
```
Игры в коде движка нет. xtask движка подключает её через `--game-dir`, `VF_GAME_DIR` или
находит соседнюю `../VoxColony`. В самой игре `cargo xtask ...` вызывает xtask движка (ADR-020).

> Статус: **фаза 1 готова.** Движок загружает Rust-игру; есть фиксированный тик,
> структурные логи, Tracy и горячая перезагрузка. Реестр команд со схемами, JSON-RPC,
> `vfctl`, MCP-сервер и headless-сценарии работают. Дальше фаза 2: ECS и системы
> (`docs/roadmap.md`).

## Быстрый старт
```
cargo xtask run                 # сборка движка и игры (первый раз ~2 мин: SDL3, Tracy) и запуск окна
cargo xtask watch               # то же + правка Rust-кода игры перезагружает её на лету
cargo xtask test                # все проверки (часть из них — на подключённой игре)
cargo xtask run --headless -- --max-ticks 300
cargo xtask scenario            # сценарии движка и игры
```
Управление работающим движком (в dev-сборке RPC включён):
```
target/debug/vfctl.exe launch --headless --paused   # движок в фоне (игра: --game <dll>)
target/debug/vfctl.exe step 60                      # 60 тиков
target/debug/vfctl.exe call resource.get '{"name":"core:time"}'
target/debug/vfctl.exe log --level info --limit 20
target/debug/vfctl.exe shutdown
```
Claude Code подхватывает MCP-сервер `vf-mcp` из `.mcp.json`: инструменты `engine_launch`,
`sim_step`, `log_read` и все остальные команды из реестра, включая команды загруженной игры.
Логи: `logs/latest.jsonl` (JSON Lines). Профайлер: запустите Tracy 0.15 GUI и подключитесь к
`127.0.0.1` (в dev-сборке профилирование включается при подключении).

## Ключевые идеи
- **Движок владеет состоянием, игра — логикой.** Rust-модуль без состояния, поэтому
  работает горячая перезагрузка, сохранение и инспекция через схемы.
- **Узкий C ABI** (`engine/include/vf/vf_api.h`) с пакетными вызовами.
- **Data-oriented:** кубические чанки 32³ с палитрами и каналами, ECS (flecs),
  binary greedy мешинг, vertex pulling, GPU-куллинг и MDI на Vulkan 1.3.
- **Детерминированная симуляция** с фиксированным тиком и tick LOD; все изменения
  идут через команды, поэтому есть реплеи и ИИ-управление.
- **ИИ-first:** реестр команд со схемами, JSON-RPC, MCP-сервер, headless-сценарии,
  ASCII-срезы мира.

## Документация
Начните с [`docs/README.md`](docs/README.md). Правила для ИИ-агентов —
[`AGENTS.md`](AGENTS.md) (Claude Code читает [`CLAUDE.md`](CLAUDE.md)).

Визуальный стиль — как в Vintage Story; платформа — Windows; мультиплеер (кооператив)
запланирован на фазу 8.

## Требования (план)
Windows 10/11 x64 · Visual Studio 2026 (C++) · CMake 3.28+ · Rust (версия в
`rust-toolchain.toml`, rustup поставит сам) · с фазы 4: Vulkan SDK 1.3+ и GPU с Vulkan 1.3.

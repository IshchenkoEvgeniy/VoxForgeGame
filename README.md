# VoxForge

Воксельный движок на **C++20** с играми на **Rust**, рассчитанный на производительность,
вариативность и плотную интеграцию с ИИ-агентами.

Первая игра: 3D-воксельная колония (вдохновители RimWorld и Dwarf Fortress) с режимом
приключения от лица одного персонажа.

> Статус: **фаза 1 готова.** Движок загружает Rust-игру; есть фиксированный тик,
> структурные логи, Tracy и горячая перезагрузка. Реестр команд со схемами, JSON-RPC,
> `vfctl`, MCP-сервер и headless-сценарии работают. Дальше фаза 2: ECS и системы
> (`docs/roadmap.md`).

## Быстрый старт
```
cargo xtask run                 # сборка всего (первый раз ~2 мин: качаются SDL3 и Tracy) и запуск окна
cargo xtask watch               # то же + правка games/colony/src/*.rs перезагружает игру на лету
cargo xtask test                # все проверки
cargo xtask run --headless -- --max-ticks 300
cargo xtask scenario            # сценарии из scenarios/
```
Управление работающим движком (в dev-сборке RPC включён):
```
target/debug/vfctl.exe launch --headless --paused   # движок в фоне
target/debug/vfctl.exe step 60                      # 60 тиков
target/debug/vfctl.exe call colony.say '{"text":"привет"}'
target/debug/vfctl.exe log --contains colony
target/debug/vfctl.exe shutdown
```
Claude Code подхватывает MCP-сервер `vf-mcp` из `.mcp.json`: инструменты `engine_launch`,
`sim_step`, `log_read`, `colony_say` и все остальные команды из реестра.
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

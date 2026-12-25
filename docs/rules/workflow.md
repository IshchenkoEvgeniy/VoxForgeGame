# Процесс разработки

## Единая точка входа: `cargo xtask`
| Команда | Что делает |
|---|---|
| `cargo xtask build [--config dev\|debug\|release]` | CMake (движок + хост) + cargo (крейты vf, инструменты, подключённая игра) + шейдеры + бейк |
| `cargo xtask run [--game-dir <игра>] [--world name] [--headless]` | сборка и запуск (игра — соседний репозиторий, ADR-020) |
| `cargo xtask watch` | пересборка игры и шейдеров при изменении, hot reload |
| `cargo xtask test` | C++ doctest + cargo test + content-check + check-api + check-layers |
| `cargo xtask scenario <path\|all> [--perf]` | headless-сценарии, JSON-отчёт |
| `cargo xtask bench [--compare]` | бенчмарки и сравнение с baseline |
| `cargo xtask fmt` / `lint` | clang-format, rustfmt / clang-tidy, clippy |
| `cargo xtask check-api` | сверка vf_api.h (C) и rust/vf-sys: размеры, смещения, константы |
| `cargo xtask package` | папка и .zip для игроков: `target/package/` |
| `cargo xtask dump-api` | реестр команд → docs/generated (компоненты и ошибки — с фазы 2) |

`scenario` и `dump-api` работают с фазы 1 (`--perf` и `bench` — с фазы 2); `test` запускает всё, включая сценарии.

## Определение готовности (Definition of Done)
1. Собирается без предупреждений в `dev` и `release`.
2. `cargo xtask test` зелёный.
3. Новая механика покрыта **сценарием** (поведение), горячий код — **бенчмарком**.
4. Бюджеты из `performance.md` не нарушены (`scenario --perf`, `bench --compare`).
5. Обновлены: README модуля (если поменялись инварианты или API), архитектурная глава
   (если поменялось устройство), `docs/decisions.md` (если принято значимое решение).
6. Новые команды и запросы имеют doc и схему (видны в `cmd.list`).

## Git
- Ветка на задачу: `feat/<кратко>`, `fix/<кратко>`, `perf/<кратко>`, `docs/<кратко>`.
- Коммиты в стиле Conventional Commits: `feat(world): palette shrink on save`.
- Мелкие коммиты, каждый собирается.
- Большие бинарные исходники (текстуры, модели) идут через Git LFS.

## Решения
- Значимое решение (новая зависимость, изменение формата, ABI, инварианта, алгоритма
  ядра) записывается ADR-записью в `docs/decisions.md`: контекст, решение,
  альтернативы, последствия.

## Документация
- Архитектура — `docs/architecture/` (как устроено и почему).
- Правила — `docs/rules/` (как писать код).
- Рецепты — `docs/ai/playbooks/` (как сделать типовую задачу).
- Сгенерированное — `docs/generated/` (не править руками).
- README модуля — инварианты и горячие пути рядом с кодом.

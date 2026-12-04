# Правила Rust (rust/, tools/, xtask/ и код игр)

## Общее
- Edition 2024, стабильный toolchain (версия зафиксирована в `rust-toolchain.toml`).
- `cargo clippy -- -D warnings` чисто, `rustfmt` обязателен.
- В dev-профиле зависимости собираются с `opt-level = 3`, свой код с `opt-level = 1`,
  чтобы игра была играбельна в отладке.

## Игровой код (репозитории игр)
- **Состояние только в движке:** компоненты, ресурсы, каналы (см. архитектуру, глава 02).
  Запрещены `static mut`, `thread_local!`, `OnceLock`/`lazy_static` с изменяемым
  состоянием, глобальные `Mutex`. Иначе ломается hot reload.
- Компоненты: `#[derive(Component)] #[repr(C)]`, `Copy`, только POD и типы `vf`
  (`Entity`, `StringId`, `Tick`, `IVec3`, id реестров). Строки — `StringId`,
  списки — сущности-дети или связи.
- Системы — свободные функции `fn(&mut SysCtx, Iter<Q>) -> vf::Result<()>`, объявляются
  билдером `app.system::<Q>(name, phase)` (ADR-023). Доступ к компонентам задаёт тип запроса
  (`Read`, `Write`, `OptRead`, `OptWrite`), к ресурсам — `.res` / `.res_mut`. Атрибута
  `#[system]` нет.
- Изменение мира извне системы (UI, ввод) только через команды (`impl vf::Command`).
- Никаких своих потоков, `rayon`, `tokio` в игре. Параллелизм — `vf::jobs`.
- Случайность только `ctx.rng(stream)`. Время только `SimTime`. Никакого `Instant::now()`
  в логике.
- Коллекции в логике: `vf::collections::DetHashMap` (детерминированный хэш) или
  `BTreeMap`. Итерация по `std::collections::HashMap` в логике запрещена (clippy-lint
  проекта `disallowed_types`).
- Временные буферы — `ctx.frame_vec()` (кадровая арена) вместо `Vec::new()` в горячих
  системах.
- Ошибки: `Result<_, vf::Error>`. `unwrap()`/`expect()` в игровом коде только с
  комментарием, почему невозможно. Паника ловится движком, но отключает систему.

### Что из этого уже есть (фазы 1–2)
Пример целиком: `game/src/lib.rs` в репозитории VoxColony.
- **Системы** — `app.system::<(Write<A>, Read<B>)>("ns:name", Phase::Tick)` и цепочка
  `.every(n)`, `.with::<C>()`, `.without::<C>()`, `.res::<R>()`, `.res_mut::<R>()`,
  `.after("ns:x")`, `.before("ns:y")`, `.exclusive()`, `.grain(rows)`, затем `.run(f)`.
  `f: fn(&mut SysCtx, Iter<Q>) -> vf::Result<()>` вызывается раз на таблицу. `Q = ()` —
  система без сущностей. Ресурс, не объявленный в `.res`/`.res_mut`, недоступен (кроме
  `core:*`). Пример запроса — в главе 02, «Системы».
- **Компоненты** — схема + `impl vf::Component { const NAME }`, регистрация
  `app.component::<T>()`. Тег — структура без полей. Структурные изменения из системы:
  `ctx.spawn/set/remove/destroy` (применяются после фазы). Чтение компонента чужой сущности
  (`ctx.get`) требует объявления: столбец запроса или `.lookup::<C>()` на билдере.
- **Параллельность** — системы уже идут параллельно (куски таблиц, волны по конфликтам).
  Дополнительно: `vf::jobs::parallel_for(ctx, count, grain, |range| ...)` внутри системы
  (замыкание пишет только свой диапазон) и `vf::jobs::spawn(Priority::Low, move || ...)` для
  фоновой работы вне тика. Логи и `ctx.submit` из систем движок выводит в детерминированном
  порядке после волны.
- **Схема** — `#[derive(Clone, Copy, vf::Schema)]` + `#[repr(C)]`. Поля: числа, `bool`,
  `StringId`, `IVec3`/`Vec3`/`DVec3`/`IBox`, массивы `[T; N]`. Атрибуты: `#[vf(name = "...")]`
  на структуре, `#[vf(default = <const expr>)]` и `#[vf(renamed_from = "old")]` на полях.
  Doc-комментарии становятся описаниями в `cmd.describe` и MCP — пишите их всегда.
- **Ресурс** — схема + `Default` + `impl vf::Resource { const NAME = "ns:name" }`, имя в
  `#[vf(name)]` совпадает с `NAME`. Регистрация `app.resource::<T>()`, доступ
  `ctx.resource::<T>()` / `ctx.resource_mut::<T>()`. Значение живёт в движке и переживает
  hot reload (изменённая структура мигрирует по именам полей).
- **Команда** — схема аргументов + `impl vf::Command` (`NAME = "ns.verb_object"`, `KIND`,
  `validate`, `apply`). Ошибки валидации — `vf::Error::validation("что не так и как
  исправить")`. Регистрация `app.command::<T>()`; из системы — `ctx.submit(&cmd)`
  (применится в начале следующего тика).

## Крейт vf (безопасная обёртка)
- Весь `unsafe` сосредоточен в `vf` и `vf-sys`. В играх стоит `#![deny(unsafe_code)]`
  (не `forbid`: макрос `vf::export_game!` локально разрешает `#[unsafe(no_mangle)]`).
- Каждый `unsafe` блок снабжается комментарием `// SAFETY:` с обоснованием.
- Хендлы — newtype (`Entity(u64)`, `ChunkHandle`, `ComponentId<T>` с фантомным типом).
- Экспортируемые `extern "C"` функции генерируются макросами и **всегда** обёрнуты в
  `catch_unwind`.

## Инструменты (tools/*, xtask)
- Здесь можно `tokio`, `serde`, `clap`, `anyhow`: это обычные приложения. Сейчас
  используются только `serde_json` и `toml` (ADR-018). В `rust/vf*` и в играх их нет.
- `xtask` — единственная точка входа для задач разработки. Новая задача добавляется
  подкомандой `cargo xtask <name>`, а не отдельным скриптом.

## Именование
Стандартное для Rust. Имена компонентов, команд и типов контента в реестре:
`"<namespace>:<snake_name>"` (`mygame:needs`); команды `"<namespace>.<verb_object>"`
(`mygame.designate_mine`).

## Тесты
- Юнит-тесты логики без движка, где возможно (чистые функции).
- Поведение проверяется сценариями (`scenarios/`, крейт `vf-test`) в headless-движке.

# Добавить компонент и систему (Rust)

1. Компонент в `game/src/<area>/components.rs` репозитория игры:
   ```rust
   /// Thirst of a creature: 0 = quenched, 1 = dying.
   #[derive(Clone, Copy, Default, vf::Schema)]
   #[repr(C)]
   #[vf(name = "mygame:thirst")]
   pub struct Thirst {
       pub value: f32,
       #[vf(default = 0.01)]
       pub rate: f32,
   }
   impl vf::Component for Thirst {
       const NAME: &'static str = "mygame:thirst";
   }
   ```
   Только POD-поля и типы `vf` (см. `docs/rules/rust.md`). Тег — структура без полей.
2. Система — свободная функция:
   ```rust
   const THIRST_EVERY: u32 = 10;
   fn thirst_grow(ctx: &mut vf::SysCtx, rows: vf::Iter<vf::Write<Thirst>>) -> vf::Result<()> {
       let dt = ctx.dt() * THIRST_EVERY as f32; // each entity is visited once per THIRST_EVERY ticks
       for t in rows {
           t.value = (t.value + t.rate * dt).min(1.0);
       }
       Ok(())
   }
   ```
   - Подумайте о частоте (`every`): решения редко, исполнение часто.
   - Структурные изменения только через `ctx.spawn/set/remove/destroy` (применяются после фазы).
   - Нельзя: свои потоки, `HashMap`-итерация, `Instant::now`, статическое состояние.
3. Регистрация в `Game::init` (компоненты и ресурсы раньше систем, которые их используют):
   ```rust
   app.component::<Thirst>()?;
   app.system::<vf::Write<Thirst>>("mygame:thirst_grow", vf::Phase::Tick)
       .every(THIRST_EVERY)
       .with::<Creature>()
       .run(thirst_grow)?;
   ```
   Нужен ресурс — объявите его (`.res::<R>()` / `.res_mut::<R>()`), иначе `ctx.resource`
   вернёт ошибку.
4. Hot reload (`cargo xtask watch`) или перезапуск. Проверка:
   `ecs.query {"with": ["mygame:thirst"], "fields": ["mygame:thirst"]}` и `systems.list`
   (порядок, термы, ресурсы).
5. Сценарий, который проверяет поведение (пример: `scenarios/hunger.scenario.toml` в VoxColony),
   плюс `[perf]`, если система идёт по многим сущностям.
6. Если меняете layout существующего компонента, проверьте, что миграция по полям
   работает (новые поля имеют `#[vf(default = ...)]`, переименованные — `renamed_from`).

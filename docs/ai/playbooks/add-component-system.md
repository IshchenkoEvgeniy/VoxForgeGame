# Добавить компонент и систему (Rust)

1. Компонент в `game/src/<area>/components.rs` репозитория игры:
   ```rust
   #[derive(Component, Clone, Copy, Default)]
   #[repr(C)]
   #[vf(name = "mygame:thirst", version = 1)]
   pub struct Thirst { pub value: f32, pub rate: f32 }
   ```
   Только POD-поля и типы `vf` (см. `docs/rules/rust.md`).
2. Система в `systems.rs`:
   ```rust
   #[system(phase = Tick, every = 10)]
   fn thirst_grow(it: Iter<(Write<Thirst>,)>, time: Res<SimTime>) {
       for (t,) in it { t.value = (t.value + t.rate * time.dt * 10.0).min(1.0); }
   }
   ```
   - Подумайте о частоте (`every`): решения редко, исполнение часто.
   - Структурные изменения только через `Commands`.
   - Нельзя: свои потоки, `HashMap`-итерация, `Instant::now`, статическое состояние.
3. Регистрация в `register()` модуля: `app.component::<Thirst>().system(thirst_grow);`
4. Hot reload (`cargo xtask watch`) или перезапуск. Проверка: `ecs.query { filter: "mygame:thirst" }`.
5. Сценарий, который проверяет поведение, плюс `--perf`, если система идёт по многим
   сущностям.
6. Если меняете layout существующего компонента, проверьте, что миграция по полям
   работает (новые поля имеют `#[vf(default=...)]`), и поднимите `version`.

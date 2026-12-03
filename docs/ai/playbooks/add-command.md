# Добавить команду или запрос

**Команда** меняет мир: она применяется между тиками и попадает в журнал
`logs/commands.jsonl` (из него строятся реплеи). **Запрос** (`CommandKind::Query`) только
читает и в журнал не пишется. Живой пример: `colony.say` в `game/src/lib.rs` репозитория VoxColony.

1. Аргументы — структура со схемой. Doc-комментарий структуры становится описанием
   команды и MCP-инструмента, doc-комментарии полей — описаниями параметров:
   ```rust
   /// Помечает блоки в параллелепипеде для копки.
   #[derive(Clone, Copy, Debug, vf::Schema)]
   #[repr(C)]
   #[vf(name = "mygame.designate_mine")]
   pub struct DesignateMine {
       /// Область [[min], [max]), max не включается.
       pub area: vf::IBox,
       /// Приоритет 1..=5.
       #[vf(default = 3)]
       pub priority: u8,
   }
   ```
2. Поведение:
   ```rust
   impl vf::Command for DesignateMine {
       const NAME: &'static str = "mygame.designate_mine";
       const EXAMPLE: &'static str = r#"{"area": [[0,0,0],[4,4,4]], "priority": 3}"#;
       // const KIND: vf::CommandKind = vf::CommandKind::Query;   // для запросов

       fn validate(&self, _ctx: &mut vf::CmdCtx) -> vf::Result<()> {
           if !(1..=5).contains(&self.priority) {
               return Err(vf::Error::validation(format!("'priority' must be in 1..=5, got {}", self.priority)));
           }
           Ok(())
       }

       fn apply(&self, ctx: &mut vf::CmdCtx, out: &mut vf::JsonOut) -> vf::Result<()> {
           // состояние меняется через ресурсы (ctx.with_resource_mut), позже через компоненты и правки вокселей
           out.begin_object().field_u64("designated", 0).end_object();
           Ok(())
       }
   }
   ```
3. Регистрация в `Game::init`: `app.command::<DesignateMine>()?;`.
4. Ошибки валидации пишите так, чтобы вызывающий понял, **что исправить**. Неизвестные
   поля, неверные типы и выход за диапазон типа движок отклоняет сам, ещё до `validate`.
5. Проверка:
   - `vfctl describe mygame.designate_mine` (или MCP `cmd_describe`): схема и описание на месте;
   - вызов: `vfctl call mygame.designate_mine '{...}'` (или MCP-инструмент
     `mygame_designate_mine`), затем запрос состояния (`resource.get`, позже `view.ascii_slice`);
   - сценарий в `scenarios/<game>/` с успешным вызовом и `expect_error` на неверные аргументы
     (`docs/ai/playbooks/write-scenario.md`).
6. `cargo xtask dump-api` обновляет `docs/generated/commands.md`. `cargo xtask test`
   падает, если справка устарела.

Встроенные команды движка (C++) описаны в `engine/src/command/builtin.cpp`. Там же схема
параметров написана вручную. Новая встроенная команда добавляется в `register_builtin_commands`.

# Добавить команду или запрос

Команда меняет мир (идёт в журнал, применяется в BeginTick). Запрос только читает.

1. Rust (игровая команда):
   ```rust
   /// Пометить блоки в параллелепипеде для копки.
   #[command(name = "colony.designate_mine", ai_exposed, undoable)]
   pub struct DesignateMine { pub area: IBox, pub priority: u8 }

   impl Command for DesignateMine {
       fn validate(&self, w: &WorldView) -> Result<(), CmdError> {
           if self.area.volume() > 65_536 { return Err(CmdError::invalid("area too large (max 65536)")); }
           Ok(())
       }
       fn apply(&self, ctx: &mut CmdCtx) -> CmdResult { /* правки через ctx.voxels() */ }
   }
   ```
   Запрос: `#[query(name = "colony.list_colonists")]` + `impl Query { fn run(&self, w: &WorldView) -> Result<Json, _> }`.
2. Doc-комментарий обязателен: он становится описанием MCP-инструмента.
3. Ошибки валидации пишите понятными фразами с подсказкой, что исправить.
4. Регистрация: `app.command::<DesignateMine>()`.
5. Проверка: `vfctl call cmd.describe colony.designate_mine`, затем вызов, затем запрос
   состояния или `view.ascii_slice`.
6. `cargo xtask dump-api` обновляет `docs/generated/commands.md`.

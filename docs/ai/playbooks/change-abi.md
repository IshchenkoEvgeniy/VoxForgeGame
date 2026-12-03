# Изменить C ABI (vf_api.h)

1. Прочитайте `docs/rules/ffi.md` целиком.
2. **Совместимое изменение:** новая функция в **конец** `VfEngineApi`, новое поле в конец
   структуры с `struct_size`. Повысьте `VF_ABI_MINOR`.
3. **Ломающее изменение** (удаление, переименование, смена сигнатуры или порядка):
   остановитесь и согласуйте с владельцем проекта. Затем `VF_ABI_MAJOR++` и ADR-запись
   в `docs/decisions.md`.
4. Если функцию можно вызывать в цикле, сразу сделайте пакетный вариант.
5. Реализация в `engine/src/api/`: `noexcept`, валидация в dev, `last_error`.
6. Зеркало в `rust/vf-sys/src/lib.rs` + оба списка layout dump (`engine/tests/api_layout_dump.c`,
   `vf_sys::layout::dump`) → безопасная обёртка в `rust/vf` → `cargo xtask check-api`.
7. Тест вызова со стороны Rust (`rust/vf/tests`).

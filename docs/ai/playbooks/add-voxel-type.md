# Добавить тип вокселя

Код движка не меняется: это чистый контент.

> Сейчас (фаза 4, W3) работают ключи `inherits`, `abstract`, `solid`, `opaque`, `full_cube`,
> `fluid`, `climbable`, `hardness`, `light`, `light_filter`, `ascii`, `properties`, `default`.
> Неизвестный ключ — ошибка с файлом и строкой. `textures` появится с рендером мира (фаза 5),
> игровые данные вроде `drops` — со схемами контента игры. Команд `content.*` ещё нет: паки задаются
> при запуске, `--content <папка пака>`, список типов даёт `world.voxel_types`. Примеры:
> `engine/tests/content/`.

1. Создайте или дополните `content/<pack>/voxels/<group>.toml`:
   ```toml
   [granite]
   inherits = "core:stone_base"      # твёрдость, звук, nav-флаги
   textures = { all = "granite" }    # content/<pack>/textures/granite.png
   hardness = 4.0
   ascii = "#"                       # символ для view.ascii_slice
   drops = [{ item = "core:granite_rock", count = 1 }]
   ```
2. Если нужны свойства состояния (ориентация, стадии), добавьте `properties = { axis = ["x","y","z"] }`
   и, если первое значение не подходит по умолчанию, `default = { axis = "y" }`.
3. Если тип светится: `light = [r, g, b]` (0–15).
4. `cargo xtask test` (там же content-check) или `vfctl call content.validate`.
5. В работающем движке: `content.reload` → `world.set_voxels` новым типом → `view.screenshot`.
6. Если тип участвует в механике, добавьте сценарий (см. write-scenario.md).

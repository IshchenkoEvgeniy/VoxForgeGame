# Добавить тип вокселя

Код движка не меняется: это чистый контент.

1. Создайте или дополните `content/<pack>/voxels/<group>.toml`:
   ```toml
   [granite]
   inherits = "core:stone_base"      # твёрдость, звук, nav-флаги
   textures = { all = "granite" }    # content/<pack>/textures/granite.png
   hardness = 4.0
   ascii = "#"                       # символ для view.ascii_slice
   drops = [{ item = "core:granite_rock", count = 1 }]
   ```
2. Если нужны свойства состояния (ориентация, стадии), добавьте `properties = { axis = ["x","y","z"] }`.
3. Если тип светится: `light = [r, g, b]` (0–15).
4. `cargo xtask test` (там же content-check) или `vfctl call content.validate`.
5. В работающем движке: `content.reload` → `world.set_voxels` новым типом → `view.screenshot`.
6. Если тип участвует в механике, добавьте сценарий (см. write-scenario.md).

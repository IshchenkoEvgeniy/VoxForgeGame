# Построить воксельную модель

Модели агент строит рецептом, а не воксель за вокселем: рецепт короткий, его легко править, и
из него модель пересобирается целиком (глава 11, ADR-032). Всё работает в headless-движке без
игры: `engine_launch {game: "none"}` в `vf-mcp` или `vfctl launch --headless --paused`.

1. Напишите рецепт (TOML). Образец — `scenarios/engine/recipes/stool.recipe.toml`.
   - `[model]`: `name`, `voxel_size` (метров на воксель, по умолчанию 1/16), `palette`
     (`"default"` — 32 именованных цвета: `wood`, `skin`, `red`…; `"empty"`).
   - `[params]`: размеры и цвета, которые захочется менять.
   - `[[step]]`: `cmd` — команда `model.*`, `args` — её параметры без `model`.
     Параметры команды смотрите в `cmd_describe`.
   - В `args`: `"$p"` — значение параметра, `"=w - 1"` — число из выражения (`+ - * / // %`,
     `min max abs floor ceil round sqrt`), `"leg_{i}"` — подстановка внутри строки.
   - `repeat = 4` выполняет шаг 4 раза с переменной `i` = 0..3.
   - Шагами могут быть: `model.palette.set`, `model.part.add/remove/set`, `model.set_voxels`,
     `model.fill_box`, `model.primitive`, `model.line`, `model.brush`, `model.flood_fill`,
     `model.paint`, `model.select`, `model.selection.delete/paint`, `model.transform_selection`.
2. Запустите: `model.recipe.run {text: "<рецепт>"}` или `{file: "<путь>"}`, параметры можно
   переопределить через `params: {w: 12}`. Ошибка называет строку и шаг, а недостроенная модель
   не остаётся открытой.
3. Посмотрите на результат текстом:
   - `model.projection {view: "front" | "right" | "top"}` — силуэт и цвета;
   - `model.ascii_slice {axis, layer}` — срез;
   - `model.stats` — размеры, цвета, части, связность (висящие куски).
   - `view.screenshot {path: "x.png", view: "turntable4"}` — картинка 4 ракурсов с затенением и
     AO (нужна видеокарта); откройте её и посмотрите. Текстовые запросы дешевле и точнее для
     размеров, картинка — для общего вида.
   - `view.render {path: "x.png"}` — с материалами и светом; `{path: "x.gif", clip: "walk"}` — анимация;
   - `model.check` — нет ли частей, которые мерцают друг сквозь друга;
   Соглашения: Y вверх, модель смотрит в +Z.
4. Не то — поправьте рецепт или параметры, закройте модель (`model.close`) и запустите снова.
   Мелкую правку можно сделать командой поверх модели и отменить `model.undo`.
5. Сохраните: `model.save {path: "<папка>/<имя>.vfmodel.toml"}` (рядом появится
   `.vfmodel.bin`). Проверка: `model.open` того же пути даёт тот же `model.hash`.
6. Рецепт из модели, которую правили командами: `model.recipe.record {path: "<имя>.recipe.toml"}`.
   Работает для моделей из `model.new` и `model.recipe.run`, но не для открытых из файла.
   Операции над выделением пока не записываются.
7. Для MagicaVoxel: `model.export {path: "<имя>.vox"}` и `model.import`. Ограничения `.vox`: 255
   цветов, 256 вокселей по оси, имена цветов не сохраняются.

Механику, которую закрепляете, проверьте сценарием (`write-scenario.md`): закрепите `model.hash`.

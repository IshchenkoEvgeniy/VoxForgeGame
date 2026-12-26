# AGENTS.md — правила для ИИ-агентов (любая модель)

VoxForge — воксельный движок на C++20 (`engine/`) для игр на Rust. Игры живут в своих
репозиториях рядом с движком (первая — `../VoxColony`), здесь кода игр нет (ADR-020).
Документация на русском, код и комментарии на английском.

## Перед любой задачей
1. Прочитайте `docs/README.md` и главу архитектуры, относящуюся к задаче.
2. Прочитайте `README.md` модуля, который меняете (инварианты!).
3. Проверьте `docs/roadmap.md`: что уже реализовано. **Не выдумывайте API**: если функции
   нет в `vf_api.h`, крейте `vf` или в `cmd.list`, значит её нет.

## Золотые правила (нарушение = ошибка, даже если «работает»)
1. **Движок не знает игру.** В `engine/` нет игровых понятий (колонист, голод, шахта).
   Механизмы в движке, политика в игре.
2. **Движок владеет состоянием.** В Rust-игре нет `static mut`, `thread_local`, глобальных
   `Mutex`/`OnceLock` с состоянием. Состояние живёт в компонентах, ресурсах и каналах.
3. **Пакетность через FFI.** Никаких вызовов границы на сущность или воксель. Нужна
   per-item функция? Сначала сделайте пакетную.
4. **Мир меняется только** через командные буферы систем, буферы правок вокселей или
   команды (`impl vf::Command`). Никаких прямых записей в чанк.
5. **Детерминизм.** Логика не читает реальное время, RNG только `ctx.rng(stream)`, нет
   итерации по `HashMap` с рандомным хэшем, нет зависимости от порядка потоков.
6. **Без работы на главном потоке**, растущей с размером мира. Без неограниченных очередей.
7. **Горячий путь:** без аллокаций, виртуальных вызовов, `std::function`/`dyn Fn`,
   блокировок, логов.
8. **Без паник и исключений через FFI.** `catch_unwind` / `noexcept` / коды ошибок.
9. **Без хранения указателей** на данные чанков, таблиц ECS или итераторов дольше вызова.
   Используйте хендлы.
10. **Без своих потоков** (rayon, std::thread, tokio в игре). Только пул движка (`vf::jobs`).
11. **Слои:** модуль включает только нижележащие слои (`docs/architecture/01-overview.md`).
12. **Каждая механика проверяется сценарием**, каждая горячая функция — бенчмарком.

## Спросить владельца ПЕРЕД тем, как делать
- Ломающее изменение `engine/include/vf/vf_api.h` (`VF_ABI_MAJOR`).
- Изменение формата сохранений или контента без миграции.
- Новая сторонняя зависимость (C++ или Rust, кроме dev-инструментов в `tools/`).
- Изменение размера чанка, `tick_rate` по умолчанию, базовых принципов P1–P10.
- Удаление тестов или сценариев, ослабление порогов производительности.

## Команды
Работают сейчас (фаза 2 завершена):
```
cargo xtask build [--config dev|debug|release]
cargo xtask run [--headless] [-- <аргументы vfhost>]      # с игрой из --game-dir (см. ниже)
cargo xtask launcher                   # окно с кнопками: игра, редактор, план, тесты (launcher.vflaunch.toml; двойной щелчок — launcher.cmd)
cargo xtask watch                      # движок + пересборка игры при правке → hot reload
cargo xtask test                       # всё: сборка, cargo test, нативные тесты (vf_engine_tests), check-api, сценарии движка,
                                       # docs/generated + с игрой: hot reload, детерминизм, RPC,
                                       # сценарии игры
cargo xtask scenario [файл|папка ...]  # сценарии движка и игры (*.scenario.toml)
cargo xtask dump-api                   # docs/generated/commands.{md,json}: команды движка
cargo xtask check-layers               # #include движка против слоёв (docs/architecture/01-overview.md)
cargo xtask check-api                  # vf_api.h (C) против rust/vf-sys
cargo xtask bench [-- --update-baseline]  # стенд engine/bench: бюджеты и регрессии против bench/baseline.json
cargo xtask package                    # папка и .zip для игроков в target/package/ (название и запуск — vfpackage.toml игры)
cargo xtask scenario --perf [...]      # сценарии с проверкой порогов [perf]
cargo xtask fmt && cargo xtask lint
target/debug/vfctl.exe help            # CLI к движку: status, call, list, describe, step, log, launch
build/vs/bin/RelWithDebInfo/vfhost.exe --help   # --headless, --paused, --rpc, --seed, --threads, --max-ticks ...
target/debug/vfctl.exe replay <commands.jsonl> [--until N]  # проиграть журнал команд ещё раз: тот же world.hash
target/debug/vfctl.exe scenario --threads 1 <файл>  # сценарий с заданным числом потоков; в итоге world.hash
```
Игра для xtask: `--game-dir <путь>`, `VF_GAME_DIR` или соседний `../VoxColony`; `--no-game` —
только движок. Инструменты (`vfctl`, `vf-mcp`, сценарии) работают в текущем Cargo workspace
(движок или репозиторий игры), игру берут из `--game <имя|путь>` или `VF_GAME`.
MCP-сервер `vf-mcp` подключается через `.mcp.json` (нужна сборка: `cargo xtask build`).
ECS (фаза 2): `ecs.components`, `ecs.query`, `entity.inspect/spawn/set/remove/destroy`, `world.hash`,
`systems.list`, события `events.list/read/send`.
Воксельный мир (фаза 4): паки типов — `vfhost --content <папка>` (можно несколько раз); `world.create_chunks` (без
загруженных чанков правки невозможны), `world.fill_box/set_voxels`, `world.get_voxels/find_voxels/raycast/stats/voxel_types`,
`view.ascii_slice`; сохранения мира (воксели, сущности с `core:persistent`, ресурсы, tick, seed; ADR-076) — `world.save/load/save_status`, проверка — поле `saved` в `world.hash`; область — `box: [[min],[max]]`, max не включается. Рельеф из паков (`worldgen/*.toml`): `world.terrains`, `world.create {terrain, seed}`, биомы и деревья — там же и в `structures/*.toml` (ADR-066), `world.biome {pos, find}`, `world.generate {box}`;
миры игрока (ADR-101, глава 08): `saves.list/new/load/rename/delete/restore`, ресурс `core:saves` для меню, `world.create {fresh, keep}` — новая игра без следов старой;
стриминг: `world.interest.set/remove` ({entity} — за сущностью, край мира в тумане), `world.stream_status`. Из Rust: `ctx.voxels()`, `ctx.voxels_mut()`,
`app.channel`, `app.on_voxel_change`.
Модели (фаза 3, E0): `model.new/list/close`, `model.palette.*`, `model.part.*`, правка
`model.set_voxels/fill_box/primitive/line/flood_fill/paint`, зрение текстом
`model.ascii_slice/projection/stats/get_voxels/hash`, история `model.undo/redo/history` (группа правок в один шаг — `model.history.begin_group/end_group`),
части целиком `model.part.duplicate/separate/join/transform` (поворот и масштаб запекаются в воксели),
выделение `model.select/selection` (box, color, wand, face, rect, lasso, grow, shrink), `model.selection.delete/paint`, `model.transform_selection`,
`model.copy/paste`, неразрушающие модификаторы `model.modifier.types/list/add/set/remove/apply` (mirror, array, radial,
boolean, hollow, thicken, smooth, noise, twist, bend, taper, recolor: правки меняют исходные воксели, запросы и вид показывают результат), кисть `model.brush`, файлы `model.save/open` (`.vfmodel.toml` + `.vfmodel.bin`; `model.save {incremental}` —
следующая версия `robot_001`), `model.recover` (копия, например автосейв, вместо оригинала), `.vox` через
`model.import/export` (там же `.glb/.gltf/.obj`: экспорт сетки и вокселизация чужой модели — `resolution` или `voxel_size`, `fill`, `split`, `colors`), лепка `model.sculpt` (draw, clay, smooth, flatten, inflate, grab, pinch, crease), скелет и анимация (ADR-049) `model.bone.list/add/set/remove`, `model.pose.get/set/reset`,
`model.clip.list/get/add/set/remove`, `model.key.set/remove/move`, привязка части `model.part.set {bone, pivot}`,
зеркало `model.pose.mirror`, `model.clip.mirror`, проверка `model.check` (мерцающие перекрытия частей), картинки-образцы `model.reference.*`, показ кадра `view.timeline`, 3D-курсор `view.cursor`; генераторы `model.lathe/tube/image/gradient/color_noise`, рецепты `model.recipe.run/record`.
Блоки (E6a, ADR-051): формы `shape.list/load/preview`; семейства из одного материала `family.new/list/info/open/save/close/set/put/remove`,
`family.bake {pack}` (типы и модели в контент-пак); стенд `bench.new/open/save/info/show/place/fill/clear/interact/inspect/ascii_slice/undo/redo`,
модели среди блоков `bench.model.add/remove`, `bench.layout` (сам расставляет всё для проверки) и `bench.check` (ошибки форм, соединений, состояний).
Модели из боксов с текстурами (E6b, ADR-052): `box.new/open/save/info/show` (`open` читает и `.bbmodel`, Java JSON),
боксы `box.add/set/remove`, картинки `box.texture.add/remove/paint/pixels`, `box.undo/redo`.
Сущности в мире (4b, ADR-056): компоненты движка `core:transform/velocity/model/anim/attach/persistent/awake` ставятся через
`entity.spawn/set`; свои части и цвета при общей модели — `core:variant {show, slot, rgb}` (ADR-061): варианты задаёт `model.part.set {option}`, списки — `entity.models`; вспышка удара — `core:tint {rgb, amount}`; тряска камеры — `core:shake {amount}`; второй клип поверх первого — `core:anim_over {clip, bone, turn}` (ADR-098); `entity.models` (модели из `<пак>/entities/*.vfmodel.toml`, их кости и клипы), `entity.near {pos, radius, with}`,
`entity.find {number}`, `entity.stats` (сколько живёт и спит). События клипов — `core:clip_event`. Из Rust: `vf::Transform` и другие,
`ctx.near`, `ctx.by_number`, `ctx.points` (где точка на кости: кончик клинка).
Тела (ADR-057): `core:body` сталкивается с блоками (стены, ступени, заборы, двери, лестницы), `core:look` — взгляд; `core:mark {voxel, on, cracks}` — рамка и трещины на блоке (ADR-065); `physics.raycast`
{entity | pos, dir} — на что смотрит, `physics.shape {state}` — коробки блока. Из Rust: `vf::Body`, `vf::Look`, `vf::Mark`, `ctx.rays`, `vf::voxel::info` (тип и твёрдость по состоянию). Тела друг друга не толкают.
Ввод и режимы (ADR-058): `input.list`, `input.action {action, hold | motion}` (сыграть без клавиатуры), `input.bind`; `mode.list/push/pop/switch`.
Геймпад — кнопки тех же действий: `PadA`, `PadLT`, `PadMoveUp`, движение `PadLook` (глава 10).
Из Rust: `app.mode`, `app.action`, `ctx.input()`, `.mode("…")` у системы. Числа игры — `<пак>/resources/*.toml`, `resource.reload`.
Перезагрузка контента (ADR-091, глава 08): окно само перечитывает паки после правки файла, headless — `--watch-content`; `content.reload`, `content.check`
(только проверить), `content.packs` (порядок, версии, заглушки удалённых типов, ошибки).
Таблицы игры (ADR-063): `content.list {kind}`, `content.get {kind, name}` — строки `<пак>/<вид>/*.toml`; из Rust `app.content`, `ctx.content`.
Время суток (ADR-081, глава 03): `world.time`, `world.time.set {hour, day, length, on}`; по умолчанию часы стоят. Из Rust: `ctx.resource::<vf::Day>()`.
Свет для игры (ADR-082, глава 06): `world.light {pos}` — небо, лампы и яркость в этот час. Из Rust: `ctx.voxels().light(&pos, &mut out)`, `Light::level(daylight)`.
Поиск пути (ADR-078, глава 06): `core:walk {goal, speed}` вместе с `core:body` и `core:velocity`; `nav.path {from, to}`, `nav.status {entity}`. Из Rust: `vf::Walk`
(`walk.go(pos)`, `walk.arrived()`).
Жидкости (ADR-079, глава 06): `flow = { reach, every, renews }` у типа вокселя, состояния `nature:water[level=source|1..7|falling]`; течёт ли ещё —
`world.fluids {still}`. Рельеф с водой — `nature:lakes`.
Чертежи и места (ADR-093, глава 06): `world.blueprint.save/open/place/list/info` (область мира ↔ `*.toml`, `turns` — поворот, `own:<имя>` — сохранённые), паки — `<пак>/blueprints/*.toml`;
дома и подземелья из комнат — `[[рельеф.sites]]`, где они — `world.sites {pos, radius, name}`. Из Rust: `vf::Blueprint::read`, `vf::site_markers(chunk.area())`. Пример — `nature:ruins`.
Погода (ADR-094, глава 06): `<пак>/weather/*.toml`; `world.weather {pos}`, `world.weather.set {name, on, minutes, at_once}`; по умолчанию её нет. Дождь, снег или ничего — `falls` у биома.
Молния — событие `core:lightning`, факел в руке — `core:light` (только картинка). Из Rust: `ctx.resource::<vf::Weather>()`, `ctx.voxels().weather(..)`, `vf::Lightning`, `vf::PointLight::torch()`. Биом под точкой — `vf::voxel::biomes(&[pos])`.
Живые блоки (ADR-088, глава 06): `changes = [{ every, next | to | structure | spread | burn | ignite | without, rain, … }]` и `flammable` у типа вокселя;
`world.growth`, `world.grow {box, seconds}` (прожить сразу). Сколько проспали чанк и сущность — события `core:chunk_loaded`, `core:chunk_unloaded`,
`core:woke`; из Rust `ctx.events::<vf::Woke>()`, `vf::ChunkLoaded`, `vf::ChunkUnloaded`.
Существа (ADR-089, глава 06): `<пак>/creatures/*.toml` (чувства, `behaviour`, `spawn`); `creature.list/spawn/status`. Кого замечают — `core:side`, память — `core:mind`,
шум и испуг — события `core:noise`, `core:scare`, появление — `core:spawned`. Из Rust: `vf::Mind` (`mind.close()`, `mind.is_doing("chase")`), `vf::Side`, `vf::Noise`, `vf::Scare`, `vf::Spawned`.
Частицы (ADR-080, глава 05): `<пак>/particles/*.toml`; `particles.list/burst/status`. Из Rust:
`ctx.send(&[vf::Burst::new("игра:осколки").at(pos).block(state)])`, дым — `vf::Particles` на сущности.
Звук (ADR-077, глава 12): `<пак>/sounds/*.toml` + `.wav`; `audio.list/play/log/status/settings/stop`. Что прозвучало, показывает `audio.log` (и headless).
Музыка — `.ogg` (длинные распаковываются на ходу), стены глушат (`muffle` в `audio.log`), в пещере эхо (`echo` в `audio.status`), ADR-092.
Из Rust: `ctx.send(&[vf::Sound::new("игра:удар").at(pos)])`, петли — `vf::Emitter` на сущности. Окно без звука — `vfhost --no-sound`.
Экраны игры (ADR-064): `<пак>/ui/*.rml`, `ui.read` (что на экране, текстом), `ui.click {id, button, shift}`, `ui.hover`, `ui.type {id, text, enter}` (поле ввода), `ui.reload`; картинка с
интерфейсом — `view.screenshot {ui: true}`. Любой блок — модель `block:<тип>`.
Камера за героем — `view.world {follow, distance, fov, bob}`; `distance: 0` — вид из глаз: вместо героя видны руки, сущность с
`core:view_model {of}` (ADR-059). Флаг тела 256 — «осторожно»: не сходит с края. Команда при запуске — `vfhost --start "adventure.start"`.
План проекта (ADR-055): `plan.open/new`, `plan.info` (кратко), `plan.get` (карточки целиком), `plan.next` (что делать сейчас),
`plan.set` (карточки, задачи, стрелки, группы), `plan.remove/layout/undo/redo`, `plan.show` (страница «План» в окне, Ctrl+P). Файл `*.vfplan.toml`
лежит в репозитории проекта, правка сразу пишется в него. План игры — `../VoxColony/docs/plan.vfplan.toml`: начиная карточку, поставьте `doing`,
сделанную задачу отметьте через `done`. `plan.layout` сдвигает расставленное человеком, без просьбы не вызывайте.
Энциклопедия игры (ADR-090, глава 11): `wiki.open/new`, `wiki.info` (разделы и их поля), `wiki.find {section, group, text, status}`, `wiki.get` (записи целиком, связи в обе стороны),
`wiki.set` (записи и разделы пачкой, один шаг отмены), `wiki.remove/undo/redo`, `wiki.check` (связи в никуда, пустое), `wiki.show` (Ctrl+E). Файл `*.vfwiki.toml`; предметы, блоки
и рецепты приходят из контента сами, их числа меняют там. Игра — `../VoxColony/docs/game.vfwiki.toml`: придумали или сделали монстра, предмет, механику — обновите запись.
Новый блок или предмет должен попасть в группу раздела (`groups` с `match`), части одного дерева — в `parts` его записи; открыть запись или поиск в окне — `wiki.show {entry, edit, text}`.
Доска контента (ADR-095, глава 11): строки файлов игры на карте — квесты по главам. `board.open`, `board.info {group}`, `board.get {rows | group}`, `board.set` (группы и строки
пачкой, один шаг отмены), `board.remove/accept/check/undo/redo`, `board.show` (Ctrl+B). Файл `*.vfboard.toml` только описывает ключи, правятся сами файлы контента. Новые строки агента —
черновики: в игру их принимает человек. Квесты игры — `../VoxColony/docs/quests.vfboard.toml`; после правок смотрите `board.check`.
Этапы игры (ADR-096, глава 11): `stages.open`, `stages.info`, `stages.get {stage}`, `stages.why {thing}` (почему вещь на этом этапе), `stages.set`, `stages.check` (что можно получить
слишком рано, поздно или никак, чего не хватает), `stages.show` (Ctrl+T). Файл игры — `../VoxColony/docs/stages.vfstages.toml`; изменили рецепт, добычу или награду — смотрите `stages.check`.
Лаунчер (ADR-060): `launcher.list`, `launcher.run/stop/log {id}` в окне `cargo xtask launcher`, его RPC — `.vf/launcher.json`. Запускает только
записанное в `launcher.vflaunch.toml`; новый экран или проверка — новая карточка там. `cargo xtask run --copy` не мешает пересборке.
Источник правок: клиент RPC называет себя `rpc.auth {client}` → его команды идут как `ai:<имя>` в журнале и истории
(`vf-mcp` — по имени MCP-клиента, `vfctl --client <имя>` или `VF_CLIENT`, сценарий — `[setup] client`).
Вьюпорт и редактор (фаза 3, E1–E2): `vfhost --editor [file]` — окно редактора с панелями (ImGui) и моделью; `view.camera`,
`view.options` (сетка, AO, X-Ray, `shading`: solid, studio, sun — материалы, тени, свечение; game — как в игре, стенд с текстурами), `view.render` (PNG, спрайт-лист, GIF клипа или облёта), `model.icons` (иконки папки моделей), `view.clip` (секущий бокс, срез по слою), `view.pick` (воксель под пикселем),
`view.screenshot` (PNG, в том числе headless и `turntable4` — 4 ракурса; `window: true` — окно редактора
вместе с интерфейсом, как его видит человек), `gpu.info`. Интерфейс редактора меняет модели только командами
(источник `user`), поэтому всё, что сделал человек, видно в журнале и истории. Горячие клавиши редактора —
таблица действий `engine/src/editor/keymap.h` (новое действие добавляется туда), раскладка человека —
`%APPDATA%/VoxForge/keymap.toml`; F3 в окне запускает любую команду из `cmd.list` с формой из её схемы. Автосейв редактора —
`%APPDATA%/VoxForge/autosave/`, после падения окно предлагает восстановить модели.
Мир в окне (5a, ADR-053): `vfhost --content examples/content/nature --world nature:valley` (`--world` — новый мир, растёт вокруг камеры);
`view.world {show, cut, fly}` (мир во вьюпорте, срез по высоте, полёт), `world.place` (блок как ставит человек: поворот, обе половины двери), `world.use` (открыть или закрыть: дверь, люк, ADR-070),
правила соседей срабатывают после правок сами (`settled` в ответе). Клавиши: Tab — полёт, PageUp/PageDown — срез, End — без среза.
Настройки игрока (ADR-067): `view.settings` (vsync, fullscreen, max_fps, scale, plants, leaves — с какого расстояния листва без дырок (0 — вся, быстрее), ADR-074, far — упрощённая даль за чанками, ADR-068, ao, shadows — тени солнца, пока идут часы: 0, 2 или 3 карты, ADR-083, ui_scale), `resource.save` (ресурс в файл игрока, только в окне),
`input.capture` (следующая клавиша — действию), `input.bind {take, like}`; другая видеокарта — `vfhost --gpu <часть имени>`.
Профилирование: `profiler.tick_stats` (время тика), `profiler.frame_stats` (кадры вьюпорта).
Надёжность (ADR-084…087): `world.autosave {seconds, on_exit}` (игра включает сама); реплей — `vfhost --replay <журнал>`, `replay.status`, `vfctl scenario --replay`;
отчёты о падениях — `engine.crashes` и `<log_dir>/crashes/` (`--crash-at N` — проверка); после потери видеокарты окно рисует просто: `view.settings {safe}`.
Команда, меняющая мир, обязана быть `CmdKind::Command`, иначе её нет в журнале и реплей разойдётся.
Если команды ещё нет, так и скажите: полный список существующих — `cmd.list`.

## Как проверять свою работу в движке
- **Через MCP** (`vf-mcp`): `engine_launch` запускает headless-движок на паузе, после чего
  каждая команда движка и игры доступна как инструмент (`sim_step`, `log_read`,
  `cmd_describe`, `resource_get`…). Неизвестная команда → `engine_call`. Без игры в движке
  только встроенные команды; с игрой — `engine_launch {game: "<путь к dll>"}`.
- **Через Bash**: `target/debug/vfctl.exe launch --headless --paused [--game <dll>]`, затем
  `vfctl step 60`, `vfctl call <команда> '<json>'`, `vfctl log --level warn`, `vfctl shutdown`.
- **Сценарий** — главный способ доказать, что механика работает
  (`docs/ai/playbooks/write-scenario.md`). Каждая новая механика или команда получает сценарий.
- Логи: `logs/latest.jsonl` или `log.read`; журнал команд `logs/commands.jsonl`.
- Уже есть: `ecs.query`, `entity.inspect`, `world.hash`, для моделей `model.ascii_slice` → `view.screenshot`
  (картинку можно открыть и посмотреть), `profiler.frame_stats`. для мира `world.get_voxels`, `view.ascii_slice`. Целевые инструменты следующих фаз: `debug.draw_*`,
  `state.snapshot`. Повторить чужой запуск — `vfctl replay`.

## Определение готовности
Сборка без предупреждений · `cargo xtask test` зелёный · сценарий для новой механики ·
бюджеты `docs/rules/performance.md` соблюдены · README модуля, глава архитектуры и
`docs/decisions.md` обновлены, если менялось устройство · новые команды с doc и схемой.

## Где что
| Нужно | Смотреть |
|---|---|
| Как устроен движок | `docs/architecture/` |
| Стиль кода | `docs/rules/cpp.md`, `rust.md`, `ffi.md` |
| Бюджеты | `docs/rules/performance.md` |
| Типичные ошибки | `docs/antipatterns.md` |
| Рецепты задач | `docs/ai/playbooks/` |
| Принятые решения | `docs/decisions.md` |
| Контракт движка | `engine/include/vf/vf_api.h` |
| Реестр команд | `docs/generated/commands.md` или `cmd.list` |

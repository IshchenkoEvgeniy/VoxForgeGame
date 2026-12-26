# 09. Интеграция с ИИ

Цель: ИИ-агент (Claude Code или любая другая модель) может **собрать, запустить,
наблюдать, управлять, проверять и профилировать** движок и игру без человека
и без GUI. Это не отдельная фича сбоку: она стоит на P4 (команды) и P5 (детерминизм).

## Четыре кита

1. **Реестр команд и запросов со схемами:** всё, что можно сделать, описано машинно.
2. **Протокол управления** (JSON-RPC 2.0) + **MCP-сервер** поверх него.
3. **Headless и детерминированный режим:** прогон сценариев без окна, пошагово,
   воспроизводимо.
4. **Документация, рассчитанная на агента:** CLAUDE.md, README модулей с инвариантами,
   плейбуки, единые команды xtask.

## 1. Реестр команд и запросов

Каждая команда или запрос (C++ или Rust) регистрируется с описанием:
```
 name          "world.set_voxels"            (пространство.действие, snake_case)
 kind          command | query
 doc           короткое описание + пример вызова
 args_schema   JSON Schema (генерируется из схемы структуры)
 result_schema JSON Schema
 flags         mutating, dev_only, cheat, ai_exposed, requires_pause, long_running
 cost_hint     cheap | medium | expensive (подсказка агенту)
 errors        перечень кодов ошибок с описанием
```
- `cmd.list` и `cmd.describe <name>` дают агенту самодокументируемый интерфейс.
- Как устроено сейчас (фаза 1, `engine/src/command/`, `engine/src/reflect/`):
  - C++-команды движка пишут JSON Schema параметров вручную;
  - игровые команды получают схему из `#[derive(vf::Schema)]`. Движок сам декодирует JSON
    в структуру: неизвестные поля и выход за диапазон — ошибка, отсутствующие поля берут
    значения по умолчанию. Затем вызывает `validate` и `apply`;
  - третий вид, `control` (пауза, шаг, перезагрузка), — это управление движком, а не
    состояние мира: в журнал не пишется.
- `cargo xtask dump-api` выгружает весь реестр в `docs/generated/commands.md` и `.json`.
  Это всегда актуальная справка, и ИИ читает её, а не угадывает.

## 2. Протокол управления

- Движок в dev слушает **JSON-RPC 2.0** (одно сообщение на строку) на
  `127.0.0.1:<свободный порт>`. Порт и токен лежат в `.vf/rpc.json`, первое сообщение —
  `rpc.auth {token}`. Второй транспорт — stdio: так `vf-client` (vfctl, vf-mcp, сценарии)
  запускает движок дочерним процессом. В release выключено. Флаги: `--rpc off|stdio|<port>`,
  `--rpc-file`. Подробности — ADR-016.
- **Имя клиента** (ADR-039): `rpc.auth {client: "claude-code"}` (вместе с токеном или отдельным
  вызовом, на любом транспорте; можно сменить) — команды соединения идут с источником
  `ai:claude-code` в журнале команд и истории моделей, без имени — `rpc`. Имя — 1..32 символа
  `[A-Za-z0-9_.-]`. `vf-mcp` называет себя по `clientInfo` MCP-клиента, `vfctl` — по `--client` или
  `VF_CLIENT`.
- Все запросы выполняются на главном потоке между тиками. Команды из RPC применяются
  сразу (то же, что «в начале следующего тика»), команды из игрового кода — в начале
  следующего тика (ADR-019). Ошибки: `-32601` неизвестная команда (с подсказками похожих
  имён), `-32602` неверные параметры, `-32000` прочее; `data.vf_error` содержит код `VF_ERR_*`.
- **Подписки** (позже): `events.subscribe(filter)` даёт поток уведомлений (логи, события
  игры, изменения). Сейчас логи опрашиваются через `log.read` с `since_seq`.
- **`vfctl`** (Rust CLI, `tools/vfctl`): `status`, `call <метод> '<json>'`, `list`,
  `describe`, `step`, `pause/resume`, `log [--follow]`, `launch`, `shutdown`,
  `scenario`, `dump-api`. Подходит агенту без MCP (через Bash) и человеку.
- **`vf-mcp`** (`tools/vf-mcp`, подключён в `.mcp.json`) — MCP-сервер по stdio. Каждую
  команду с флагом `ai_exposed` он **автоматически** превращает в инструмент: имя — команда
  с `_` вместо `.` (`sim.step` → `sim_step`), описание и схема берутся из реестра. Набор
  меняется при запуске, перезагрузке игры и остановке движка, клиент получает
  `notifications/tools/list_changed`. Постоянные инструменты: `engine_launch` (свой
  headless-движок на паузе), `engine_attach` (к запущенному), `engine_call` (любая команда
  по имени), `scenario_run`. MCP-ресурсы (документация, логи) — позже.

### Базовый набор инструментов (движок, не игра)

| Группа | Команды и запросы |
|---|---|
| Жизненный цикл | `engine.status`, `engine.launch(game, world, headless)`, `engine.shutdown`, `game.hot_reload` |
| Время | `sim.pause`, `sim.resume`, `sim.step(ticks)`, `sim.set_speed`, `sim.run_until(condition, max_ticks)` |
| Мир (чтение) | `world.get_voxels(box, channel)`, `world.find_voxels(type, box)`, `world.stats`, `world.raycast`, `world.voxel_types`, `world.terrains`, `world.stream_status`, `world.hash` (✅ ECS, ресурсы, воксели) |
| Мир (правка) | `world.create_chunks`, `world.set_voxels`, `world.fill_box` (✅), `world.save`, `world.load`, `world.save_status` (✅ весь мир), `world.create`, `world.generate`, `world.interest.set/remove` (✅), `world.load_template(name, pos)` (позже) |
| **Текстовое зрение** | `view.ascii_slice(z, rect, layers)`, `view.ascii_column`, `view.legend` |
| Визуальное зрение | `view.screenshot(camera?, size, overlays)`, `camera.set/look_at/orbit`, `debug.draw_*`, `debug.clear` |
| ECS | ✅ `ecs.components`, `ecs.query(with, without, fields, limit, offset)`, `entity.inspect(id)`, `entity.spawn(components, count)`, `entity.set(id, components)`, `entity.remove(id, components)`, `entity.destroy(ids)`; позже `entity.spawn(prefab, pos)` |
| Навигация | `nav.path(from, to, profile)` (с визуализацией), `nav.can_reach`, `nav.regions_at` |
| Диагностика | `log.read(since, level, filter)`, `profiler.frame_stats`, `profiler.capture(frames)`, `mem.stats`, `jobs.stats` |
| Тесты | `scenario.run(path)`, ✅ `replay.status`, `vfctl replay`; `state.snapshot/restore` |
| Контент | `content.reload`, `content.validate`, `registry.list(kind)` |
| Справка | `cmd.list`, `cmd.describe`, `docs.get(topic)` |

Игра добавляет свои: `mygame.designate_mine`, `mygame.list_colonists`,
`mygame.jobs_queue`, `mygame.player_move`, …

### Текстовое зрение: ASCII-срезы

Скриншоты дороги для контекста модели и неточны. Поэтому есть DF-стиль срез уровня:
```
 view.ascii_slice z=12 rect=[0,0,24,10] layers=[blocks,entities,designation]
 z=12   x→ 0         1         2
        0123456789012345678901234
   0    #########################
   1    #......#.......~~~~~....#
   2    #..@...+.......~~~~~....#      легенда:
   3    #......#..%%...~~~~~....#      # камень  . пол  + дверь  ~ вода(ур≥4)
   4    ####+###..%%............#      @ агент(id 17)     % склад  M назначено копать
   5    #MMMMMM#................#
```
Легенда генерируется из контента: у каждого типа вокселя и сущности есть символ
`ascii` (по умолчанию первая буква). Ответ дополнительно содержит JSON с id
сущностей по координатам.

## 3. Headless, детерминизм, сценарии

- `vfhost --headless` работает без окна и GPU (рендер выключен или идёт offscreen для
  скриншотов), тикает с максимальной скоростью или пошагово по RPC.
- **Сценарии** — декларативные тесты поведения, которые ИИ пишет сам, чтобы проверить
  фичу:
```toml
# <игра>/scenarios/mining_basic.scenario.toml (сценарии игры живут в её репозитории)
[setup]
game = "mygame"
world = { template = "flat_test", seed = 42, size = [64, 32, 64] }
commands = [
  { cmd = "entity.spawn", args = { prefab = "mygame:colonist", pos = [10, 5, 10] } },
  { cmd = "world.fill_box", args = { box = [[20,0,20],[24,4,24]], state = "core:granite" } },
  { cmd = "mygame.designate_mine", args = { area = [[20,1,20],[24,4,24]], priority = 3 } },
]

[[step]]
run_ticks = 3000

[[assert]]
query = "world.find_voxels"
args = { type = "core:granite", box = [[20,1,20],[24,4,24]] }
expect = { count = 0 }

[[assert]]
query = "ecs.query"
args = { filter = "mygame:item_stone" }
expect = { count_min = 1 }

[perf]
max_tick_ms_p99 = 4.0
```
- **Реализовано в фазе 1** (мира ещё нет): `[setup]` (`game`, `seed`, `args`, `commands`; `client` —
  имя соединения, команды получают источник `ai:<имя>`),
  `[[step]]` (`run_ticks`; `run_until = {query, args, expect, max_ticks, every}`;
  `cmd` + `args` + `expect` / `expect_error`), `[[assert]]`, `[options] allow_errors`,
  `[options] requires = ["gpu"]` (без видеокарты сценарий пропускается: SKIP, не FAIL).
  `expect` сравнивает по подмножеству и понимает суффиксы `_min`/`_max` и `count*` для
  массивов. Ошибка в логе движка роняет сценарий. Раннер — `tools/vf-client/src/scenario.rs`.
  Пути и игра считаются от проекта, в котором лежит сценарий (ADR-020): сценарии игры живут
  в её репозитории, `game` по умолчанию `"none"`. Движок сценария запускается с рабочей папкой
  в корне этого проекта, поэтому относительные пути в командах (файлы моделей, рецепты)
  считаются от него, откуда бы сценарий ни запустили.
  Рецепт: `docs/ai/playbooks/write-scenario.md`.
- **Реализовано в фазе 2.5:** `[perf]` с ключами `max_tick_ms_mean`, `max_tick_ms_p99`,
  `max_tick_ms_max` — пороги времени тика (по стене) за шаги сценария, без запуска и
  подготовки. Порог проверяется с `vfctl scenario --perf` (`cargo xtask scenario --perf`;
  `cargo xtask test` делает это на прогоне с 4 потоками), иначе замер попадает в `notes`.
  Замер берётся из `profiler.tick_stats`, в отчёте поле `perf`.
- `cargo xtask scenario <path|all>` выдаёт JSON-отчёт: pass/fail, на каком тике
  упало, хэш мира, перцентили времени тика. При падении автоматически сохраняются
  реплей, ASCII-срез и скриншот (если есть GPU).
- **Реплеи:** seed + журнал команд. Баг, пойманный где угодно, воспроизводится
  `vfctl launch -- --replay <журнал>`, `vfctl step N`, затем `state.snapshot`, и агент исследует его запросами.
- **Тест детерминизма:** каждый сценарий в CI прогоняется в 1 и N потоках со сравнением
  `world.hash`.
- **Golden-скриншоты** для рендера: сцена-сценарий и сравнение с допуском (FLIP/SSIM).

## 4. Структурированная диагностика

- Логи — JSON Lines в `logs/latest.jsonl`: `{t, tick, level, module, code, msg, data}`,
  плюс человекочитаемая копия в консоли. Коды ошибок стабильные (`VF-W-0103`), их
  описания лежат в `docs/generated/errors.md`.
- **Ошибки с подсказкой:** не «invalid argument», а «`world.set_voxels`: state
  'core:granit' не найден. Похожие: core:granite, core:granite_bricks».
- `profiler.frame_stats` выдаёт JSON: время фаз и систем (p50/p95/p99), длины очередей,
  память по тегам, число чанков по стадиям. Агенту не нужен Tracy GUI.
- Бенчмарки (`cargo xtask bench`, стенд `engine/bench`, фаза 2.5) пишут JSON в
  `target/bench/latest.json` и сравнивают медиану тика с базой (`bench/baseline.json`; кейс,
  медленнее базы больше чем на 10%, перемеряется дважды, засчитывается лучший прогон).
  `profiler.tick_stats` уже есть: mean, p50, p99 и max времени тика с последнего сброса.
  Регрессия больше порога роняет CI.

## 5. Документация для агента

- `CLAUDE.md` / `AGENTS.md` в корне: правила, команды, определение готовности.
- `engine/src/<module>/README.md` и README модулей игры (в её репозитории): назначение,
  **инварианты**, горячие пути, точки расширения, ссылки на главы.
- `docs/ai/playbooks/` — пошаговые рецепты частых задач (добавить блок, компонент
  с системой, команду, сценарий, расследовать регрессию).
- `docs/generated/` — выгрузки реестров (команды, компоненты, каналы, ошибки).
  Генерируются, вручную не правятся.

## Безопасность

- RPC только на localhost, с токеном. В release-сборках код сервера не компилируется.
- Команды с флагом `cheat`/`dev_only` недоступны в обычной игре.
- MCP-сервер не выполняет произвольный код или shell: только зарегистрированные команды.

## Отчёт о падении (ADR-085)
`<log_dir>/crashes/<время>.*`, десять последних, список — `engine.crashes`. Никуда не отправляется.
В сборке для игроков следующий запуск спрашивает, показать ли отчёт в папке: отправить его автору решает игрок.

| Файл | Что в нём |
|---|---|
| `.txt` | что случилось, тик, сборка, аргументы, видеокарта, стек с именами и строками |
| `.dmp` | минидамп для Visual Studio |
| `.log.jsonl` | копия лога |
| `.commands.jsonl` | копия журнала команд с отметкой тика: `vfctl replay <файл>` повторит всё до падения |

Пишет отдельный поток, созданный при старте: у упавшего может не быть стека, а куча может быть заперта. Через 20 с процесс завершается в любом случае.
Следующий запуск с той же папкой логов предупреждает о непрочитанном отчёте. После потери видеокарты отчёт есть, но без стека и дампа: движок закрывается
обычным путём. Не ловится то, что Windows завершает сразу (`__fastfail`, в том числе `abort` в Rust), и зависание всего компьютера.
Проверка — `vfhost --crash-at <тик>`, её делает `cargo xtask test`.

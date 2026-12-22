# Написать сценарий-тест

Сценарий — главный способ доказать, что механика работает. Каждый сценарий запускается
в **свежем** headless-движке на паузе, время двигается только шагами сценария, поэтому
результат детерминирован. Полный формат описан в `docs/architecture/09-ai-integration.md`,
примеры лежат в `scenarios/` движка и игры.

1. Файл `scenarios/<area>_<what>.scenario.toml` в репозитории игры (для механизмов движка —
   `scenarios/engine/` движка, с `game = "none"`).
2. `[setup]`: `game` (`"none"` по умолчанию; имя — `<проект>/target/debug/game_<имя>.dll`, где
   проект — workspace, в котором лежит файл сценария; или путь к dll), фиксированный `seed`, команды
   подготовки `commands = [{ cmd, args }]`. Чем меньше мир, тем быстрее и стабильнее тест.
3. `[[step]]` выполняются по порядку. После первой неудачи сценарий останавливается.
   - `run_ticks = N`;
   - `run_until = { query, args, expect, max_ticks, every }` — шагает, пока запрос не
     совпадёт (число тиков угадывать не нужно);
   - `cmd = "...", args = {...}` с `expect = {...}` или `expect_error = "подстрока"`;
   - `save = { hero = "/ids/0" }` у шага с `cmd` запоминает часть ответа (JSON Pointer); строка
     `"$hero"` в `args` и `expect` дальше — это значение. Так берут id сущностей: числа в сценарий
     не пишите, они зависят от числа компонентов.
4. `[[assert]]` (`query`, `args`, `expect`) проверяется в конце. Проверяйте
   **результат механики**, а не внутренности: «камня не осталось, появились предметы», а
   не «у колониста стейт Mining».
5. `expect` — совпадение по подмножеству:
   - у объекта проверяются только перечисленные ключи;
   - в массиве каждый ожидаемый элемент должен совпасть хоть с одним;
   - суффиксы `_min` и `_max` задают границы числа: `heartbeats_min = 3`;
   - для массива: `count`, `count_min`, `count_max`.
6. Ошибка в логе движка роняет сценарий. Если она ожидаема, поставьте
   `[options] allow_errors = true`.
7. Запуск: `cargo xtask scenario scenarios/<file>` (с пересборкой) или
   `target/debug/vfctl.exe scenario <file|dir>`; через MCP — `scenario_run`. Отчёт в JSON,
   лог каждого прогона лежит в `build/scenario-logs/<имя>/latest.jsonl`.
8. Итоговая строка заканчивается `world.hash`. `cargo xtask test` прогоняет сценарии игры с 1 и 4
   потоками (`vfctl scenario --threads N`) и требует одинаковый хэш, так что каждый сценарий —
   ещё и тест детерминизма. Чтобы он что-то проверял, давайте системам работу на тысячи строк.
9. `[perf]`: `max_tick_ms_mean`, `max_tick_ms_p99`, `max_tick_ms_max` — пороги времени тика за
   шаги сценария. Проверяются с `--perf` (и в `cargo xtask test` на прогоне с 4 потоками), иначе
   только замер в `notes`. Ставьте пороги с запасом: это защита от провалов, а не точный замер
   (точный — `cargo xtask bench`).
10. `[options] requires = ["gpu"]` — сценарию нужна видеокарта с Vulkan 1.3 (`view.screenshot`,
    `profiler.frame_stats`). Без неё сценарий пропускается (SKIP) и не падает. `view.pick`,
    `view.camera` и `view.clip` GPU не требуют.
11. Мир: `[setup] args = ["--content", "<папка пака>"]`, затем `world.create_chunks` и `world.fill_box`.
    Рельеф: `world.create {terrain}`, затем `world.generate {box}` (сразу) или `world.interest.set` и
    `run_until` по `world.stream_status` с `idle = true`. Сохранения пишите в `target/scenario-files/`. Примеры:
    `scenarios/engine/world_edit.scenario.toml`, `world_save.scenario.toml`,
    `world_gen.scenario.toml`.

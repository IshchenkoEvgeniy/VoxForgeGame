# Справочник команд (сгенерирован)

> Создан `cargo xtask dump-api` из живого реестра: движок + игра `colony`. Не правьте вручную.
> Тот же список в машинном виде: `commands.json`. В работающем движке: `cmd.list`, `cmd.describe`.

| Команда | Вид | Владелец | Описание |
|---|---|---|---|
| [`cmd.describe`](#cmddescribe) | query | engine | Full description of one command: doc, flags, cost and the JSON Schema of its params. |
| [`cmd.list`](#cmdlist) | query | engine | Lists all commands and queries (engine and game) with one-line docs, sorted by name. |
| [`colony.say`](#colonysay) | command | game | Makes the colony say a line in the log (a test command for tools and AI agents). |
| [`engine.shutdown`](#engineshutdown) | control | engine | Stops the engine after the current request (clean shutdown, logs flushed). |
| [`engine.status`](#enginestatus) | query | engine | Engine overview: ABI, build, uptime, simulation state, loaded game, registry sizes. |
| [`game.reload`](#gamereload) | control | engine | Reloads the game module from disk now (state in engine resources survives). |
| [`log.read`](#logread) | query | engine | Reads recent log records (newest `limit` matching, oldest first). Poll with since_seq = previous next_seq. |
| [`mem.stats`](#memstats) | query | engine | Live bytes and allocations per memory tag. |
| [`resource.get`](#resourceget) | query | engine | Reads a resource as JSON; with schema=true also returns its JSON Schema. |
| [`resource.list`](#resourcelist) | query | engine | Lists world resources (engine and game singletons). |
| [`resource.set`](#resourceset) | command | engine | Changes fields of a game resource (partial update, validated against its schema). Journaled. |
| [`sim.pause`](#simpause) | control | engine | Pauses the simulation (ticks stop; RPC keeps working). |
| [`sim.resume`](#simresume) | control | engine | Resumes real-time simulation. |
| [`sim.set_speed`](#simset_speed) | control | engine | Sets the real-time speed multiplier (1 = tick_rate ticks per second). Ignored with --fast. |
| [`sim.status`](#simstatus) | query | engine | Simulation state: tick, paused, speed, tick rate. |
| [`sim.step`](#simstep) | control | engine | Pauses the simulation and runs exactly `ticks` ticks now; returns when they are done. |
| [`systems.list`](#systemslist) | query | engine | Registered systems with phase, period and owner. |

## `cmd.describe`

Full description of one command: doc, flags, cost and the JSON Schema of its params.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `name` | string | **обязателен** | command name, e.g. "sim.step" |

## `cmd.list`

Lists all commands and queries (engine and game) with one-line docs, sorted by name.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `full` | boolean | `false` | also return flags and the params JSON Schema of each command |
| `prefix` | string | — | only names starting with this, e.g. "sim." |

## `colony.say`

Makes the colony say a line in the log (a test command for tools and AI agents).

Вид: command · владелец: game · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `text` | string | `""` | Text to log; must not be empty. |
| `times` | integer 0..4294967295 | `1` | How many times to say it, 1..=10. |

Пример: `{"text":"hello","times":2}`

## `engine.shutdown`

Stops the engine after the current request (clean shutdown, logs flushed).

Вид: control · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `engine.status`

Engine overview: ABI, build, uptime, simulation state, loaded game, registry sizes.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `game.reload`

Reloads the game module from disk now (state in engine resources survives).

Вид: control · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `log.read`

Reads recent log records (newest `limit` matching, oldest first). Poll with since_seq = previous next_seq.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `contains` | string | — | substring of the record |
| `level` | "trace" / "debug" / "info" / "warn" / "error" | — | minimum level |
| `limit` | integer 1..4096 | `100` |  |
| `module` | string | — | exact module name, e.g. "game" |
| `since_seq` | integer ≥ 0 | — | only records with seq >= this |

## `mem.stats`

Live bytes and allocations per memory tag.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `resource.get`

Reads a resource as JSON; with schema=true also returns its JSON Schema.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `name` | string | **обязателен** | e.g. "core:time" |
| `schema` | boolean | `false` |  |

## `resource.list`

Lists world resources (engine and game singletons).

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `resource.set`

Changes fields of a game resource (partial update, validated against its schema). Journaled.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed, dev_only, cheat

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `name` | string | **обязателен** |  |
| `value` | object | **обязателен** | fields to change |

## `sim.pause`

Pauses the simulation (ticks stop; RPC keeps working).

Вид: control · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `sim.resume`

Resumes real-time simulation.

Вид: control · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `sim.set_speed`

Sets the real-time speed multiplier (1 = tick_rate ticks per second). Ignored with --fast.

Вид: control · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `speed` | number 0.1..64 | **обязателен** |  |

## `sim.status`

Simulation state: tick, paused, speed, tick rate.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `sim.step`

Pauses the simulation and runs exactly `ticks` ticks now; returns when they are done.

Вид: control · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `ticks` | integer 1..100000 | `1` |  |

## `systems.list`

Registered systems with phase, period and owner.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

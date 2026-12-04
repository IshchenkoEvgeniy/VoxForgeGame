# Справочник команд (сгенерирован)

> Создан `cargo xtask dump-api` из живого реестра: только движок. Не правьте вручную.
> Тот же список в машинном виде: `commands.json`. В работающем движке: `cmd.list`, `cmd.describe`.

| Команда | Вид | Владелец | Описание |
|---|---|---|---|
| [`cmd.describe`](#cmddescribe) | query | engine | Full description of one command: doc, flags, cost and the JSON Schema of its params. |
| [`cmd.list`](#cmdlist) | query | engine | Lists all commands and queries (engine and game) with one-line docs, sorted by name. |
| [`ecs.components`](#ecscomponents) | query | engine | Lists component types (engine and game) with size, tag flag and live entity count; with schema=true also their JSON Schema. |
| [`ecs.query`](#ecsquery) | query | engine | Finds entities that have all `with` and none of `without` components, sorted by id. Returns `total` and a page (offset/limit) with the values of `fields` (default: all components). |
| [`engine.shutdown`](#engineshutdown) | control | engine | Stops the engine after the current request (clean shutdown, logs flushed). |
| [`engine.status`](#enginestatus) | query | engine | Engine overview: ABI, build, uptime, simulation state, loaded game, registry sizes. |
| [`entity.destroy`](#entitydestroy) | command | engine | Destroys entities; ids that are not alive are counted, not errors. |
| [`entity.inspect`](#entityinspect) | query | engine | All components of one entity with their values (tags as true). |
| [`entity.remove`](#entityremove) | command | engine | Removes components from an entity. |
| [`entity.set`](#entityset) | command | engine | Adds components to an entity or changes fields of existing ones (partial update). |
| [`entity.spawn`](#entityspawn) | command | engine | Creates `count` entities with the given components (missing fields take defaults). Returns their ids. |
| [`events.list`](#eventslist) | query | engine | Lists event channels with capacity per tick, events retained (last two ticks) and totals sent and dropped; with schema=true also their JSON Schema. |
| [`events.read`](#eventsread) | query | engine | The newest retained events of a channel (events live two ticks), oldest first, each with the tick it was sent in. |
| [`events.send`](#eventssend) | command | engine | Sends events as if a system had sent them (missing fields take defaults). Systems see them in their next run. |
| [`game.reload`](#gamereload) | control | engine | Reloads the game module from disk now (state in engine resources survives). |
| [`log.read`](#logread) | query | engine | Reads recent log records (newest `limit` matching, oldest first). Poll with since_seq = previous next_seq. |
| [`mem.stats`](#memstats) | query | engine | Live bytes and allocations per memory tag. |
| [`profiler.tick_stats`](#profilertick_stats) | query | engine | Wall-clock tick durations since the last reset (the last 4096 ticks at most): mean, p50, p99 and max in ms. reset=true starts a new window after reading. Profiling only: logic never sees wall time. |
| [`resource.get`](#resourceget) | query | engine | Reads a resource as JSON; with schema=true also returns its JSON Schema. |
| [`resource.list`](#resourcelist) | query | engine | Lists world resources (engine and game singletons). |
| [`resource.set`](#resourceset) | command | engine | Changes fields of a game resource (partial update, validated against its schema). Journaled. |
| [`sim.pause`](#simpause) | control | engine | Pauses the simulation (ticks stop; RPC keeps working). |
| [`sim.resume`](#simresume) | control | engine | Resumes real-time simulation. |
| [`sim.set_speed`](#simset_speed) | control | engine | Sets the real-time speed multiplier (1 = tick_rate ticks per second). Ignored with --fast. |
| [`sim.status`](#simstatus) | query | engine | Simulation state: tick, paused, speed, tick rate. |
| [`sim.step`](#simstep) | control | engine | Pauses the simulation and runs exactly `ticks` ticks now; returns when they are done. |
| [`systems.list`](#systemslist) | query | engine | Registered systems in execution order: phase, order, period, owner, component terms and declared resources. |
| [`world.hash`](#worldhash) | query | engine | Deterministic hash of the world state (saved components of all entities and game resources). Equal seeds and command journals must give equal hashes. |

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

## `ecs.components`

Lists component types (engine and game) with size, tag flag and live entity count; with schema=true also their JSON Schema.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `schema` | boolean | `false` |  |

## `ecs.query`

Finds entities that have all `with` and none of `without` components, sorted by id. Returns `total` and a page (offset/limit) with the values of `fields` (default: all components).

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `fields` | array of string | — | components whose values to return; default all |
| `limit` | integer 1..10000 | `100` |  |
| `offset` | integer ≥ 0 | `0` |  |
| `with` | array of string | — | required components; empty = every entity |
| `without` | array of string | — | excluded components |

## `engine.shutdown`

Stops the engine after the current request (clean shutdown, logs flushed).

Вид: control · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `engine.status`

Engine overview: ABI, build, uptime, simulation state, loaded game, registry sizes.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `entity.destroy`

Destroys entities; ids that are not alive are counted, not errors.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed, dev_only, cheat

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `ids` | array of integer ≥ 1 | **обязателен** |  |

## `entity.inspect`

All components of one entity with their values (tags as true).

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `id` | integer ≥ 1 | **обязателен** | entity id |

## `entity.remove`

Removes components from an entity.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed, dev_only, cheat

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `components` | array of string | **обязателен** |  |
| `id` | integer ≥ 1 | **обязателен** |  |

## `entity.set`

Adds components to an entity or changes fields of existing ones (partial update).

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed, dev_only, cheat

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `components` | object | **обязателен** | {"<component>": {<fields to change>}} |
| `id` | integer ≥ 1 | **обязателен** |  |

## `entity.spawn`

Creates `count` entities with the given components (missing fields take defaults). Returns their ids.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed, dev_only, cheat

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `components` | object | — | {"<component>": {<fields>} \| null (defaults) \| true (tag)} |
| `count` | integer 1..100000 | `1` |  |

## `events.list`

Lists event channels with capacity per tick, events retained (last two ticks) and totals sent and dropped; with schema=true also their JSON Schema.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `schema` | boolean | `false` |  |

## `events.read`

The newest retained events of a channel (events live two ticks), oldest first, each with the tick it was sent in.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `limit` | integer 1..10000 | `100` |  |
| `name` | string | **обязателен** | event type, e.g. mygame:died |

## `events.send`

Sends events as if a system had sent them (missing fields take defaults). Systems see them in their next run.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed, dev_only, cheat

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `events` | array of object | **обязателен** |  |
| `name` | string | **обязателен** |  |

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

## `profiler.tick_stats`

Wall-clock tick durations since the last reset (the last 4096 ticks at most): mean, p50, p99 and max in ms. reset=true starts a new window after reading. Profiling only: logic never sees wall time.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `reset` | boolean | `false` |  |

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

Registered systems in execution order: phase, order, period, owner, component terms and declared resources.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `world.hash`

Deterministic hash of the world state (saved components of all entities and game resources). Equal seeds and command journals must give equal hashes.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

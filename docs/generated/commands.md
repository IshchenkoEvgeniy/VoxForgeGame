# Справочник команд (сгенерирован)

> Создан `cargo xtask dump-api` из живого реестра: только движок. Не правьте вручную.
> Тот же список в машинном виде: `commands.json`. В работающем движке: `cmd.list`, `cmd.describe`.

| Команда | Вид | Владелец | Описание |
|---|---|---|---|
| [`audio.list`](#audiolist) | query | engine | Sounds of the content packs (<pack>/sounds/*.toml): files, group, volume, pitch, vary (of the pitch, both ways), range (metres to silence; 0: heard everywhere), loop. |
| [`audio.log`](#audiolog) | query | engine | Which sounds have played, the newest last (512 are kept; works headless, too): number, tick, file, pos, distance to the listener, volume there, heard. The listener is the entity that view.world follows, else the camera of the world. since: only after this number; by_sound counts all found. |
| [`audio.play`](#audioplay) | control | engine | Plays a sound once, as the event core:sound does: at pos, or along with the entity 'at' (pos counts from it). Without both: right at the ears, to listen to it. Returns what audio.log keeps. Loops belong to entities: core:emitter. |
| [`audio.settings`](#audiosettings) | control | engine | Volumes of the player, 0..1: master and the groups effects, ambient, music, ui. Without params returns the current ones. |
| [`audio.status`](#audiostatus) | query | engine | The sound card (null: headless, --no-sound or none), playing voices, the loudest value since the last call (peak, 0..1), volumes. |
| [`audio.stop`](#audiostop) | control | engine | Everything that plays fades out. Loops of core:emitter begin again. |
| [`bench.ascii_slice`](#benchascii_slice) | query | engine | A layer of the stand as text, a character per block. |
| [`bench.check`](#benchcheck) | query | engine | Looks for mistakes: in every state of the families on the stand (or of `family`) empty or badly turned geometry, slots that flicker, low collision; on the stand one-sided connections, lost door halves, unknown blocks. `coverage`: how many states of each block the stand shows. |
| [`bench.clear`](#benchclear) | command | engine | Empties the stand (one undo step). |
| [`bench.fill`](#benchfill) | command | engine | Fills a box of the stand (min, max inclusive) with a block or air. |
| [`bench.info`](#benchinfo) | query | engine | The stand: size, number of blocks, models, file, hash. |
| [`bench.inspect`](#benchinspect) | query | engine | A block of the stand: its state, which rules fired and why, covered sides, boxes. |
| [`bench.interact`](#benchinteract) | command | engine | Uses a block: opens a door or a gate, presses a button. |
| [`bench.layout`](#benchlayout) | command | engine | Clears the stand and arranges what checks the blocks of a family (default: of all open ones): their free states, fences and walls in lines, corners, T and crosses, next to full blocks and gates, stairs in inner and outer rings. The stand grows if needed. One undo step. |
| [`bench.model.add`](#benchmodeladd) | command | engine | Puts a voxel model (a character, a chest) on the floor of a block, turned to `facing`, at rest or as it is at `frame` of `clip`. Neighbour rules do not see it. bench.show reads changed files again. |
| [`bench.model.remove`](#benchmodelremove) | command | engine | Takes a model off the stand. |
| [`bench.new`](#benchnew) | command | engine | Opens an empty test stand for blocks (default 24 x 12 x 24) and shows it. x east, y up, z south. An unsaved stand is replaced only with discard = true. |
| [`bench.open`](#benchopen) | command | engine | Opens a stand (.vfbench.toml) and the families it uses. |
| [`bench.place`](#benchplace) | command | engine | Places blocks ("air" removes) as a person would: `look` (where the person looks), `face` (the clicked side) and `hit_y` turn the block by its rules, unless the state names the property. Neighbours adapt: fences join, stairs make corners, doors take both halves. raw = true: exactly the given states, no rules. |
| [`bench.redo`](#benchredo) | command | engine | Repeats what bench.undo took back. |
| [`bench.save`](#benchsave) | command | engine | Saves the stand as .vfbench.toml (default: its own file). |
| [`bench.show`](#benchshow) | control | engine | Shows the stand in the viewport (its tab may have been closed); mannequin puts a 1.8 m figure next to it. |
| [`bench.undo`](#benchundo) | command | engine | Undoes the last change of the stand or of a family. |
| [`board.accept`](#boardaccept) | command | engine | Takes drafts, rows or all of a group, into the game. Only a person may: refused for agents. |
| [`board.check`](#boardcheck) | query | engine | What is wrong: rows that never open, without tasks, with things the game does not have or nobody can make, two in one place. |
| [`board.get`](#boardget) | query | engine | Everything about some rows or a whole group: text, place, fields, what they open, what is wrong. |
| [`board.info`](#boardinfo) | query | engine | The board in short: groups, the fields a row may have and a line per row (of one group). board.get tells everything about some of them. |
| [`board.open`](#boardopen) | command | engine | Opens a board (*.vfboard.toml): rows of the game's content, such as quests, as cards on a map per group with arrows to what they open. The file says where the content is; edits go into the files the game reads. |
| [`board.redo`](#boardredo) | command | engine | Repeats what board.undo took back. |
| [`board.remove`](#boardremove) | command | engine | Removes rows with the arrows to them, and groups with their rows. One undo step. |
| [`board.set`](#boardset) | command | engine | Adds and changes groups and rows, all as one undo step; an error changes nothing. Only given values change. A new row needs a title and a group; without pos it is placed right of what it comes after. fields: {field: value, list, {id: count} for counted ones, or null}. A new row of an agent is a draft until a person accepts it. rename: another id, links follow (a game may keep progress by id). |
| [`board.show`](#boardshow) | control | engine | Shows the page of the board in the editor window, or with show = false the viewport again. row or group: what to go to. |
| [`board.undo`](#boardundo) | command | engine | Undoes the last change of the board. |
| [`box.add`](#boxadd) | command | engine | Adds boxes, in 1/16 of a block; angles in degrees about X, Y, Z around origin. One undo step. |
| [`box.info`](#boxinfo) | query | engine | The open box model: textures, elements with faces and UV. |
| [`box.new`](#boxnew) | command | engine | Starts a block model of boxes with textures: for what does not fit the 16-voxel grid of families (plants, thin and turned parts). The block is 0..16 on each axis, north is -Z. texture_size: pixels of new textures. |
| [`box.open`](#boxopen) | command | engine | Opens a block model (models/*.toml), a Blockbench project (*.bbmodel) or a Java block model (*.json). |
| [`box.redo`](#boxredo) | command | engine | Repeats what box.undo took back. |
| [`box.remove`](#boxremove) | command | engine | Removes boxes. |
| [`box.save`](#boxsave) | command | engine | Saves the model and its changed textures (PNG, in the textures/ of a pack or next to the model). |
| [`box.set`](#boxset) | command | engine | Changes the given fields of boxes. One undo step; continue = true joins the previous box.set. |
| [`box.show`](#boxshow) | command | engine | Shows the model in the viewport, as in a block state: elements whose `when` differs are hidden. |
| [`box.texture.add`](#boxtextureadd) | command | engine | Adds a texture: a file, or a new picture of one colour. |
| [`box.texture.paint`](#boxtexturepaint) | command | engine | Paints pixels: pencil (points), line (through points), rect (two corners, filled), fill (area of one colour), replace (the colour everywhere). continue = true joins the last stroke in the history. |
| [`box.texture.pixels`](#boxtexturepixels) | query | engine | A texture as text: a letter per colour, '.' is see-through. |
| [`box.texture.remove`](#boxtextureremove) | command | engine | Removes a texture from the model; its file stays. |
| [`box.undo`](#boxundo) | command | engine | Undoes the last change of the box model. |
| [`cmd.describe`](#cmddescribe) | query | engine | Full description of one command: doc, flags, cost and the JSON Schema of its params. |
| [`cmd.list`](#cmdlist) | query | engine | Lists all commands and queries (engine and game) with one-line docs, sorted by name. |
| [`content.check`](#contentcheck) | query | engine | Checks the files of the content packs as content.reload does, without using them: ok and errors with file and line. Screens (ui) are not checked, see ui.reload. |
| [`content.get`](#contentget) | query | engine | One row of a table of the game, with defaults. |
| [`content.list`](#contentlist) | query | engine | Tables of the game that content packs fill (<pack>/<kind>/*.toml): the kinds and how many rows each has; with kind the names of its rows and the schema of a row. |
| [`content.packs`](#contentpacks) | query | engine | The content packs in the order in which they are read (after those they depend on), with versions; lost: voxel types that only the world still has; watching: files are read again when they change (the window, --watch-content); errors: of the last content.reload. |
| [`content.reload`](#contentreload) | command | engine | Reads every kind of content of the packs again (types and models of blocks, textures, terrains, entity models, sounds, particles, creatures, tables, resources, screens). All or nothing: with an error in a file nothing changes and the error names file and line. Voxels keep their types; those of a type that is gone stay as placeholders ('lost') and return with the file ('back'). moved: states renumbered because their type got other properties. Runs by itself when files change, see content.packs. |
| [`creature.list`](#creaturelist) | query | engine | Kinds of creatures of the content packs (<pack>/creatures/*.toml), their behaviour in order and how many live. |
| [`creature.spawn`](#creaturespawn) | command | engine | A creature of this kind at pos (feet), with all components its file names. |
| [`creature.status`](#creaturestatus) | query | engine | What all creatures do, how many appeared and went. entity: what it does, whom it has in mind, whether it sees or hears them, seconds since it noticed them. |
| [`ecs.components`](#ecscomponents) | query | engine | Lists component types (engine and game) with size, tag flag and live entity count; with schema=true also their JSON Schema. |
| [`ecs.query`](#ecsquery) | query | engine | Finds entities that have all `with` and none of `without` components, sorted by id. Returns `total` and a page (offset/limit) with the values of `fields` (default: all components). |
| [`engine.crashes`](#enginecrashes) | query | engine | Reports about crashes and lost graphics cards of engines with this log folder, newest first (10 are kept): the text (what, tick, stack), the command journal for `vfctl replay`, a minidump. |
| [`engine.shutdown`](#engineshutdown) | control | engine | Stops the engine after the current request (clean shutdown, logs flushed). |
| [`engine.status`](#enginestatus) | query | engine | Engine overview: ABI, build, uptime, simulation state, loaded game, registry sizes. |
| [`entity.destroy`](#entitydestroy) | command | engine | Destroys entities; ids that are not alive are counted, not errors. |
| [`entity.find`](#entityfind) | query | engine | The entity with a number (core:persistent): its id, or the chunk it sleeps in while that is not loaded. |
| [`entity.inspect`](#entityinspect) | query | engine | All components of one entity with their values (tags as true). |
| [`entity.models`](#entitymodels) | query | engine | Models for core:model (<pack>/entities/*.vfmodel.toml) with size, bones for core:attach, clips for core:anim, options and colours for core:variant. |
| [`entity.near`](#entitynear) | query | engine | Entities with core:transform around a point, nearest first, with their distance, position and model. |
| [`entity.remove`](#entityremove) | command | engine | Removes components from an entity. |
| [`entity.set`](#entityset) | command | engine | Adds components to an entity or changes fields of existing ones (partial update). |
| [`entity.spawn`](#entityspawn) | command | engine | Creates `count` entities with the given components (missing fields take defaults). Returns their ids. |
| [`entity.stats`](#entitystats) | query | engine | How many entities live and sleep; how many fell asleep, woke or went with their chunk so far. |
| [`events.list`](#eventslist) | query | engine | Lists event channels with capacity per tick, events retained (last two ticks) and totals sent and dropped; with schema=true also their JSON Schema. |
| [`events.read`](#eventsread) | query | engine | The newest retained events of a channel (events live two ticks), oldest first, each with the tick it was sent in. |
| [`events.send`](#eventssend) | command | engine | Sends events as if a system had sent them (missing fields take defaults). Systems see them in their next run. |
| [`family.bake`](#familybake) | command | engine | Writes a family into a content pack in the runtime form: voxels/<family>.toml (types and states) and models/<block>.toml (boxes with conditions). Overwrites only files it made itself. |
| [`family.close`](#familyclose) | command | engine | Closes a family. Its blocks on the stand turn into magenta cubes until it is opened again. |
| [`family.info`](#familyinfo) | query | engine | A family in detail: material, and for every block its properties, parameters, tags and neighbour rules. |
| [`family.list`](#familylist) | query | engine | Open block families and their blocks. |
| [`family.new`](#familynew) | command | engine | Makes a block family: one material in many shapes. By default a block, slab, stairs, fence, gate, wall and tile of planks. Blocks are named <family>_<shape>. |
| [`family.open`](#familyopen) | command | engine | Opens a family file (.vfblocks.toml). |
| [`family.put`](#familyput) | command | engine | Adds a block to a family (`shape`), or changes one (`block`): its parameters, allowed values of properties, tags and neighbour rules. `tags` and `rules` replace those of the shape; null brings them back. Rules: connect_sides {tags, full_face}, stair_corner, in_line {property, tags}, pair {property}, orient {facing: look\|look_opposite\|face, half: hit, axis: face}. |
| [`family.remove`](#familyremove) | command | engine | Removes a block from a family. |
| [`family.save`](#familysave) | command | engine | Saves a family as .vfblocks.toml (default: its own file). |
| [`family.set`](#familyset) | command | engine | Changes the material of a family and the parameters of all its blocks; every block and the stand follow. Only the given keys change. |
| [`game.reload`](#gamereload) | control | engine | Reloads the game module from disk now (state in engine resources survives). |
| [`gpu.info`](#gpuinfo) | query | engine | The GPU in use (a discrete one is preferred): name, type, driver, Vulkan version, validation layers. Headless, the first call starts an offscreen GPU device. |
| [`input.action`](#inputaction) | command | engine | Does what a key would do, without a keyboard: taps a button action, holds it (hold true, later false) or moves a motion. The game sees it in the next tick. An error if the mode on top does not hear the action. |
| [`input.bind`](#inputbind) | control | engine | Changes the keys of an action; without keys back to the defaults. In a window the choice is saved for the player; headless it lasts until the end. |
| [`input.capture`](#inputcapture) | control | engine | The next key or mouse button pressed in the window becomes the key of the action and is taken away from the others; Escape keeps the old one. Then the command 'then' runs, for the screen that asked. input.bind for the same action answers too. Lasts until the answer. |
| [`input.list`](#inputlist) | query | engine | Actions of the game: keys, modes they are heard in, whether they are down now. |
| [`launcher.list`](#launcherlist) | query | engine | What the launcher of the project can start (the game, the editor, tests) and how each is doing: idle, running, done, failed, stopped. |
| [`launcher.log`](#launcherlog) | query | engine | The last lines an item of the launcher has written. |
| [`launcher.run`](#launcherrun) | control | engine | Starts an item of the launcher and returns at once: ask launcher.list or launcher.log how it goes. Only what the file of the launcher lists can be started. |
| [`launcher.stop`](#launcherstop) | control | engine | Stops an item. A window is asked to close and may ask about unsaved work; force ends it at once with everything it started, unsaved work is lost. |
| [`log.read`](#logread) | query | engine | Reads recent log records (newest `limit` matching, oldest first). Poll with since_seq = previous next_seq. |
| [`mem.stats`](#memstats) | query | engine | Live bytes and allocations per memory tag. |
| [`mode.list`](#modelist) | query | engine | Modes of the game and the stack of them, bottom first: the one on top hears the actions. |
| [`mode.pop`](#modepop) | command | engine | Takes the mode on top away. |
| [`mode.push`](#modepush) | command | engine | Puts a mode on top: an inventory or a pause over the game. |
| [`mode.switch`](#modeswitch) | command | engine | Replaces the whole stack by one mode; an empty name: no mode, the window is a viewer. |
| [`model.activate`](#modelactivate) | command | engine | Makes a model the default target of model.* commands. |
| [`model.ascii_slice`](#modelascii_slice) | query | engine | One layer of the model as text: a character per voxel ('.' empty, legend maps characters to colours). Axis z reads like the front view, x like the right view, y like the top view. |
| [`model.bone.add`](#modelboneadd) | command | engine | Adds a bone: `head` is the joint, `tail` only shows where the bone points (model coordinates, voxels; fractions allowed). `parts` follow the bone; a part without a bone follows its parent part. At rest a bone has the axes of the model. |
| [`model.bone.list`](#modelbonelist) | query | engine | Bones of the skeleton with the parts that follow each. |
| [`model.bone.remove`](#modelboneremove) | command | engine | Removes a bone and its keys; its children and parts go to its parent. |
| [`model.bone.set`](#modelboneset) | command | engine | Changes a bone; a new `head` moves the whole bone unless `tail` is given. `parts` replaces the list of parts that follow it. The parts stay in place: only the joint moves. |
| [`model.brush`](#modelbrush) | command | engine | Brush stroke through points (pencil, eraser, paint brush): a sphere swept along the segments, or a cube of half-size floor(radius) stamped at every voxel step. One point = one stamp. |
| [`model.check`](#modelcheck) | query | engine | Looks for mistakes that are hard to see: `overlaps` are parts showing different colours on the same visible face, which flickers (move the voxels into one part, or carve one of them). Hidden overlaps (joints) and parts never shown together are fine. |
| [`model.clip.add`](#modelclipadd) | command | engine | Adds an animation clip and shows it. `from`: a copy of another clip. In a loop frame `length` is frame 0 again: put the same key on both. |
| [`model.clip.get`](#modelclipget) | query | engine | One clip with all its keys (default: the shown one). |
| [`model.clip.list`](#modelcliplist) | query | engine | Animation clips of the model. |
| [`model.clip.mirror`](#modelclipmirror) | command | engine | Replaces the keys of `bones` (default: all, a flipped clip) by the mirrored keys of their counterparts (see model.pose.mirror), `offset` frames later; loops wrap around. Animate one leg, then {bones: ["leg_r"], offset: half the length} makes the other. `name`: into a new clip. |
| [`model.clip.remove`](#modelclipremove) | command | engine | Removes a clip. |
| [`model.clip.set`](#modelclipset) | command | engine | Changes a clip: name, fps, length, loop, events for the game ("step", "hit"). Keys stay where they are: see model.key.move. |
| [`model.close`](#modelclose) | command | engine | Closes a model (unsaved changes are lost; the result says if there were any). |
| [`model.color_noise`](#modelcolor_noise) | command | engine | Breaks up flat colours: spots of the given `colors`, or without them shades of each voxel's own colour (natural stone, wood, grass). |
| [`model.copy`](#modelcopy) | command | engine | Copies the selected voxels with their colours to the clipboard (shared by all open models). |
| [`model.export`](#modelexport) | command | engine | Exports a model with its modifiers applied. .glb or .gltf: glTF 2.0 for Blender and other tools (visible parts as nodes, palette texture, materials, metres). .obj: with an .mtl next to it. .vox: MagicaVoxel, one shape per part; fails above 255 colours or 256 voxels along an axis; loses palette names, part parents and locks. |
| [`model.fill_box`](#modelfill_box) | command | engine | Fills the box min..max (inclusive corners, any order) in the part: add, remove or paint. |
| [`model.flood_fill`](#modelflood_fill) | command | engine | Replaces the 6-connected region of voxels equal to the start voxel by `color` (empty regions too). Limited to min..max, by default the part's bounds grown by one voxel; `plane` keeps the fill in one layer. |
| [`model.get_voxels`](#modelget_voxels) | query | engine | Voxels of the box min..max (up to 2^20): list of non-empty [x, y, z, color] or dense values. |
| [`model.gradient`](#modelgradient) | command | engine | Recolours voxels with a gradient through `colors`: along an axis, between two points or outwards from a centre. New in-between colours are added to the palette. |
| [`model.hash`](#modelhash) | query | engine | Deterministic hash of the model (palette, parts, voxels). Equal commands on equal files give equal hashes. |
| [`model.history`](#modelhistory) | query | engine | Undo history: the newest `limit` steps with command, source, touched bricks and memory; `position` = number of applied steps. Old steps are evicted above the memory budget (512 MB). |
| [`model.history.begin_group`](#modelhistorybegin_group) | command | engine | Opens a group: the editing commands until model.history.end_group become one undo step labelled `label` (the editor uses it for a brush stroke). model.recipe.record replays the commands of a group. Undo and redo are refused while a group is open. |
| [`model.history.end_group`](#modelhistoryend_group) | command | engine | Closes the open group into one undo step. `step` = false if the group changed nothing. |
| [`model.icons`](#modelicons) | query | engine | Icons of every model file (.vfmodel.toml) of a folder, <out>/<name>.png (out default: <folder>/icons), each model at rest, fitted, by default in studio light without a background. Broken files are listed in `failed`, the others are still drawn. |
| [`model.image`](#modelimage) | command | engine | Turns a PNG or JPEG into voxels. flat: a slab (pixel art, signs); height: columns as high as the pixel is bright; layers: the picture is a column of equal frames, top layer first. Transparent pixels are empty. An ascii_slice along `axis` shows the picture upright. |
| [`model.import`](#modelimport) | command | engine | Imports a foreign file as a new model. .vox (MagicaVoxel): every shape of the scene becomes a part, palette and materials kept; .vox is Z-up: engine (x, y, z) = vox (x, z, -y). .gltf, .glb, .obj: the triangles are turned into voxels with their colours and textures, a part per object; skeletons and animations are ignored. |
| [`model.key.move`](#modelkeymove) | command | engine | Moves keys in time (all keys of the clip by default): frame = (frame - around) * scale + around + shift, rounded. Keys already on the new frames are replaced. copy: the old keys stay. |
| [`model.key.remove`](#modelkeyremove) | command | engine | Removes keys of a clip, all or none. |
| [`model.key.set`](#modelkeyset) | command | engine | Adds or changes keys of a clip, all or none. A key of a bone: {bone, channel: location\|rotation\|scale, frame, value: [x, y, z], interp: constant\|linear\|smooth\|bezier (to the next key; default smooth), in, out: slopes per frame for bezier}; an existing key keeps what is not given. A key of a part: {part, frame, visible} (frame-by-frame animation out of parts). |
| [`model.lathe`](#modellathe) | command | engine | Body of revolution: turns a profile of [radius, height] points around an axis (vase, column, wheel). The profile is filled to the axis; with `closed` it is an outline of its own (ring, wall with a hole). |
| [`model.line`](#modelline) | command | engine | Draws a line from..to: radius 0 is a connected one-voxel line, radius > 0 a capsule. |
| [`model.list`](#modellist) | query | engine | Open models with parts, voxel counts, path and dirty flag. |
| [`model.modifier.add`](#modelmodifieradd) | command | engine | Adds a modifier to a part: mirror, array, radial, boolean, hollow, thicken, smooth, noise, twist, bend, taper, recolor. The source voxels stay as they are: editing commands change them, views, stats and export show the result. |
| [`model.modifier.apply`](#modelmodifierapply) | command | engine | Bakes modifiers into the source voxels and removes them: the whole stack, or everything up to and including `modifier`. Disabled modifiers stay in the stack. |
| [`model.modifier.list`](#modelmodifierlist) | query | engine | Modifier stack of a part in the order of application, with the size of the source and of the result. `error`: why a modifier is skipped now. |
| [`model.modifier.remove`](#modelmodifierremove) | command | engine | Removes a modifier; the source voxels stay. |
| [`model.modifier.set`](#modelmodifierset) | command | engine | Changes a modifier: the given parameters, enabled, place in the stack. |
| [`model.modifier.types`](#modelmodifiertypes) | query | engine | Types of modifiers with their parameters, defaults and limits. |
| [`model.new`](#modelnew) | command | engine | Creates a voxel model with one empty part "body" and makes it active. Y is up, the model faces +Z; a voxel is a palette index (0 = empty). |
| [`model.open`](#modelopen) | command | engine | Opens a .vfmodel.toml (and its .vfmodel.bin) as a new model and makes it active. Errors name the file, line and what to fix. The result has model.hash for checking a save/open round trip. |
| [`model.paint`](#modelpaint) | command | engine | Recolours non-empty voxels of the part (only those of colour `from`, if given) inside min..max (default: the whole part). |
| [`model.palette.get`](#modelpaletteget) | query | engine | Palette entries (index, colour, name, material) from `offset`. |
| [`model.palette.set`](#modelpaletteset) | command | engine | Changes palette entries or appends new ones (no index, or index = size + 1). All entries are validated before any is applied. |
| [`model.part.add`](#modelpartadd) | command | engine | Adds an empty part (like a Blender object) and by default makes it the active part. |
| [`model.part.duplicate`](#modelpartduplicate) | command | engine | Copies a part (default: the active part) with its voxels into a new part, moved by `offset`; the copy becomes active. Name defaults to the next free "<name>.001". |
| [`model.part.join`](#modelpartjoin) | command | engine | Merges `parts` into `into` (default: the active part) keeping every voxel where it is in the model, then removes them (Blender Ctrl+J); voxels of later parts win where they overlap. |
| [`model.part.list`](#modelpartlist) | query | engine | Parts with flags, offsets, voxel counts and bounds. |
| [`model.part.remove`](#modelpartremove) | command | engine | Removes a part with its voxels; its children move to its parent. The last part cannot be removed. |
| [`model.part.separate`](#modelpartseparate) | command | engine | Moves the selected voxels out of their part into a new part at the same place (Blender P); the new part becomes active and keeps the selection. |
| [`model.part.set`](#modelpartset) | command | engine | Changes a part: name, parent (0 = root), offset, visible, locked (locked parts refuse edits), active, bone (it follows this bone; 0: its parent's), pivot (the point it turns and scales about, part coordinates; null: none), option ("hair/braids": in the world only entities whose core:variant names it show the part; "": all do). |
| [`model.part.transform`](#modelparttransform) | command | engine | Bakes a transform into a part's voxels: mirror, then scale, then rotate by `degrees` around `axis` (right-hand rule). Quarter turns and mirrors at scale 1 are exact; other angles and scales resample with the nearest voxel (`exact` in the result). center: auto (the part's pivot, else the joint of its bone, else the centre of its bounds), bounds, cursor (view.cursor) or a point. |
| [`model.paste`](#modelpaste) | command | engine | Pastes the clipboard into a part at `at` (default: where it was copied from), maps colours to the palette and selects the pasted voxels. |
| [`model.pose.get`](#modelposeget) | query | engine | The pose the viewport shows: bones out of rest, and where every joint is. |
| [`model.pose.mirror`](#modelposemirror) | command | engine | Reflects the shown pose left to right: each bone of `bones` (default: all, a flipped pose) takes the mirrored pose of its counterpart by name (left/right, or L/R as in arm.L, R_leg); a bone without one mirrors itself. Key it with model.key.set. |
| [`model.pose.reset`](#modelposereset) | command | engine | Puts bones (all by default) back to rest. |
| [`model.pose.set`](#modelposeset) | command | engine | Poses bones and turns Pose view on: location (voxels), rotation (degrees, about X, then Y, then Z of the parent), scale; channels not given stay. A pose is not saved with the model: write it into a clip with model.key.set. |
| [`model.primitive`](#modelprimitive) | command | engine | Draws a shape inscribed in the box min..max: box, ellipsoid, cylinder, cone, pyramid, torus (axis for cylinder/cone/pyramid/torus; flip puts the apex at the low end; hollow = shell thickness). |
| [`model.projection`](#modelprojection) | query | engine | Silhouette of the model from a side as text: the nearest voxel's colour per pixel and its depth. |
| [`model.recipe.record`](#modelreciperecord) | command | engine | Turns a model's undo history into a recipe (TOML, plain values): model.recipe.run of it gives the same model.hash. Works for models made by model.new or model.recipe.run; selection operations cannot be recorded yet. |
| [`model.recipe.run`](#modelreciperun) | command | engine | Builds a new model from a recipe: TOML with [model] (name, voxel_size, palette), [params] and [[step]] cmd/args/repeat. In args "$p" is a parameter, "=expr" a number computed from parameters (+ - * / // % min max abs floor ceil round sqrt), "{expr}" inside strings is replaced ("leg_{i}"); repeat = n runs a step n times with i = 0..n-1. Every step is one undo step. On an error nothing stays open and the error names the line. |
| [`model.recover`](#modelrecover) | command | engine | Opens a copy of a model (for example an editor autosave after a crash) as a new unsaved model that refers to the original path, so model.save writes over the original. 'path' empty or absent: the model had never been saved. |
| [`model.redo`](#modelredo) | command | engine | Redoes `steps` undone changes (a new edit drops them). |
| [`model.reference.add`](#modelreferenceadd) | command | engine | Hangs a picture (PNG, JPEG) in the viewport to model after. It is not part of the model: export leaves it out. The file is read from `path` every time the model is opened. |
| [`model.reference.list`](#modelreferencelist) | query | engine | Reference pictures of the model. |
| [`model.reference.remove`](#modelreferenceremove) | command | engine | Removes a reference picture (the file stays). |
| [`model.reference.set`](#modelreferenceset) | command | engine | Moves or changes a reference picture. |
| [`model.save`](#modelsave) | command | engine | Saves a model as <name>.vfmodel.toml (meta, palette, parts: readable text) plus <name>.vfmodel.bin (voxels, zstd) next to it. Without 'path' saves where it was opened or last saved. Equal models give byte-identical files. Paths are relative to the engine's working directory or absolute. incremental: true saves the next free version instead (robot_001, robot_002, ...). |
| [`model.sculpt`](#modelsculpt) | command | engine | Sculpts the surface with a soft brush along a stroke. draw: raise along the surface normal; clay: add a flat layer and fill dents; smooth: round off; flatten: level to the mean height; inflate: grow in all directions; grab: pull the voxels at the first point to the last one; pinch: draw towards the brush axis; crease: cut a sharp groove. Points are voxels of the surface. |
| [`model.select`](#modelselect) | command | engine | Selects non-empty voxels of a part (default: the active part): by box (min..max), color (optionally within min..max), wand (connected from start; same_color=false: any colour), face (the flat region of exposed faces at start facing `normal`, like a click on a surface), rect / lasso (voxels whose centre is inside a rectangle or polygon in view pixels with the current camera, at any depth), all, invert, grow, shrink (one voxel layer), none. mode: replace, add, subtract, intersect. The selection is not saved and not undone. |
| [`model.selection`](#modelselection) | query | engine | The current selection (made by a person in the editor or by model.select): part, voxel count, bounds, colours. |
| [`model.selection.delete`](#modelselectiondelete) | command | engine | Erases the selected voxels. |
| [`model.selection.paint`](#modelselectionpaint) | command | engine | Recolours the selected voxels. |
| [`model.set_voxels`](#modelset_voxels) | command | engine | Sets single voxels: [x, y, z, color] or [x, y, z] with the top-level colour (colour 0 / "empty" erases). Batch: up to 1 000 000 per call. |
| [`model.stats`](#modelstats) | query | engine | Size and content: voxel count, bounds, colours used with counts, bricks, memory, 6-connected components (null if the bounds exceed 2^24 voxels). |
| [`model.transform_selection`](#modeltransform_selection) | command | engine | Moves the selected voxels: mirror along an axis, rotate by quarter turns (right-hand rule) around the selection centre, then move by an offset; copy=true keeps the originals. The selection follows. |
| [`model.tube`](#modeltube) | command | engine | A round tube through points: pipes, ropes, horns, branches. Each point may have its own radius. |
| [`model.undo`](#modelundo) | command | engine | Undoes the last `steps` changes of the model (each editing command is one step). |
| [`nav.path`](#navpath) | query | engine | The way over the blocks for a body: points in the middles of cells, how it gets there if not by walking (jump, drop, climb). found: path, nearest (the goal cannot be reached: to the closest place) or none. At most 256 points are listed, 'points' counts all. |
| [`nav.status`](#navstatus) | query | engine | Entities with core:walk: how many are idle, searching, walking, arrived or without a way; searches that wait or run, and how many cells all searches looked at. entity: the state and the rest of its path. |
| [`particles.burst`](#particlesburst) | control | engine | Throws particles once, as the event core:burst does: at pos, or from the entity 'at' (pos counts from it), towards dir. state: the block whose pieces fly (particles with 'block'). They move with the ticks. |
| [`particles.list`](#particleslist) | query | engine | Particles of the content packs (<pack>/particles/*.toml): how many at once, how long they live, how they fly. |
| [`particles.status`](#particlesstatus) | query | engine | How many particles are alive, how many entities throw them (core:particles), how many did not fit, and the last bursts, the newest last (512 are kept; works headless, too). since: only after this number; count counts all found. |
| [`physics.raycast`](#physicsraycast) | query | engine | The first thing along a ray: a block by its real shape (over a slab, through an open door) or an entity with a core:body. From the eye of an entity along its core:look, or from pos along dir. Returns hit (none, block, entity), distance, the face it came through, point. |
| [`physics.shape`](#physicsshape) | query | engine | What a voxel state is to a core:body (solid) and to a ray (outline): boxes [[min], [max]] in blocks. A fence is 1.5 high to a body. |
| [`plan.get`](#planget) | query | engine | Everything about some cards: tasks, notes, arrows, place. |
| [`plan.info`](#planinfo) | query | engine | The plan in short: how many cards have each status, groups, and a line per card (tasks: done/all, waits_for: cards before it that are not done). plan.get tells more about some of them. |
| [`plan.layout`](#planlayout) | command | engine | Places all cards anew: what comes first is lower, groups are blocks. Moves what people have arranged by hand: ask first. |
| [`plan.new`](#plannew) | command | engine | Starts a project plan: a map of cards with a status, tasks and arrows to what they open. One text file in the repository of the project; every edit is written to it at once. |
| [`plan.next`](#plannext) | query | engine | What can be worked on now: cards with nothing unfinished before them; those in progress first, then ready, then planned. |
| [`plan.open`](#planopen) | command | engine | Opens a project plan (*.vfplan.toml). |
| [`plan.redo`](#planredo) | command | engine | Repeats what plan.undo took back. |
| [`plan.remove`](#planremove) | command | engine | Removes cards with their arrows, and groups (their cards stay). |
| [`plan.set`](#planset) | command | engine | Adds and changes cards and groups, all as one undo step; an error changes nothing. A card with an unknown or no id is new (needs a title) and gets a free place. Only given fields change. after: ids of the cards that come first (add_after, remove_after change the list). tasks replaces the list and keeps the ticks; add_tasks, remove_tasks, done, undone name tasks by exact text or number from 1. Set status yourself: ticking tasks does not change it. |
| [`plan.show`](#planshow) | control | engine | Shows the Plan page of the editor window, or with show = false the viewport again. card: selects it and brings it to the middle. |
| [`plan.undo`](#planundo) | command | engine | Undoes the last change of the plan. |
| [`profiler.frame_stats`](#profilerframe_stats) | query | engine | Rendering statistics: frames drawn, frame interval (mean, p99, fps; window only), CPU time to update meshes and record the last frame, its GPU time, draw calls and quads drawn, and the model's meshes (bricks, quads, bricks meshed last frame, pending, mesh time, GPU arena use); world: the same for the chunks of the voxel world. |
| [`profiler.tick_stats`](#profilertick_stats) | query | engine | Wall-clock tick durations since the last reset (the last 4096 ticks at most): mean, p50, p99 and max in ms. reset=true starts a new window after reading. Profiling only: logic never sees wall time. |
| [`replay.status`](#replaystatus) | query | engine | How far --replay is: ticks run and the end of the journal, commands played, skipped (editors, files) and failed; a failure means that the replay went another way than the run. sim.step moves it on; at the end the simulation pauses. |
| [`resource.get`](#resourceget) | query | engine | Reads a resource as JSON; with schema=true also returns its JSON Schema. |
| [`resource.list`](#resourcelist) | query | engine | Lists world resources (engine and game singletons). |
| [`resource.reload`](#resourcereload) | command | engine | Reads resources/*.toml and the tables of the game (content.list) again: tune numbers of the game while it runs. All or nothing; fields that the files do not name keep their values. |
| [`resource.save`](#resourcesave) | command | engine | Keeps a resource of the game for this player on this computer, for settings: a game in a window reads it at the next start, over the values of the content. Headless nothing is written. |
| [`resource.set`](#resourceset) | command | engine | Changes fields of a game resource (partial update, validated against its schema). Journaled. |
| [`saves.delete`](#savesdelete) | control | engine | Deletes a world and its backup for good: ask the player first. Not the one that is played. |
| [`saves.list`](#saveslist) | control | engine | The worlds of the player, the last played first: folders with a save, a title, a date, the minutes of play and a picture. kind: only those (kept for the resource core:saves, which screens show; "": all). In a window they lie in the player's folder, headless in <log dir>/saves. |
| [`saves.load`](#savesload) | command | engine | Opens a world of the list like world.load with allow_missing, and keeps it as it was as its backup. After an error (also in core:saves) the running world stays. |
| [`saves.new`](#savesnew) | command | engine | Makes the running world a new one of the list and saves it in the background. From then on world.save without a path and world.autosave go there and keep date, minutes and picture. kind and note belong to the game: which mode it is, what to show under the title. |
| [`saves.rename`](#savesrename) | control | engine | Another title; the id stays. |
| [`saves.restore`](#savesrestore) | control | engine | Brings back the world as it was when it was opened last; what it is now becomes the backup, so doing it twice changes nothing. Not the one that is played. |
| [`shape.list`](#shapelist) | query | engine | Shape templates of block families: stairs, fence, door, ... with their states, parameters (in 1/16 of a block) and tags. With `shape`: one of them, also its neighbour rules and material slots. |
| [`shape.load`](#shapeload) | command | engine | Adds a shape template from a .vfshape.toml file, or replaces the one of the same name; open families that use it are rebuilt. |
| [`shape.preview`](#shapepreview) | command | engine | Opens one state of a shape as a new model: a part per element, the palette named by material slots. To draw a template by hand, change it, save it as a model and name the file in `model` of a .vfshape.toml. |
| [`sim.pause`](#simpause) | control | engine | Pauses the simulation (ticks stop; RPC keeps working). |
| [`sim.resume`](#simresume) | control | engine | Resumes real-time simulation. |
| [`sim.set_speed`](#simset_speed) | control | engine | Sets the real-time speed multiplier (1 = tick_rate ticks per second). Ignored with --fast. |
| [`sim.status`](#simstatus) | query | engine | Simulation state: tick, paused, speed, tick rate. |
| [`sim.step`](#simstep) | control | engine | Pauses the simulation and runs exactly `ticks` ticks now; returns when they are done. |
| [`stages.check`](#stagescheck) | query | engine | Mistakes: a thing that can be got too early, only later or never, a quest that gives too early or cannot be done. Holes: no goal, enemies, quests or things on a stage, things not in the game yet. |
| [`stages.get`](#stagesget) | query | engine | Everything about one stage: all things that can first be got on it, its quests, what is wrong. |
| [`stages.info`](#stagesinfo) | query | engine | The stages in order: goal, what each begins with (start), what should be got on it (things), new enemies, how many things can really be got first there and how many quests. never: things nobody can get. |
| [`stages.open`](#stagesopen) | command | engine | Opens the stages of the game (*.vfstages.toml): wood, stone, copper... with the encyclopedia and the board of quests they are computed from. |
| [`stages.redo`](#stagesredo) | command | engine | Repeats what stages.undo took back. |
| [`stages.remove`](#stagesremove) | command | engine | Removes a stage; what was on it moves to the others. |
| [`stages.set`](#stagesset) | command | engine | Adds and changes stages, one undo step; an error changes nothing. start: things a stage begins with, made on the one before it: all that needs them comes no earlier. things: should be got here for the first time, checked. before: the stage to stand before, "" the last. |
| [`stages.show`](#stagesshow) | control | engine | Shows the page of the stages in the editor window, or with show = false the viewport again. |
| [`stages.undo`](#stagesundo) | command | engine | Undoes the last change of the stages. |
| [`stages.why`](#stageswhy) | query | engine | Why a thing belongs to its stage: the row that gives it, what that needs, and the same of those. |
| [`systems.list`](#systemslist) | query | engine | Registered systems in execution order: phase, order, period, owner, component terms and declared resources. |
| [`ui.click`](#uiclick) | command | engine | Clicks in the middle of an element of a screen, as with the mouse, and runs what it asks for. An error if it is not visible or something lies over it. |
| [`ui.hover`](#uihover) | command | engine | Puts the mouse over an element of a screen: hints appear. |
| [`ui.read`](#uiread) | query | engine | The screens of the game as text: what is visible now, each element with an id or a text, its place in pixels. Works without a window. |
| [`ui.reload`](#uireload) | command | engine | Reads <pack>/ui again: change how the screens look while the game runs. |
| [`ui.type`](#uitype) | command | engine | Writes into a text field of a screen, instead of what stands there; enter: then presses Enter. |
| [`view.ascii_slice`](#viewascii_slice) | query | engine | One layer of the world as text, a character per voxel: '.' air, ' ' not loaded, the legend explains the rest. Axis y (default) is the top view, z the front view, x the right view. Another channel shows its values. Default region: all loaded chunks. |
| [`view.camera`](#viewcamera) | control | engine | Reads or moves the viewport camera (orbit camera, Blender-style; units are model voxels, Y up, the model faces +Z). view: front\|back\|right\|left\|top\|bottom\|three_quarter\|three_quarter_back sets the direction; frame=true fits the active model; target, yaw and pitch (degrees; yaw 0 looks at the front, pitch > 0 from above), distance and ortho set the rest. Returns the camera. The viewport fits each model once when it is first shown. |
| [`view.clip`](#viewclip) | control | engine | Section view: shows only voxels inside a box (min, max: model voxels, inclusive) or one layer (axis x\|y\|z, default y, and layer), so the inside of a model can be seen and picked; off=true shows everything. Only the view changes, never the model. Without params returns the current clip. |
| [`view.cursor`](#viewcursor) | control | engine | Reads or moves the 3D cursor: where new bones appear, a centre for model.part.transform. position (model voxels) or to: origin, part (centre of the active part), selection. |
| [`view.options`](#viewoptions) | control | engine | Shading and overlays of the viewport. shading: solid (flat palette colours, for editing), studio (materials under a soft key light that follows the camera) or sun (materials under a sun fixed at sun [yaw, pitch]); shadows and glow of emissive voxels belong to these two; game: the sky, sun and colours of the voxel world, and the stand shows its blocks with the textures family.bake would write. Overlays: grid (floor grid and axes, X red, Z blue), ao (voxel ambient occlusion), xray (the model see-through, selections visible behind it), selection (tint the selected voxels) and local (Local view: show only these parts; [] shows all; the model itself does not change). Without params returns the current values. |
| [`view.pick`](#viewpick) | query | engine | The voxel under a pixel of the viewport (x, y from the top-left; the viewport is the window, or 1280x720 headless, or width x height) or along a ray (origin, direction in model voxels): voxel, the face normal it was hit through, place (the empty cell in front of that face, where a new voxel would go), part and colour (of the world after view.world show: its state). Hidden parts and voxels outside view.clip are skipped. |
| [`view.render`](#viewrender) | query | engine | Renders a model to a file with materials and light (shading default studio), fitted to the picture. .png: one picture; `views` directions around the model and `frames` moments of `clip` make a sprite sheet (a row per direction, a column per frame, one scale). .gif: plays `clip` (at its speed, or `frames` in total) and/or turns the model (turntable; the default without a clip). `yaw` and `pitch` (degrees) replace those of `view`. The viewport does not change; view.screenshot shows the viewport itself. |
| [`view.screenshot`](#viewscreenshot) | query | engine | Renders the active model (or the world after view.world show) offscreen (works headless) to a PNG file: view=current (the viewport camera; default), a named view fitted to the model (front, back, right, left, top, bottom, three_quarter, three_quarter_back) or turntable4 (front, right, back, left from 30 degrees above, tiled 2x2). width/height per view (default 512); grid overrides the overlay. The viewport camera is not moved. window=true instead captures the editor window as it looks (viewport and interface panels; windowed engine only). |
| [`view.settings`](#viewsettings) | control | engine | The picture as this computer can draw it: vsync, fullscreen, max_fps (0: no limit), scale (the world is drawn smaller and stretched, the interface stays sharp; the window only), plants (metres at which grass and flowers are gone, 0: never), leaves (metres from which leaves are drawn without holes, which is faster; 0: all of them), far (metres of simplified land beyond the loaded chunks, 0: none), ao (soft shadows in corners), shadows (of the sun while the clock runs: 0 none, 2 up to 72 m, 3 up to 200 m), ui_scale (of the game's screens), safe (no shadows, no holes in leaves and no far land whatever the others say: turned on by itself after the graphics card failed). Only the view changes. Without params returns the current values. |
| [`view.timeline`](#viewtimeline) | control | engine | What the viewport shows of the animation: clip (id or name; 0: none) at frame (fractions between frames), play (runs in real time), pose (false: the parts at rest), onion [before, after, step]: ghosts of nearby frames. Giving a clip or a frame turns pose on. view.screenshot and view.pick see the same. Without params returns the current state. |
| [`view.world`](#viewworld) | control | engine | Shows the voxel world in the viewport instead of the active model (the window without --editor starts so). show; cut: a height, voxels at it and above are hidden and the cut stone gets a dark lid (false: off); fly: free flight (Tab in the window: WASD, Q, E, right button to look). The world has a camera of its own: view.camera moves the one that is shown, frame=true fits it to the first source of interest or to the loaded chunks. view.screenshot and view.pick follow. Only the view changes. follow: the camera hangs behind the eye of an entity with core:look, distance metres away or nearer if a block is in the way. Without params returns the current state. |
| [`wiki.check`](#wikicheck) | query | engine | What is wrong or not finished: links to nothing, entries without a text, empty fields of planned entries, cards the plan does not have, content files with mistakes. |
| [`wiki.find`](#wikifind) | query | engine | Entries in short (entry: "section/id", title, status, group, part_of) by section, group, status and text in the title, id or description. found: how many there are in all. |
| [`wiki.get`](#wikiget) | query | engine | Everything about some entries: text, fields, links in both directions, cards of the plan. content: the file and line of the game it comes from. |
| [`wiki.info`](#wikiinfo) | query | engine | The encyclopedia in short: sections with their fields and how many entries are an idea, planned or in the game. Start here, then wiki.find and wiki.get. |
| [`wiki.new`](#wikinew) | command | engine | Starts an encyclopedia of the project: sections (monsters, items, mechanics: whatever the game has) with entries. One text file in the repository of the project; every edit is written to it at once. plan: the *.vfplan.toml whose cards entries may name, relative to the file. |
| [`wiki.open`](#wikiopen) | command | engine | Opens an encyclopedia (*.vfwiki.toml). |
| [`wiki.redo`](#wikiredo) | command | engine | Repeats what wiki.undo took back. |
| [`wiki.remove`](#wikiremove) | command | engine | Removes entries with the links to them, and sections with their entries. Of an entry from the game's content only what was written about it goes. |
| [`wiki.set`](#wikiset) | command | engine | Adds and changes entries and sections, all as one undo step; an error changes nothing. entry: "section/id"; an unknown one is new and needs a title; only "section" gives it a free id. Only given fields change; fields: {field: text, number, list or null}, a link holds ids of the section it goes to. rename: another id, links follow. An entry of the game's content gets its values and status from there, here only what the content does not say is added. sections: fields replaces the list; source: content files whose tables are entries (one '*' in the name), more: files that add values to them by id, key of a field: where it is in the content ("surface.state"). Many entries are easier to look through in groups of the section (match: ids with one '*'; group of an entry goes before it). parts of an entry: ids (one '*') shown inside it, as the leaves and the log of an oak. |
| [`wiki.show`](#wikishow) | control | engine | Shows the Encyclopedia page of the editor window, or with show = false the viewport again. entry: "section/id" or a section to go to, with edit as a form. text: what to search for. |
| [`wiki.undo`](#wikiundo) | command | engine | Undoes the last change of the encyclopedia. |
| [`world.autosave`](#worldautosave) | control | engine | Saves the world by itself, in the background: every `seconds` of the world (the time of a pause does not count; 0: off) and with on_exit when the engine closes. Goes to the folder the world was saved to or loaded from last; a world without one is not saved. Off at the start. Without params returns the current state. |
| [`world.biome`](#worldbiome) | query | engine | The biome at 'pos' (y does not matter) and the height of the ground there; with 'find': of the nearest place with that biome. Nothing has to be loaded. |
| [`world.blueprint.info`](#worldblueprintinfo) | query | engine | One blueprint: size, how many blocks of each type it takes, markers and joints. |
| [`world.blueprint.list`](#worldblueprintlist) | query | engine | Blueprints of the content packs and those saved or opened here. |
| [`world.blueprint.open`](#worldblueprintopen) | command | engine | Reads a blueprint file as 'own:<name>'; without 'name' it is called like the file. |
| [`world.blueprint.place`](#worldblueprintplace) | command | engine | Builds a blueprint in the world. pos: its corner with the lowest x and z, on the height of its ground layer; turns: quarters clockwise seen from above, doors and stairs turn too. Then the neighbours connect. Returns the markers in world coordinates. |
| [`world.blueprint.save`](#worldblueprintsave) | command | engine | Copies a box of the world, up to 128 voxels a side, into a blueprint 'own:<name>' and, with 'path', into a text file (docs/architecture/06, "Чертежи"). Blueprints without a file are gone when the engine stops. air: false leaves out the air, so placing it keeps what stands there. ground: how many layers are cellar. markers: named places for the game, in world coordinates. |
| [`world.create`](#worldcreate) | command | engine | Replaces the voxel world by a new one: empty, filled on demand by a terrain (world.generate, world.interest.set). Without 'terrain' nothing is generated. Unsaved voxels are lost. Entities and resources stay, unless fresh: true: then all entities go, the resources of the game are as at the start and the ticks count from 0, as for a new game. |
| [`world.create_chunks`](#worldcreate_chunks) | command | engine | Loads the chunks (32^3) that a box touches, filled with air; loaded chunks stay as they are. Voxels can be edited only in loaded chunks. At most 131072 chunks per call. |
| [`world.fill_box`](#worldfill_box) | command | engine | Fills a box with one voxel state (or a value of another channel). Returns how many voxels changed. Fails without changes if a part of the box is not loaded. |
| [`world.find_voxels`](#worldfind_voxels) | query | engine | Counts voxels of a type (any state) or of one exact state in a box or in the whole loaded world. Returns `count`, their `bounds` and the first `limit` positions. |
| [`world.fluids`](#worldfluids) | query | engine | Fluids that flow (voxel types with 'flow'): their types; still: nothing moves; moving: cells that will be looked at; waiting: cells at the edge of the loaded chunks; since the start: changed voxels, looked_at cells, dropped ones (too many at once). A state is type[level=source\|1..reach\|falling]. |
| [`world.generate`](#worldgenerate) | command | engine | Loads the chunks (32^3) that a box touches now, from the terrain of the world; loaded chunks stay as they are. At most 131072 chunks per call. |
| [`world.get_voxels`](#worldget_voxels) | query | engine | Voxels of a box (up to 2^18) that differ from the channel default (air), ordered by y, z, x. `loaded` is false if a part of the box is not loaded. |
| [`world.grow`](#worldgrow) | command | engine | The blocks in the box live through that many seconds at once (rules 'changes' of the types): plants grow, leaves without a log fall. What needs changing neighbours, spreading and fire, does not happen. |
| [`world.growth`](#worldgrowth) | query | engine | Living blocks: chunks that have some, their beats (one every 32 ticks) and changes so far, structures grown and those that had no room. |
| [`world.hash`](#worldhash) | query | engine | Deterministic hash of the world state (saved components of all entities, game resources and saved voxel channels, generated chunks included). `saved` covers what world.save keeps: without generated chunks, equal after world.load. Equal seeds and command journals must give equal hashes. |
| [`world.interest.remove`](#worldinterestremove) | command | engine | Removes a source of interest. |
| [`world.interest.set`](#worldinterestset) | command | engine | Adds or moves a source of interest: chunks around it are loaded while the simulation ticks, nearest first, and chunks that no source wants are unloaded (edited ones are kept aside with their contents). Without sources nothing is loaded or unloaded by itself. With 'entity' instead of 'pos' the source goes with that entity and ends with it. |
| [`world.light`](#worldlight) | query | engine | The light at a voxel, 0..15: sky (as by day), lamps [r, g, b]; level: how bright it is now, the brighter of the sky times daylight and the lamps. The voxel of a solid block is dark: ask for the air beside it. |
| [`world.load`](#worldload) | command | engine | Replaces the world by a save: voxels, all entities, resources, tick and seed; on any error the running world stays. Entities get new ids and keep their numbers. Fields of resources set by content packs or saved by resource.save keep their values. Sources of interest are not part of a save. An old save with voxels only (entities: null) leaves the rest as it is. Voxel subscribers get no changes for it. |
| [`world.place`](#worldplace) | command | engine | Places one block the way a person would: turned by the `orient` rules of its type (properties written in 'state' stay), doors with both halves, then the neighbours connect. look: the horizontal direction the person looks in; face: the side of the block that was clicked; hit_y: how high on it. Returns the state the block got, 'changed' and 'settled' (voxels the neighbour rules changed). |
| [`world.raycast`](#worldraycast) | query | engine | First voxel on a ray that is neither air nor fluid, with the face the ray enters. Chunks that are not loaded count as air. |
| [`world.save`](#worldsave) | command | engine | Saves the world into a folder: voxels, entities with core:persistent (awake and asleep), resources of the game, tick and seed. After the first time only changed chunks are written. Without 'path' saves where the world was saved or loaded last. An interrupted save leaves the previous one intact. background: true returns at once, see world.save_status. left_out: living entities without core:persistent, they are not part of the world. Events on their way are not saved. |
| [`world.save_status`](#worldsave_status) | query | engine | The folder of the world, the number of unsaved chunks, whether a background save runs and how the last save ended. |
| [`world.set_voxels`](#worldset_voxels) | command | engine | Writes single voxels, up to 65536 per call; the last write of a voxel wins. Returns how many writes changed a voxel. Fails without changes if a voxel is not loaded. |
| [`world.sites`](#worldsites) | query | engine | Buildings and dungeons that the terrain has around a place, the nearest first: their pieces and markers. Computed: nothing has to be loaded, and what players changed does not show. |
| [`world.stats`](#worldstats) | query | engine | Loaded chunks and their bounds, memory, non-air voxels, edit counters and the voxel channels. |
| [`world.stream_status`](#worldstream_status) | query | engine | Terrain and seed of the world, sources of interest, loaded, parked (edited, out of interest) and requested chunks. idle: every wanted chunk is loaded. |
| [`world.terrains`](#worldterrains) | query | engine | Terrains of the loaded content packs (<pack>/worldgen/*.toml). |
| [`world.time`](#worldtime) | query | engine | The time of day (resource core:day): on: the clock goes; hour 0..24, day, length of a day in seconds, daylight 0 (night) .. 1, sun_height in degrees (below 0: under the horizon). |
| [`world.time.set`](#worldtimeset) | command | engine | Sets the time of day; what is left out stays. A world begins with on = false: the clock stands and the light does not depend on it. The time is saved with the world. |
| [`world.use`](#worlduse) | command | engine | Uses a block the way a hand would: opens or closes a door (both halves), a gate, a hatch. What it switches is 'interact' of the type in voxels/*.toml. Returns the new state. |
| [`world.voxel_types`](#worldvoxel_types) | query | engine | Voxel types of the loaded content packs with their properties, flags and slice symbols. |
| [`world.weather`](#worldweather) | query | engine | The weather (resource core:weather): now, on (it changes by itself), clouds, rain, fog, wet 0..1, wind [x, z], minutes_left, and the kinds of the packs (<pack>/weather/*.toml). With 'pos' also what falls on that voxel: none, rain or snow by the biome, amount 0 under a roof. |
| [`world.weather.set`](#worldweatherset) | command | engine | Changes the weather; what is left out stays. A world begins without any and with on = false. name: a kind of the packs, "" for none; it comes within about 20 seconds, with at_once now. minutes: until the next one, which comes only with on = true. Saved with the world. |

## `audio.list`

Sounds of the content packs (<pack>/sounds/*.toml): files, group, volume, pitch, vary (of the pitch, both ways), range (metres to silence; 0: heard everywhere), loop.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `audio.log`

Which sounds have played, the newest last (512 are kept; works headless, too): number, tick, file, pos, distance to the listener, volume there, heard. The listener is the entity that view.world follows, else the camera of the world. since: only after this number; by_sound counts all found.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `limit` | integer 1..512 | `50` |  |
| `since` | integer ≥ 0 | — |  |
| `sound` | string | — |  |

## `audio.play`

Plays a sound once, as the event core:sound does: at pos, or along with the entity 'at' (pos counts from it). Without both: right at the ears, to listen to it. Returns what audio.log keeps. Loops belong to entities: core:emitter.

Вид: control · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `at` | integer ≥ 0 | — |  |
| `pitch` | number 0.1..10 | — |  |
| `pos` | array of number | — |  |
| `sound` | string | **обязателен** |  |
| `volume` | number 0..4 | — |  |

## `audio.settings`

Volumes of the player, 0..1: master and the groups effects, ambient, music, ui. Without params returns the current ones.

Вид: control · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `ambient` | number 0..1 | — |  |
| `effects` | number 0..1 | — |  |
| `master` | number 0..1 | — |  |
| `music` | number 0..1 | — |  |
| `ui` | number 0..1 | — |  |

## `audio.status`

The sound card (null: headless, --no-sound or none), playing voices, the loudest value since the last call (peak, 0..1), volumes.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `audio.stop`

Everything that plays fades out. Loops of core:emitter begin again.

Вид: control · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `bench.ascii_slice`

A layer of the stand as text, a character per block.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `y` | integer ≥ 0 | `0` |  |

## `bench.check`

Looks for mistakes: in every state of the families on the stand (or of `family`) empty or badly turned geometry, slots that flicker, low collision; on the stand one-sided connections, lost door halves, unknown blocks. `coverage`: how many states of each block the stand shows.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `family` | string | — |  |

## `bench.clear`

Empties the stand (one undo step).

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `bench.fill`

Fills a box of the stand (min, max inclusive) with a block or air.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `block` | string | **обязателен** |  |
| `max` | array of integer | **обязателен** | opposite corner, inclusive |
| `min` | array of integer | **обязателен** | corner in blocks |

## `bench.info`

The stand: size, number of blocks, models, file, hash.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `bench.inspect`

A block of the stand: its state, which rules fired and why, covered sides, boxes.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `pos` | array of integer | **обязателен** | [x, y, z] in blocks |

## `bench.interact`

Uses a block: opens a door or a gate, presses a button.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `pos` | array of integer | **обязателен** | [x, y, z] in blocks |

## `bench.layout`

Clears the stand and arranges what checks the blocks of a family (default: of all open ones): their free states, fences and walls in lines, corners, T and crosses, next to full blocks and gates, stairs in inner and outer rings. The stand grows if needed. One undo step.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `family` | string | — |  |

## `bench.model.add`

Puts a voxel model (a character, a chest) on the floor of a block, turned to `facing`, at rest or as it is at `frame` of `clip`. Neighbour rules do not see it. bench.show reads changed files again.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `clip` | string | — |  |
| `facing` | "north" / "east" / "south" / "west" | `"south"` |  |
| `frame` | integer ≥ 0 | `0` |  |
| `path` | string | **обязателен** | *.vfmodel.toml |
| `pos` | array of integer | **обязателен** | [x, y, z] in blocks |

## `bench.model.remove`

Takes a model off the stand.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `index` | integer ≥ 0 | **обязателен** | place in the models of bench.info |

## `bench.new`

Opens an empty test stand for blocks (default 24 x 12 x 24) and shows it. x east, y up, z south. An unsaved stand is replaced only with discard = true.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `discard` | boolean | `false` |  |
| `size` | array of integer | — |  |

## `bench.open`

Opens a stand (.vfbench.toml) and the families it uses.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `discard` | boolean | `false` |  |
| `path` | string | **обязателен** |  |

## `bench.place`

Places blocks ("air" removes) as a person would: `look` (where the person looks), `face` (the clicked side) and `hit_y` turn the block by its rules, unless the state names the property. Neighbours adapt: fences join, stairs make corners, doors take both halves. raw = true: exactly the given states, no rules.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `cells` | array of object | **обязателен** |  |
| `face` | "north" / "east" / "south" / "west" / "up" / "down" | `"up"` |  |
| `hit_y` | number 0..1 | `0` |  |
| `look` | "north" / "east" / "south" / "west" | `"north"` |  |
| `raw` | boolean | `false` |  |

## `bench.redo`

Repeats what bench.undo took back.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `bench.save`

Saves the stand as .vfbench.toml (default: its own file).

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `path` | string | — |  |

## `bench.show`

Shows the stand in the viewport (its tab may have been closed); mannequin puts a 1.8 m figure next to it.

Вид: control · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `mannequin` | boolean | — |  |

## `bench.undo`

Undoes the last change of the stand or of a family.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `board.accept`

Takes drafts, rows or all of a group, into the game. Only a person may: refused for agents.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `group` | string | — |  |
| `rows` | array of string | — |  |

## `board.check`

What is wrong: rows that never open, without tasks, with things the game does not have or nobody can make, two in one place.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `board.get`

Everything about some rows or a whole group: text, place, fields, what they open, what is wrong.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `group` | string | — |  |
| `rows` | array of string | — |  |

## `board.info`

The board in short: groups, the fields a row may have and a line per row (of one group). board.get tells everything about some of them.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `group` | string | — |  |

## `board.open`

Opens a board (*.vfboard.toml): rows of the game's content, such as quests, as cards on a map per group with arrows to what they open. The file says where the content is; edits go into the files the game reads.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `path` | string | **обязателен** |  |

## `board.redo`

Repeats what board.undo took back.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `board.remove`

Removes rows with the arrows to them, and groups with their rows. One undo step.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `groups` | array of string | — |  |
| `rows` | array of string | — |  |

## `board.set`

Adds and changes groups and rows, all as one undo step; an error changes nothing. Only given values change. A new row needs a title and a group; without pos it is placed right of what it comes after. fields: {field: value, list, {id: count} for counted ones, or null}. A new row of an agent is a draft until a person accepts it. rename: another id, links follow (a game may keep progress by id).

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `groups` | array of object | — |  |
| `rows` | array of object | — |  |

## `board.show`

Shows the page of the board in the editor window, or with show = false the viewport again. row or group: what to go to.

Вид: control · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `group` | string | — |  |
| `row` | string | — |  |
| `show` | boolean | `true` |  |

## `board.undo`

Undoes the last change of the board.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `box.add`

Adds boxes, in 1/16 of a block; angles in degrees about X, Y, Z around origin. One undo step.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `elements` | array of object | **обязателен** |  |

## `box.info`

The open box model: textures, elements with faces and UV.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `box.new`

Starts a block model of boxes with textures: for what does not fit the 16-voxel grid of families (plants, thin and turned parts). The block is 0..16 on each axis, north is -Z. texture_size: pixels of new textures.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `discard` | boolean | `false` |  |
| `name` | string | — |  |
| `texture_size` | array of integer 1..256 | `[16,16]` |  |

## `box.open`

Opens a block model (models/*.toml), a Blockbench project (*.bbmodel) or a Java block model (*.json).

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `discard` | boolean | `false` |  |
| `path` | string | **обязателен** |  |

## `box.redo`

Repeats what box.undo took back.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `box.remove`

Removes boxes.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `indices` | array of integer ≥ 0 | **обязателен** |  |

## `box.save`

Saves the model and its changed textures (PNG, in the textures/ of a pack or next to the model).

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `path` | string | — | <name>.toml |

## `box.set`

Changes the given fields of boxes. One undo step; continue = true joins the previous box.set.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `continue` | boolean | `false` |  |
| `elements` | array of object | **обязателен** |  |

## `box.show`

Shows the model in the viewport, as in a block state: elements whose `when` differs are hidden.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `state` | object | — | property: value; {} shows everything |

## `box.texture.add`

Adds a texture: a file, or a new picture of one colour.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `color` | string | — | #rrggbb, #rrggbbaa or none |
| `path` | string | — |  |
| `size` | array of integer 1..256 | — |  |
| `slot` | string | **обязателен** |  |

## `box.texture.paint`

Paints pixels: pencil (points), line (through points), rect (two corners, filled), fill (area of one colour), replace (the colour everywhere). continue = true joins the last stroke in the history.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `color` | string | **обязателен** |  |
| `continue` | boolean | `false` |  |
| `points` | array of array of integer | **обязателен** |  |
| `slot` | string | **обязателен** |  |
| `tool` | "pencil" / "line" / "rect" / "fill" / "replace" | `"pencil"` |  |

## `box.texture.pixels`

A texture as text: a letter per colour, '.' is see-through.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `slot` | string | **обязателен** |  |

## `box.texture.remove`

Removes a texture from the model; its file stays.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `slot` | string | **обязателен** |  |

## `box.undo`

Undoes the last change of the box model.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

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

## `content.check`

Checks the files of the content packs as content.reload does, without using them: ok and errors with file and line. Screens (ui) are not checked, see ui.reload.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `content.get`

One row of a table of the game, with defaults.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `kind` | string | **обязателен** | items |
| `name` | string | **обязателен** | pack:name, see content.list |

## `content.list`

Tables of the game that content packs fill (<pack>/<kind>/*.toml): the kinds and how many rows each has; with kind the names of its rows and the schema of a row.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `kind` | string | — | items |

## `content.packs`

The content packs in the order in which they are read (after those they depend on), with versions; lost: voxel types that only the world still has; watching: files are read again when they change (the window, --watch-content); errors: of the last content.reload.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `content.reload`

Reads every kind of content of the packs again (types and models of blocks, textures, terrains, entity models, sounds, particles, creatures, tables, resources, screens). All or nothing: with an error in a file nothing changes and the error names file and line. Voxels keep their types; those of a type that is gone stay as placeholders ('lost') and return with the file ('back'). moved: states renumbered because their type got other properties. Runs by itself when files change, see content.packs.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `creature.list`

Kinds of creatures of the content packs (<pack>/creatures/*.toml), their behaviour in order and how many live.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `creature.spawn`

A creature of this kind at pos (feet), with all components its file names.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed, dev_only, cheat

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `kind` | string | **обязателен** | pack:name |
| `pos` | array of number | **обязателен** |  |
| `yaw` | number -360..360 | `0` |  |

## `creature.status`

What all creatures do, how many appeared and went. entity: what it does, whom it has in mind, whether it sees or hears them, seconds since it noticed them.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `entity` | integer ≥ 1 | — |  |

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

## `engine.crashes`

Reports about crashes and lost graphics cards of engines with this log folder, newest first (10 are kept): the text (what, tick, stack), the command journal for `vfctl replay`, a minidump.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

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

## `entity.find`

The entity with a number (core:persistent): its id, or the chunk it sleeps in while that is not loaded.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `number` | integer ≥ 1 | **обязателен** |  |

## `entity.inspect`

All components of one entity with their values (tags as true).

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `id` | integer ≥ 1 | **обязателен** | entity id |

## `entity.models`

Models for core:model (<pack>/entities/*.vfmodel.toml) with size, bones for core:attach, clips for core:anim, options and colours for core:variant.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `entity.near`

Entities with core:transform around a point, nearest first, with their distance, position and model.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `limit` | integer 1..1000 | `20` |  |
| `pos` | array of number | **обязателен** | metres |
| `radius` | number 0..256 | `16` |  |
| `with` | array of string | — | only entities with these components |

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

## `entity.stats`

How many entities live and sleep; how many fell asleep, woke or went with their chunk so far.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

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

## `family.bake`

Writes a family into a content pack in the runtime form: voxels/<family>.toml (types and states) and models/<block>.toml (boxes with conditions). Overwrites only files it made itself.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `family` | string | — | family name (default: the only open one) |
| `pack` | string | **обязателен** | folder with pack.toml |

## `family.close`

Closes a family. Its blocks on the stand turn into magenta cubes until it is opened again.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `family` | string | — | family name (default: the only open one) |

## `family.info`

A family in detail: material, and for every block its properties, parameters, tags and neighbour rules.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `family` | string | — | family name (default: the only open one) |

## `family.list`

Open block families and their blocks.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `family.new`

Makes a block family: one material in many shapes. By default a block, slab, stairs, fence, gate, wall and tile of planks. Blocks are named <family>_<shape>.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `color` | string | — | #rrggbb |
| `color2` | string | — | seams, bark or mortar |
| `material` | object | — | slot -> { pattern: solid\|planks\|log\|stone\|bricks, color: #rrggbb, color2 } or { model: 16x16x16 .vfmodel.toml }; null removes the slot |
| `name` | string | **обязателен** |  |
| `params` | object | — | shape parameters in voxels, 1/16 of a block; null: the default |
| `pattern` | "solid" / "planks" / "log" / "stone" / "bricks" | `"planks"` |  |
| `shapes` | array of string | — | see shape.list |

## `family.open`

Opens a family file (.vfblocks.toml).

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `path` | string | **обязателен** |  |

## `family.put`

Adds a block to a family (`shape`), or changes one (`block`): its parameters, allowed values of properties, tags and neighbour rules. `tags` and `rules` replace those of the shape; null brings them back. Rules: connect_sides {tags, full_face}, stair_corner, in_line {property, tags}, pair {property}, orient {facing: look|look_opposite|face, half: hit, axis: face}.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `block` | string | — | the block to change |
| `family` | string | — | family name (default: the only open one) |
| `name` | string | — | new name; <family>_<shape> without one |
| `params` | object | — | shape parameters in voxels, 1/16 of a block; null: the default |
| `rules` | any | — |  |
| `shape` | string | — |  |
| `tags` | any | — |  |
| `values` | object | — | property -> values it keeps, {"half":["bottom","top"]} |

## `family.remove`

Removes a block from a family.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `block` | string | **обязателен** |  |
| `family` | string | — | family name (default: the only open one) |

## `family.save`

Saves a family as .vfblocks.toml (default: its own file).

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `family` | string | — | family name (default: the only open one) |
| `path` | string | — |  |

## `family.set`

Changes the material of a family and the parameters of all its blocks; every block and the stand follow. Only the given keys change.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `family` | string | — | family name (default: the only open one) |
| `material` | object | — | slot -> { pattern: solid\|planks\|log\|stone\|bricks, color: #rrggbb, color2 } or { model: 16x16x16 .vfmodel.toml }; null removes the slot |
| `params` | object | — | shape parameters in voxels, 1/16 of a block; null: the default |

## `game.reload`

Reloads the game module from disk now (state in engine resources survives).

Вид: control · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `gpu.info`

The GPU in use (a discrete one is preferred): name, type, driver, Vulkan version, validation layers. Headless, the first call starts an offscreen GPU device.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `input.action`

Does what a key would do, without a keyboard: taps a button action, holds it (hold true, later false) or moves a motion. The game sees it in the next tick. An error if the mode on top does not hear the action.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `action` | string | **обязателен** | mygame:jump, see input.list |
| `hold` | boolean | — | true: down until hold=false; left out: a tap |
| `motion` | array of number | — | [right, down] in pixels, for motions |

## `input.bind`

Changes the keys of an action; without keys back to the defaults. In a window the choice is saved for the player; headless it lasts until the end.

Вид: control · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `action` | string | **обязателен** |  |
| `keys` | array of string | — | W, Space, Shift, MouseLeft, WheelUp...; [] = no key |
| `like` | string | — | the keys that this action has now |
| `take` | boolean | — | take the keys away from actions that are heard together with this one |

## `input.capture`

The next key or mouse button pressed in the window becomes the key of the action and is taken away from the others; Escape keeps the old one. Then the command 'then' runs, for the screen that asked. input.bind for the same action answers too. Lasts until the answer.

Вид: control · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `action` | string | **обязателен** |  |
| `args` | object | — | of that command |
| `then` | string | — | a command to run afterwards |

## `input.list`

Actions of the game: keys, modes they are heard in, whether they are down now.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `launcher.list`

What the launcher of the project can start (the game, the editor, tests) and how each is doing: idle, running, done, failed, stopped.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `launcher.log`

The last lines an item of the launcher has written.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `id` | string | **обязателен** |  |
| `lines` | integer 1..2000 | `60` |  |

## `launcher.run`

Starts an item of the launcher and returns at once: ask launcher.list or launcher.log how it goes. Only what the file of the launcher lists can be started.

Вид: control · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `id` | string | **обязателен** |  |

## `launcher.stop`

Stops an item. A window is asked to close and may ask about unsaved work; force ends it at once with everything it started, unsaved work is lost.

Вид: control · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `force` | boolean | `false` |  |
| `id` | string | **обязателен** |  |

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

## `mode.list`

Modes of the game and the stack of them, bottom first: the one on top hears the actions.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `mode.pop`

Takes the mode on top away.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `mode.push`

Puts a mode on top: an inventory or a pause over the game.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `mode` | string | **обязателен** | mygame:play, see mode.list |

## `mode.switch`

Replaces the whole stack by one mode; an empty name: no mode, the window is a viewer.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `mode` | string | **обязателен** | mygame:play, see mode.list |

## `model.activate`

Makes a model the default target of model.* commands.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `model` | integer ≥ 1 | **обязателен** | model id (default: the active model) |

## `model.ascii_slice`

One layer of the model as text: a character per voxel ('.' empty, legend maps characters to colours). Axis z reads like the front view, x like the right view, y like the top view.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `axis` | "x" / "y" / "z" | `"y"` |  |
| `layer` | integer | **обязателен** | coordinate along axis |
| `max` | array of integer | — | crop corner |
| `min` | array of integer | — | crop corner (default: model bounds) |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `part` | any | — | part id or name; default or "*": all visible parts |

## `model.bone.add`

Adds a bone: `head` is the joint, `tail` only shows where the bone points (model coordinates, voxels; fractions allowed). `parts` follow the bone; a part without a bone follows its parent part. At rest a bone has the axes of the model.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `head` | array of number | **обязателен** |  |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `name` | string | **обязателен** |  |
| `parent` | any | — |  |
| `parts` | array of any | — |  |
| `tail` | array of number | — |  |

## `model.bone.list`

Bones of the skeleton with the parts that follow each.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `model` | integer ≥ 1 | — | model id (default: the active model) |

## `model.bone.remove`

Removes a bone and its keys; its children and parts go to its parent.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `bone` | any | **обязателен** |  |
| `model` | integer ≥ 1 | — | model id (default: the active model) |

## `model.bone.set`

Changes a bone; a new `head` moves the whole bone unless `tail` is given. `parts` replaces the list of parts that follow it. The parts stay in place: only the joint moves.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `bone` | any | **обязателен** |  |
| `head` | array of number | — |  |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `name` | string | — |  |
| `parent` | any | — |  |
| `parts` | array of any | — |  |
| `tail` | array of number | — |  |

## `model.brush`

Brush stroke through points (pencil, eraser, paint brush): a sphere swept along the segments, or a cube of half-size floor(radius) stamped at every voxel step. One point = one stamp.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `color` | any | — | palette index, palette name, "empty" or "#rrggbb[aa]" (added to the palette if new) |
| `mode` | "add" / "remove" / "paint" | `"add"` | add: write colour; remove: erase; paint: recolour non-empty voxels |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `part` | any | — | part id or name (default: the active part) |
| `points` | array of array of integer | **обязателен** | stroke points [x, y, z] |
| `radius` | number 0..64 | `1` |  |
| `shape` | "sphere" / "cube" | `"sphere"` |  |

## `model.check`

Looks for mistakes that are hard to see: `overlaps` are parts showing different colours on the same visible face, which flickers (move the voxels into one part, or carve one of them). Hidden overlaps (joints) and parts never shown together are fine.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `model` | integer ≥ 1 | — | model id (default: the active model) |

## `model.clip.add`

Adds an animation clip and shows it. `from`: a copy of another clip. In a loop frame `length` is frame 0 again: put the same key on both.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `events` | array of object | — | [{frame, name}]: replaces the whole list |
| `fps` | number 1..240 | `24` |  |
| `from` | any | — |  |
| `length` | integer 1..1000000 | `24` | frames |
| `loop` | "once" / "loop" / "pingpong" | `"loop"` |  |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `name` | string | **обязателен** |  |

## `model.clip.get`

One clip with all its keys (default: the shown one).

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `clip` | any | — |  |
| `model` | integer ≥ 1 | — | model id (default: the active model) |

## `model.clip.list`

Animation clips of the model.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `model` | integer ≥ 1 | — | model id (default: the active model) |

## `model.clip.mirror`

Replaces the keys of `bones` (default: all, a flipped clip) by the mirrored keys of their counterparts (see model.pose.mirror), `offset` frames later; loops wrap around. Animate one leg, then {bones: ["leg_r"], offset: half the length} makes the other. `name`: into a new clip.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `bones` | array of any | — |  |
| `clip` | any | — |  |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `name` | string | — |  |
| `offset` | integer | `0` |  |

## `model.clip.remove`

Removes a clip.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `clip` | any | — |  |
| `model` | integer ≥ 1 | — | model id (default: the active model) |

## `model.clip.set`

Changes a clip: name, fps, length, loop, events for the game ("step", "hit"). Keys stay where they are: see model.key.move.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `clip` | any | — |  |
| `events` | array of object | — | [{frame, name}]: replaces the whole list |
| `fps` | number 1..240 | `24` |  |
| `length` | integer 1..1000000 | `24` | frames |
| `loop` | "once" / "loop" / "pingpong" | `"loop"` |  |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `name` | string | — |  |

## `model.close`

Closes a model (unsaved changes are lost; the result says if there were any).

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `model` | integer ≥ 1 | — | model id (default: the active model) |

## `model.color_noise`

Breaks up flat colours: spots of the given `colors`, or without them shades of each voxel's own colour (natural stone, wood, grass).

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `amount` | number 0..1 | `1` | share of voxels that change |
| `colors` | array of any | — |  |
| `max` | array of integer | — | opposite corner, inclusive |
| `min` | array of integer | — | corner of the box to colour (default: the whole part) |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `only` | any | — | palette index, palette name, "empty" or "#rrggbb[aa]" (added to the palette if new) |
| `part` | any | — | part id or name (default: the active part) |
| `scale` | integer 1..256 | `1` | size of the spots in voxels; 1: every voxel by itself |
| `seed` | integer ≥ 0 | `0` |  |
| `selection` | boolean | `false` | only selected voxels |
| `shades` | integer 2..32 | `5` |  |
| `variation` | number 0..1 | `0.1` | how much darker and lighter the shades get |

## `model.copy`

Copies the selected voxels with their colours to the clipboard (shared by all open models).

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `model` | integer ≥ 1 | — | model id (default: the active model) |

## `model.export`

Exports a model with its modifiers applied. .glb or .gltf: glTF 2.0 for Blender and other tools (visible parts as nodes, palette texture, materials, metres). .obj: with an .mtl next to it. .vox: MagicaVoxel, one shape per part; fails above 255 colours or 256 voxels along an axis; loses palette names, part parents and locks.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `path` | string | **обязателен** | ends with .glb, .gltf, .obj or .vox |

## `model.fill_box`

Fills the box min..max (inclusive corners, any order) in the part: add, remove or paint.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `color` | any | — | palette index, palette name, "empty" or "#rrggbb[aa]" (added to the palette if new) |
| `max` | array of integer | **обязателен** | opposite corner (inclusive) |
| `min` | array of integer | **обязателен** | corner |
| `mode` | "add" / "remove" / "paint" | `"add"` | add: write colour; remove: erase; paint: recolour non-empty voxels |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `part` | any | — | part id or name (default: the active part) |

## `model.flood_fill`

Replaces the 6-connected region of voxels equal to the start voxel by `color` (empty regions too). Limited to min..max, by default the part's bounds grown by one voxel; `plane` keeps the fill in one layer.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `color` | any | **обязателен** | palette index, palette name, "empty" or "#rrggbb[aa]" (added to the palette if new) |
| `max` | array of integer | — | limit corner |
| `min` | array of integer | — | limit corner |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `part` | any | — | part id or name (default: the active part) |
| `plane` | "x" / "y" / "z" | — | 2D fill in the layer of start |
| `start` | array of integer | **обязателен** | seed voxel |

## `model.get_voxels`

Voxels of the box min..max (up to 2^20): list of non-empty [x, y, z, color] or dense values.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `format` | "list" / "dense" | `"list"` |  |
| `limit` | integer 1..100000 | `10000` |  |
| `max` | array of integer | **обязателен** | corner |
| `min` | array of integer | **обязателен** | corner |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `part` | any | — | part id or name; default or "*": all visible parts |

## `model.gradient`

Recolours voxels with a gradient through `colors`: along an axis, between two points or outwards from a centre. New in-between colours are added to the palette.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `axis` | "x" / "y" / "z" | `"y"` |  |
| `colors` | array of any | **обязателен** | from the start to the end |
| `dither` | number 0..1 | `0` | mixes neighbouring bands |
| `from` | array of number | — | start (radial: centre); default: the ends of the coloured box |
| `max` | array of integer | — | opposite corner, inclusive |
| `min` | array of integer | — | corner of the box to colour (default: the whole part) |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `only` | any | — | palette index, palette name, "empty" or "#rrggbb[aa]" (added to the palette if new) |
| `part` | any | — | part id or name (default: the active part) |
| `seed` | integer ≥ 0 | `0` |  |
| `selection` | boolean | `false` | only selected voxels |
| `shape` | "linear" / "radial" | `"linear"` |  |
| `steps` | integer 2..256 | `8` | different colours in the gradient, not fewer than `colors` |
| `to` | array of number | — |  |

## `model.hash`

Deterministic hash of the model (palette, parts, voxels). Equal commands on equal files give equal hashes.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `model` | integer ≥ 1 | — | model id (default: the active model) |

## `model.history`

Undo history: the newest `limit` steps with command, source, touched bricks and memory; `position` = number of applied steps. Old steps are evicted above the memory budget (512 MB).

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `limit` | integer ≥ 1 | `50` |  |
| `model` | integer ≥ 1 | — | model id (default: the active model) |

## `model.history.begin_group`

Opens a group: the editing commands until model.history.end_group become one undo step labelled `label` (the editor uses it for a brush stroke). model.recipe.record replays the commands of a group. Undo and redo are refused while a group is open.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `label` | string | `"group"` |  |
| `model` | integer ≥ 1 | — | model id (default: the active model) |

## `model.history.end_group`

Closes the open group into one undo step. `step` = false if the group changed nothing.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `model` | integer ≥ 1 | — | model id (default: the active model) |

## `model.icons`

Icons of every model file (.vfmodel.toml) of a folder, <out>/<name>.png (out default: <folder>/icons), each model at rest, fitted, by default in studio light without a background. Broken files are listed in `failed`, the others are still drawn.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `ao` | boolean | `true` |  |
| `background` | string | — | #rrggbb |
| `folder` | string | **обязателен** |  |
| `glow` | boolean | — |  |
| `ortho` | boolean | `false` |  |
| `out` | string | — |  |
| `pitch` | number | — |  |
| `samples` | integer 1..4 | — | smooth edges: samples per pixel side |
| `shading` | "solid" / "studio" / "sun" / "game" | — |  |
| `shadows` | boolean | — |  |
| `size` | integer 16..1024 | `128` |  |
| `sun` | array of number | — | [yaw, pitch] in degrees: where the sun stands (yaw 0: in front of the model); turns shading to sun, unless it is game |
| `transparent` | boolean | — |  |
| `view` | "front" / "back" / "right" / "left" / "top" / "bottom" / "three_quarter" / "three_quarter_back" | `"three_quarter"` |  |
| `yaw` | number | — |  |

## `model.image`

Turns a PNG or JPEG into voxels. flat: a slab (pixel art, signs); height: columns as high as the pixel is bright; layers: the picture is a column of equal frames, top layer first. Transparent pixels are empty. An ascii_slice along `axis` shows the picture upright.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `as` | "flat" / "height" / "layers" | `"flat"` |  |
| `at` | array of integer | — | min corner of the result (default [0, 0, 0]) |
| `axis` | "x" / "y" / "z" | — | direction the picture faces (default: z for flat, y for height and layers) |
| `color` | any | — | palette index, palette name, "empty" or "#rrggbb[aa]" (added to the palette if new) |
| `colors` | integer 0..1024 | `32` | at most this many colours are kept; 0: only colours already in the palette |
| `depth` | integer 1..1024 | — | flat: thickness (default 1); height: the highest column (default 16) |
| `layers` | integer 1..1024 | `1` |  |
| `mode` | "add" / "remove" / "paint" | `"add"` | add: write colour; remove: erase; paint: recolour non-empty voxels |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `part` | any | — | part id or name (default: the active part) |
| `path` | string | **обязателен** | .png or .jpg file |
| `width` | integer 0..2048 | `0` | scale the picture to this width in voxels; 0: one pixel is one voxel |

## `model.import`

Imports a foreign file as a new model. .vox (MagicaVoxel): every shape of the scene becomes a part, palette and materials kept; .vox is Z-up: engine (x, y, z) = vox (x, z, -y). .gltf, .glb, .obj: the triangles are turned into voxels with their colours and textures, a part per object; skeletons and animations are ignored.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `colors` | integer 1..1024 | `64` | meshes: at most this many colours |
| `fill` | "auto" / "solid" / "surface" | `"auto"` | meshes: solid inside or only the surface; auto: solid if the surface has no holes |
| `name` | string | — | model name (default: the file name) |
| `path` | string | **обязателен** | .vox, .gltf, .glb or .obj |
| `resolution` | integer 1..1024 | `64` | meshes: voxels along the longest side |
| `split` | boolean | `true` | meshes: a part per object of the file |
| `voxel_size` | number | — | meshes, instead of resolution: size of a voxel in units of the file (metres in glTF); keeps the model's place on the grid |

## `model.key.move`

Moves keys in time (all keys of the clip by default): frame = (frame - around) * scale + around + shift, rounded. Keys already on the new frames are replaced. copy: the old keys stay.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `around` | number | `0` |  |
| `clip` | any | — |  |
| `copy` | boolean | `false` |  |
| `keys` | array of object | — | [{bone, channel, frame}] or [{part, frame}] |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `scale` | number | `1` |  |
| `shift` | number | `0` |  |

## `model.key.remove`

Removes keys of a clip, all or none.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `clip` | any | — |  |
| `keys` | array of object | **обязателен** | [{bone, channel, frame}] or [{part, frame}] |
| `model` | integer ≥ 1 | — | model id (default: the active model) |

## `model.key.set`

Adds or changes keys of a clip, all or none. A key of a bone: {bone, channel: location|rotation|scale, frame, value: [x, y, z], interp: constant|linear|smooth|bezier (to the next key; default smooth), in, out: slopes per frame for bezier}; an existing key keeps what is not given. A key of a part: {part, frame, visible} (frame-by-frame animation out of parts).

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `clip` | any | — |  |
| `keys` | array of object | **обязателен** | [{bone, channel, frame, value, interp}] or [{part, frame, visible}] |
| `model` | integer ≥ 1 | — | model id (default: the active model) |

## `model.lathe`

Body of revolution: turns a profile of [radius, height] points around an axis (vase, column, wheel). The profile is filled to the axis; with `closed` it is an outline of its own (ring, wall with a hole).

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `at` | array of integer | — | voxel on the axis at height 0 (default [0, 0, 0]) |
| `axis` | "x" / "y" / "z" | `"y"` |  |
| `closed` | boolean | `false` |  |
| `color` | any | — | palette index, palette name, "empty" or "#rrggbb[aa]" (added to the palette if new) |
| `curve` | "line" / "smooth" | `"line"` | straight lines between the points or a smooth curve through them |
| `even` | boolean | `false` | axis at the low corner of `at` (even widths) instead of its centre (odd widths) |
| `mode` | "add" / "remove" / "paint" | `"add"` | add: write colour; remove: erase; paint: recolour non-empty voxels |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `part` | any | — | part id or name (default: the active part) |
| `profile` | array of array of number | **обязателен** | [radius, height] in voxels; height 0 is the bottom face of the voxel `at` |

## `model.line`

Draws a line from..to: radius 0 is a connected one-voxel line, radius > 0 a capsule.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `color` | any | — | palette index, palette name, "empty" or "#rrggbb[aa]" (added to the palette if new) |
| `from` | array of integer | **обязателен** | start voxel |
| `mode` | "add" / "remove" / "paint" | `"add"` | add: write colour; remove: erase; paint: recolour non-empty voxels |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `part` | any | — | part id or name (default: the active part) |
| `radius` | number ≥ 0 | `0` |  |
| `to` | array of integer | **обязателен** | end voxel |

## `model.list`

Open models with parts, voxel counts, path and dirty flag.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `model.modifier.add`

Adds a modifier to a part: mirror, array, radial, boolean, hollow, thicken, smooth, noise, twist, bend, taper, recolor. The source voxels stay as they are: editing commands change them, views, stats and export show the result.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `enabled` | boolean | — |  |
| `index` | integer ≥ 0 | — | place in the stack, 0 is applied first |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `params` | object | — | parameters of the type: see model.modifier.types |
| `part` | any | — | part id or name (default: the active part) |
| `type` | "mirror" / "array" / "radial" / "boolean" / "hollow" / "thicken" / "smooth" / "noise" / "twist" / "bend" / "taper" / "recolor" | **обязателен** |  |

## `model.modifier.apply`

Bakes modifiers into the source voxels and removes them: the whole stack, or everything up to and including `modifier`. Disabled modifiers stay in the stack.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `modifier` | integer ≥ 1 | — | modifier id |
| `part` | any | — | part id or name (default: the active part) |

## `model.modifier.list`

Modifier stack of a part in the order of application, with the size of the source and of the result. `error`: why a modifier is skipped now.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `part` | any | — | part id or name (default: the active part) |

## `model.modifier.remove`

Removes a modifier; the source voxels stay.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `modifier` | integer ≥ 1 | **обязателен** | modifier id |
| `part` | any | — | part id or name (default: the active part) |

## `model.modifier.set`

Changes a modifier: the given parameters, enabled, place in the stack.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `enabled` | boolean | — |  |
| `index` | integer ≥ 0 | — | place in the stack, 0 is applied first |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `modifier` | integer ≥ 1 | **обязателен** | modifier id |
| `params` | object | — | parameters of the type: see model.modifier.types |
| `part` | any | — | part id or name (default: the active part) |

## `model.modifier.types`

Types of modifiers with their parameters, defaults and limits.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `model.new`

Creates a voxel model with one empty part "body" and makes it active. Y is up, the model faces +Z; a voxel is a palette index (0 = empty).

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `name` | string | `"untitled"` |  |
| `palette` | "default" / "empty" | `"default"` | default: 32 named colours (red, skin, wood...) |
| `voxel_size` | number | `0.0625` | metres per voxel |

## `model.open`

Opens a .vfmodel.toml (and its .vfmodel.bin) as a new model and makes it active. Errors name the file, line and what to fix. The result has model.hash for checking a save/open round trip.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `path` | string | **обязателен** | ends with .vfmodel.toml |

## `model.paint`

Recolours non-empty voxels of the part (only those of colour `from`, if given) inside min..max (default: the whole part).

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `color` | any | **обязателен** | palette index, palette name, "empty" or "#rrggbb[aa]" (added to the palette if new) |
| `from` | any | — | palette index, palette name, "empty" or "#rrggbb[aa]" (added to the palette if new) |
| `max` | array of integer | — | corner |
| `min` | array of integer | — | corner |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `part` | any | — | part id or name (default: the active part) |

## `model.palette.get`

Palette entries (index, colour, name, material) from `offset`.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `limit` | integer ≥ 1 | `256` |  |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `offset` | integer ≥ 1 | `1` |  |

## `model.palette.set`

Changes palette entries or appends new ones (no index, or index = size + 1). All entries are validated before any is applied.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `entries` | array of object | **обязателен** |  |
| `model` | integer ≥ 1 | — | model id (default: the active model) |

## `model.part.add`

Adds an empty part (like a Blender object) and by default makes it the active part.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `active` | boolean | `true` |  |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `name` | string | **обязателен** |  |
| `offset` | array of integer | — | translation in voxels |
| `parent` | any | — |  |

## `model.part.duplicate`

Copies a part (default: the active part) with its voxels into a new part, moved by `offset`; the copy becomes active. Name defaults to the next free "<name>.001".

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `name` | string | — |  |
| `offset` | array of integer | — | move the copy by [x, y, z] voxels |
| `part` | any | — |  |

## `model.part.join`

Merges `parts` into `into` (default: the active part) keeping every voxel where it is in the model, then removes them (Blender Ctrl+J); voxels of later parts win where they overlap.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `into` | any | — |  |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `parts` | array of any | **обязателен** |  |

## `model.part.list`

Parts with flags, offsets, voxel counts and bounds.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `model` | integer ≥ 1 | — | model id (default: the active model) |

## `model.part.remove`

Removes a part with its voxels; its children move to its parent. The last part cannot be removed.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `part` | any | **обязателен** |  |

## `model.part.separate`

Moves the selected voxels out of their part into a new part at the same place (Blender P); the new part becomes active and keeps the selection.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `name` | string | — |  |

## `model.part.set`

Changes a part: name, parent (0 = root), offset, visible, locked (locked parts refuse edits), active, bone (it follows this bone; 0: its parent's), pivot (the point it turns and scales about, part coordinates; null: none), option ("hair/braids": in the world only entities whose core:variant names it show the part; "": all do).

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `active` | boolean | — |  |
| `bone` | any | — |  |
| `locked` | boolean | — |  |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `name` | string | — |  |
| `offset` | array of integer | — | translation in voxels |
| `option` | string | — |  |
| `parent` | any | — |  |
| `part` | any | **обязателен** |  |
| `pivot` | any | — |  |
| `visible` | boolean | — |  |

## `model.part.transform`

Bakes a transform into a part's voxels: mirror, then scale, then rotate by `degrees` around `axis` (right-hand rule). Quarter turns and mirrors at scale 1 are exact; other angles and scales resample with the nearest voxel (`exact` in the result). center: auto (the part's pivot, else the joint of its bone, else the centre of its bounds), bounds, cursor (view.cursor) or a point.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `axis` | "x" / "y" / "z" | `"y"` |  |
| `center` | any | `"auto"` |  |
| `degrees` | number | `0` |  |
| `mirror` | "x" / "y" / "z" | — |  |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `part` | any | — | part id or name (default: the active part) |
| `scale` | any | — | factor or [sx, sy, sz], 1/64..64 |

## `model.paste`

Pastes the clipboard into a part at `at` (default: where it was copied from), maps colours to the palette and selects the pasted voxels.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `at` | array of integer | — | position of the clipboard's min corner, part-local |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `part` | any | — | part id or name (default: the active part) |

## `model.pose.get`

The pose the viewport shows: bones out of rest, and where every joint is.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `model` | integer ≥ 1 | — | model id (default: the active model) |

## `model.pose.mirror`

Reflects the shown pose left to right: each bone of `bones` (default: all, a flipped pose) takes the mirrored pose of its counterpart by name (left/right, or L/R as in arm.L, R_leg); a bone without one mirrors itself. Key it with model.key.set.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `bones` | array of any | — |  |
| `model` | integer ≥ 1 | — | model id (default: the active model) |

## `model.pose.reset`

Puts bones (all by default) back to rest.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `bones` | array of any | — |  |
| `model` | integer ≥ 1 | — | model id (default: the active model) |

## `model.pose.set`

Poses bones and turns Pose view on: location (voxels), rotation (degrees, about X, then Y, then Z of the parent), scale; channels not given stay. A pose is not saved with the model: write it into a clip with model.key.set.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `bones` | array of object | **обязателен** |  |
| `model` | integer ≥ 1 | — | model id (default: the active model) |

## `model.primitive`

Draws a shape inscribed in the box min..max: box, ellipsoid, cylinder, cone, pyramid, torus (axis for cylinder/cone/pyramid/torus; flip puts the apex at the low end; hollow = shell thickness).

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `axis` | "x" / "y" / "z" | `"y"` |  |
| `color` | any | — | palette index, palette name, "empty" or "#rrggbb[aa]" (added to the palette if new) |
| `flip` | boolean | `false` |  |
| `hollow` | integer ≥ 0 | `0` |  |
| `max` | array of integer | **обязателен** | opposite corner (inclusive) |
| `min` | array of integer | **обязателен** | corner |
| `mode` | "add" / "remove" / "paint" | `"add"` | add: write colour; remove: erase; paint: recolour non-empty voxels |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `part` | any | — | part id or name (default: the active part) |
| `shape` | "box" / "ellipsoid" / "cylinder" / "cone" / "pyramid" / "torus" | **обязателен** |  |

## `model.projection`

Silhouette of the model from a side as text: the nearest voxel's colour per pixel and its depth.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `max` | array of integer | — | crop corner |
| `min` | array of integer | — | crop corner (default: model bounds) |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `part` | any | — | part id or name; default or "*": all visible parts |
| `view` | "front" / "back" / "left" / "right" / "top" / "bottom" | `"front"` |  |

## `model.recipe.record`

Turns a model's undo history into a recipe (TOML, plain values): model.recipe.run of it gives the same model.hash. Works for models made by model.new or model.recipe.run; selection operations cannot be recorded yet.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `description` | string | — |  |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `path` | string | — | also write the recipe here (.toml) |

## `model.recipe.run`

Builds a new model from a recipe: TOML with [model] (name, voxel_size, palette), [params] and [[step]] cmd/args/repeat. In args "$p" is a parameter, "=expr" a number computed from parameters (+ - * / // % min max abs floor ceil round sqrt), "{expr}" inside strings is replaced ("leg_{i}"); repeat = n runs a step n times with i = 0..n-1. Every step is one undo step. On an error nothing stays open and the error names the line.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `file` | string | — | recipe .toml (relative to the engine's working directory) |
| `name` | string | — | model name (default: [model] name) |
| `params` | object | — | overrides of [params] |
| `text` | string | — | the recipe itself instead of a file |

## `model.recover`

Opens a copy of a model (for example an editor autosave after a crash) as a new unsaved model that refers to the original path, so model.save writes over the original. 'path' empty or absent: the model had never been saved.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `file` | string | **обязателен** | the copy, ends with .vfmodel.toml |
| `path` | string | — | original .vfmodel.toml path; empty for a never-saved model |

## `model.redo`

Redoes `steps` undone changes (a new edit drops them).

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `steps` | integer ≥ 1 | `1` |  |

## `model.reference.add`

Hangs a picture (PNG, JPEG) in the viewport to model after. It is not part of the model: export leaves it out. The file is read from `path` every time the model is opened.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `axis` | "x" / "y" / "z" | `"z"` | normal of its plane |
| `center` | array of number | — |  |
| `flip` | boolean | — |  |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `name` | string | — |  |
| `opacity` | number 0..1 | `0.5` |  |
| `path` | string | **обязателен** |  |
| `visible` | boolean | — |  |
| `width` | number | `32` | voxels |

## `model.reference.list`

Reference pictures of the model.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `model` | integer ≥ 1 | — | model id (default: the active model) |

## `model.reference.remove`

Removes a reference picture (the file stays).

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `reference` | any | **обязателен** |  |

## `model.reference.set`

Moves or changes a reference picture.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `axis` | "x" / "y" / "z" | `"z"` | normal of its plane |
| `center` | array of number | — |  |
| `flip` | boolean | — |  |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `name` | string | — |  |
| `opacity` | number 0..1 | `0.5` |  |
| `path` | string | — |  |
| `reference` | any | **обязателен** |  |
| `visible` | boolean | — |  |
| `width` | number | `32` | voxels |

## `model.save`

Saves a model as <name>.vfmodel.toml (meta, palette, parts: readable text) plus <name>.vfmodel.bin (voxels, zstd) next to it. Without 'path' saves where it was opened or last saved. Equal models give byte-identical files. Paths are relative to the engine's working directory or absolute. incremental: true saves the next free version instead (robot_001, robot_002, ...).

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `incremental` | boolean | `false` | save as the next free version next to the path; the model then refers to it |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `path` | string | — | ends with .vfmodel.toml |

## `model.sculpt`

Sculpts the surface with a soft brush along a stroke. draw: raise along the surface normal; clay: add a flat layer and fill dents; smooth: round off; flatten: level to the mean height; inflate: grow in all directions; grab: pull the voxels at the first point to the last one; pinch: draw towards the brush axis; crease: cut a sharp groove. Points are voxels of the surface.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `brush` | "draw" / "clay" / "smooth" / "flatten" / "inflate" / "grab" / "pinch" / "crease" | `"draw"` |  |
| `color` | any | — | palette index, palette name, "empty" or "#rrggbb[aa]" (added to the palette if new) |
| `first_dab` | integer ≥ 0 | `0` | number of the first dab when a stroke is sent in several commands: weak dabs then add up smoothly |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `normal` | array of number | — | direction of the brush (default: estimated from the surface under each dab) |
| `part` | any | — | part id or name (default: the active part) |
| `points` | array of array of integer | **обязателен** | stroke points [x, y, z]; long gaps are filled with dabs every half radius |
| `radius` | number 1..48 | `6` |  |
| `strength` | number -8..8 | `1` | voxels per dab in the centre, negative reverses the brush; smooth: number of passes; grab: not used |

## `model.select`

Selects non-empty voxels of a part (default: the active part): by box (min..max), color (optionally within min..max), wand (connected from start; same_color=false: any colour), face (the flat region of exposed faces at start facing `normal`, like a click on a surface), rect / lasso (voxels whose centre is inside a rectangle or polygon in view pixels with the current camera, at any depth), all, invert, grow, shrink (one voxel layer), none. mode: replace, add, subtract, intersect. The selection is not saved and not undone.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `by` | "box" / "color" / "wand" / "face" / "rect" / "lasso" / "all" / "invert" / "grow" / "shrink" / "none" | **обязателен** |  |
| `color` | any | — | palette index, palette name, "empty" or "#rrggbb[aa]" (added to the palette if new) |
| `lasso` | array of array of number | — | polygon [[x, y], ...], view pixels |
| `max` | array of integer | — | corner |
| `min` | array of integer | — | corner |
| `mode` | "replace" / "add" / "subtract" / "intersect" | `"replace"` |  |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `normal` | array of integer | — | face: direction the face looks, e.g. [0, 1, 0] |
| `part` | any | — | part id or name (default: the active part) |
| `rect` | array of number | — | [x0, y0, x1, y1], view pixels |
| `same_color` | boolean | — | wand: default true; face: default false |
| `start` | array of integer | — | wand or face seed voxel |

## `model.selection`

The current selection (made by a person in the editor or by model.select): part, voxel count, bounds, colours.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `model` | integer ≥ 1 | — | model id (default: the active model) |

## `model.selection.delete`

Erases the selected voxels.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `model` | integer ≥ 1 | — | model id (default: the active model) |

## `model.selection.paint`

Recolours the selected voxels.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `color` | any | **обязателен** | palette index, palette name, "empty" or "#rrggbb[aa]" (added to the palette if new) |
| `model` | integer ≥ 1 | — | model id (default: the active model) |

## `model.set_voxels`

Sets single voxels: [x, y, z, color] or [x, y, z] with the top-level colour (colour 0 / "empty" erases). Batch: up to 1 000 000 per call.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `color` | any | — | palette index, palette name, "empty" or "#rrggbb[aa]" (added to the palette if new) |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `part` | any | — | part id or name (default: the active part) |
| `voxels` | array of array of any | **обязателен** |  |

## `model.stats`

Size and content: voxel count, bounds, colours used with counts, bricks, memory, 6-connected components (null if the bounds exceed 2^24 voxels).

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `part` | any | — | part id or name; default or "*": all visible parts |

## `model.transform_selection`

Moves the selected voxels: mirror along an axis, rotate by quarter turns (right-hand rule) around the selection centre, then move by an offset; copy=true keeps the originals. The selection follows.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `copy` | boolean | `false` |  |
| `mirror` | "x" / "y" / "z" | — |  |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `move` | array of integer | — | offset in voxels |
| `rotate` | "x" / "y" / "z" | — |  |
| `turns` | integer -3..3 | `1` |  |

## `model.tube`

A round tube through points: pipes, ropes, horns, branches. Each point may have its own radius.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `closed` | boolean | `false` | join the last point to the first |
| `color` | any | — | palette index, palette name, "empty" or "#rrggbb[aa]" (added to the palette if new) |
| `curve` | "line" / "smooth" | `"line"` | straight lines between the points or a smooth curve through them |
| `mode` | "add" / "remove" / "paint" | `"add"` | add: write colour; remove: erase; paint: recolour non-empty voxels |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `part` | any | — | part id or name (default: the active part) |
| `points` | array of array of number | **обязателен** | [x, y, z] or [x, y, z, radius]; whole numbers are voxel centres |
| `radius` | number 0..256 | `1` | of points without their own radius; 0: a thin line |

## `model.undo`

Undoes the last `steps` changes of the model (each editing command is one step).

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `steps` | integer ≥ 1 | `1` |  |

## `nav.path`

The way over the blocks for a body: points in the middles of cells, how it gets there if not by walking (jump, drop, climb). found: path, nearest (the goal cannot be reached: to the closest place) or none. At most 256 points are listed, 'points' counts all.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `climb` | boolean | `true` |  |
| `drop` | number | `3` |  |
| `from` | array of number | **обязателен** |  |
| `height` | number | `1.8` |  |
| `jump` | number 0..1.25 | `1.1` |  |
| `near` | number | `0.5` |  |
| `step` | number | `0.6` |  |
| `to` | array of number | **обязателен** |  |
| `width` | number | `0.6` |  |

## `nav.status`

Entities with core:walk: how many are idle, searching, walking, arrived or without a way; searches that wait or run, and how many cells all searches looked at. entity: the state and the rest of its path.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `entity` | integer ≥ 1 | — |  |

## `particles.burst`

Throws particles once, as the event core:burst does: at pos, or from the entity 'at' (pos counts from it), towards dir. state: the block whose pieces fly (particles with 'block'). They move with the ticks.

Вид: control · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `amount` | number 0..10 | `1` |  |
| `at` | integer ≥ 0 | — |  |
| `dir` | array of number | — |  |
| `particles` | string | **обязателен** |  |
| `pos` | array of number | — |  |
| `state` | string | — |  |

## `particles.list`

Particles of the content packs (<pack>/particles/*.toml): how many at once, how long they live, how they fly.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `particles.status`

How many particles are alive, how many entities throw them (core:particles), how many did not fit, and the last bursts, the newest last (512 are kept; works headless, too). since: only after this number; count counts all found.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `limit` | integer 1..512 | `20` |  |
| `particles` | string | — |  |
| `since` | integer ≥ 0 | — |  |

## `physics.raycast`

The first thing along a ray: a block by its real shape (over a slab, through an open door) or an entity with a core:body. From the eye of an entity along its core:look, or from pos along dir. Returns hit (none, block, entity), distance, the face it came through, point.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `blocks` | boolean | `true` |  |
| `dir` | array of number | — |  |
| `entities` | boolean | `true` |  |
| `entity` | integer ≥ 0 | — | who looks; it does not see itself |
| `max` | number 0..256 | `5` | metres |
| `pos` | array of number | — |  |

## `physics.shape`

What a voxel state is to a core:body (solid) and to a ray (outline): boxes [[min], [max]] in blocks. A fence is 1.5 high to a body.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `state` | string | **обязателен** | nature:oak_slab[half=top] |

## `plan.get`

Everything about some cards: tasks, notes, arrows, place.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `cards` | array of string | **обязателен** |  |

## `plan.info`

The plan in short: how many cards have each status, groups, and a line per card (tasks: done/all, waits_for: cards before it that are not done). plan.get tells more about some of them.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `group` | string | — |  |
| `status` | "idea" / "planned" / "ready" / "doing" / "done" | — |  |

## `plan.layout`

Places all cards anew: what comes first is lower, groups are blocks. Moves what people have arranged by hand: ask first.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `plan.new`

Starts a project plan: a map of cards with a status, tasks and arrows to what they open. One text file in the repository of the project; every edit is written to it at once.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `path` | string | **обязателен** | <name>.vfplan.toml |
| `title` | string | — |  |

## `plan.next`

What can be worked on now: cards with nothing unfinished before them; those in progress first, then ready, then planned.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `plan.open`

Opens a project plan (*.vfplan.toml).

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `path` | string | **обязателен** |  |

## `plan.redo`

Repeats what plan.undo took back.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `plan.remove`

Removes cards with their arrows, and groups (their cards stay).

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `cards` | array of string | — |  |
| `groups` | array of string | — |  |

## `plan.set`

Adds and changes cards and groups, all as one undo step; an error changes nothing. A card with an unknown or no id is new (needs a title) and gets a free place. Only given fields change. after: ids of the cards that come first (add_after, remove_after change the list). tasks replaces the list and keeps the ticks; add_tasks, remove_tasks, done, undone name tasks by exact text or number from 1. Set status yourself: ticking tasks does not change it.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `cards` | array of object | — |  |
| `groups` | array of object | — |  |
| `title` | string | — |  |

## `plan.show`

Shows the Plan page of the editor window, or with show = false the viewport again. card: selects it and brings it to the middle.

Вид: control · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `card` | string | — |  |
| `show` | boolean | `true` |  |

## `plan.undo`

Undoes the last change of the plan.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `profiler.frame_stats`

Rendering statistics: frames drawn, frame interval (mean, p99, fps; window only), CPU time to update meshes and record the last frame, its GPU time, draw calls and quads drawn, and the model's meshes (bricks, quads, bricks meshed last frame, pending, mesh time, GPU arena use); world: the same for the chunks of the voxel world.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `profiler.tick_stats`

Wall-clock tick durations since the last reset (the last 4096 ticks at most): mean, p50, p99 and max in ms. reset=true starts a new window after reading. Profiling only: logic never sees wall time.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `reset` | boolean | `false` |  |

## `replay.status`

How far --replay is: ticks run and the end of the journal, commands played, skipped (editors, files) and failed; a failure means that the replay went another way than the run. sim.step moves it on; at the end the simulation pauses.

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

## `resource.reload`

Reads resources/*.toml and the tables of the game (content.list) again: tune numbers of the game while it runs. All or nothing; fields that the files do not name keep their values.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `resource.save`

Keeps a resource of the game for this player on this computer, for settings: a game in a window reads it at the next start, over the values of the content. Headless nothing is written.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `name` | string | **обязателен** | mygame:settings |

## `resource.set`

Changes fields of a game resource (partial update, validated against its schema). Journaled.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed, dev_only, cheat

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `name` | string | **обязателен** |  |
| `value` | object | **обязателен** | fields to change |

## `saves.delete`

Deletes a world and its backup for good: ask the player first. Not the one that is played.

Вид: control · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `id` | string | **обязателен** | see saves.list |

## `saves.list`

The worlds of the player, the last played first: folders with a save, a title, a date, the minutes of play and a picture. kind: only those (kept for the resource core:saves, which screens show; "": all). In a window they lie in the player's folder, headless in <log dir>/saves.

Вид: control · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `kind` | string | — |  |

## `saves.load`

Opens a world of the list like world.load with allow_missing, and keeps it as it was as its backup. After an error (also in core:saves) the running world stays.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `id` | string | **обязателен** | see saves.list |

## `saves.new`

Makes the running world a new one of the list and saves it in the background. From then on world.save without a path and world.autosave go there and keep date, minutes and picture. kind and note belong to the game: which mode it is, what to show under the title.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `kind` | string | — |  |
| `note` | string | — |  |
| `title` | string | **обязателен** |  |

## `saves.rename`

Another title; the id stays.

Вид: control · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `id` | string | **обязателен** |  |
| `title` | string | **обязателен** |  |

## `saves.restore`

Brings back the world as it was when it was opened last; what it is now becomes the backup, so doing it twice changes nothing. Not the one that is played.

Вид: control · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `id` | string | **обязателен** | see saves.list |

## `shape.list`

Shape templates of block families: stairs, fence, door, ... with their states, parameters (in 1/16 of a block) and tags. With `shape`: one of them, also its neighbour rules and material slots.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `shape` | string | — |  |

## `shape.load`

Adds a shape template from a .vfshape.toml file, or replaces the one of the same name; open families that use it are rebuilt.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `path` | string | **обязателен** |  |

## `shape.preview`

Opens one state of a shape as a new model: a part per element, the palette named by material slots. To draw a template by hand, change it, save it as a model and name the file in `model` of a .vfshape.toml.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `params` | object | — | shape parameters in voxels, 1/16 of a block; null: the default |
| `shape` | string | **обязателен** |  |
| `state` | string | — | facing=east,half=top; the rest at defaults |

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

## `stages.check`

Mistakes: a thing that can be got too early, only later or never, a quest that gives too early or cannot be done. Holes: no goal, enemies, quests or things on a stage, things not in the game yet.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `stages.get`

Everything about one stage: all things that can first be got on it, its quests, what is wrong.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `stage` | string | **обязателен** |  |

## `stages.info`

The stages in order: goal, what each begins with (start), what should be got on it (things), new enemies, how many things can really be got first there and how many quests. never: things nobody can get.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `stages.open`

Opens the stages of the game (*.vfstages.toml): wood, stone, copper... with the encyclopedia and the board of quests they are computed from.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `path` | string | **обязателен** |  |

## `stages.redo`

Repeats what stages.undo took back.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `stages.remove`

Removes a stage; what was on it moves to the others.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `stage` | string | **обязателен** |  |

## `stages.set`

Adds and changes stages, one undo step; an error changes nothing. start: things a stage begins with, made on the one before it: all that needs them comes no earlier. things: should be got here for the first time, checked. before: the stage to stand before, "" the last.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `stages` | array of object | **обязателен** |  |

## `stages.show`

Shows the page of the stages in the editor window, or with show = false the viewport again.

Вид: control · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `show` | boolean | `true` |  |
| `stage` | string | — |  |

## `stages.undo`

Undoes the last change of the stages.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `stages.why`

Why a thing belongs to its stage: the row that gives it, what that needs, and the same of those.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `thing` | string | **обязателен** |  |

## `systems.list`

Registered systems in execution order: phase, order, period, owner, component terms and declared resources.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `ui.click`

Clicks in the middle of an element of a screen, as with the mouse, and runs what it asks for. An error if it is not visible or something lies over it.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `button` | "left" / "right" / "middle" | — |  |
| `id` | string | **обязателен** | see ui.read |
| `shift` | boolean | — |  |

## `ui.hover`

Puts the mouse over an element of a screen: hints appear.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `id` | string | **обязателен** | see ui.read |

## `ui.read`

The screens of the game as text: what is visible now, each element with an id or a text, its place in pixels. Works without a window.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `id` | string | — | only this element |

## `ui.reload`

Reads <pack>/ui again: change how the screens look while the game runs.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `ui.type`

Writes into a text field of a screen, instead of what stands there; enter: then presses Enter.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `enter` | boolean | — |  |
| `id` | string | **обязателен** | see ui.read: field = true |
| `text` | string | **обязателен** |  |

## `view.ascii_slice`

One layer of the world as text, a character per voxel: '.' air, ' ' not loaded, the legend explains the rest. Axis y (default) is the top view, z the front view, x the right view. Another channel shows its values. Default region: all loaded chunks.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `axis` | "x" / "y" / "z" | `"y"` |  |
| `box` | array of array of integer | — | [[min x, y, z], [max x, y, z]], max exclusive |
| `channel` | string | `"core:blocks"` | voxel channel, see world.stats |
| `layer` | integer | **обязателен** | coordinate of the slice along the axis |

## `view.camera`

Reads or moves the viewport camera (orbit camera, Blender-style; units are model voxels, Y up, the model faces +Z). view: front|back|right|left|top|bottom|three_quarter|three_quarter_back sets the direction; frame=true fits the active model; target, yaw and pitch (degrees; yaw 0 looks at the front, pitch > 0 from above), distance and ortho set the rest. Returns the camera. The viewport fits each model once when it is first shown.

Вид: control · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `distance` | number ≥ 0.5 | — |  |
| `frame` | boolean | — |  |
| `ortho` | boolean | — |  |
| `pitch` | number -90..90 | — |  |
| `target` | array of number | — |  |
| `view` | "front" / "back" / "right" / "left" / "top" / "bottom" / "three_quarter" / "three_quarter_back" | — |  |
| `yaw` | number | — |  |

## `view.clip`

Section view: shows only voxels inside a box (min, max: model voxels, inclusive) or one layer (axis x|y|z, default y, and layer), so the inside of a model can be seen and picked; off=true shows everything. Only the view changes, never the model. Without params returns the current clip.

Вид: control · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `axis` | "x" / "y" / "z" | — |  |
| `layer` | integer | — |  |
| `max` | array of integer | — |  |
| `min` | array of integer | — |  |
| `off` | boolean | — |  |

## `view.cursor`

Reads or moves the 3D cursor: where new bones appear, a centre for model.part.transform. position (model voxels) or to: origin, part (centre of the active part), selection.

Вид: control · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `position` | array of number | — |  |
| `to` | "origin" / "part" / "selection" | — |  |

## `view.options`

Shading and overlays of the viewport. shading: solid (flat palette colours, for editing), studio (materials under a soft key light that follows the camera) or sun (materials under a sun fixed at sun [yaw, pitch]); shadows and glow of emissive voxels belong to these two; game: the sky, sun and colours of the voxel world, and the stand shows its blocks with the textures family.bake would write. Overlays: grid (floor grid and axes, X red, Z blue), ao (voxel ambient occlusion), xray (the model see-through, selections visible behind it), selection (tint the selected voxels) and local (Local view: show only these parts; [] shows all; the model itself does not change). Without params returns the current values.

Вид: control · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `ao` | boolean | — |  |
| `glow` | boolean | — |  |
| `grid` | boolean | — |  |
| `local` | array of any | — |  |
| `selection` | boolean | — |  |
| `shading` | "solid" / "studio" / "sun" / "game" | — |  |
| `shadows` | boolean | — |  |
| `sun` | array of number | — | [yaw, pitch] in degrees: where the sun stands (yaw 0: in front of the model); turns shading to sun, unless it is game |
| `xray` | boolean | — |  |

## `view.pick`

The voxel under a pixel of the viewport (x, y from the top-left; the viewport is the window, or 1280x720 headless, or width x height) or along a ray (origin, direction in model voxels): voxel, the face normal it was hit through, place (the empty cell in front of that face, where a new voxel would go), part and colour (of the world after view.world show: its state). Hidden parts and voxels outside view.clip are skipped.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `direction` | array of number | — |  |
| `height` | integer ≥ 1 | — |  |
| `origin` | array of number | — |  |
| `width` | integer ≥ 1 | — |  |
| `x` | number | — |  |
| `y` | number | — |  |

## `view.render`

Renders a model to a file with materials and light (shading default studio), fitted to the picture. .png: one picture; `views` directions around the model and `frames` moments of `clip` make a sprite sheet (a row per direction, a column per frame, one scale). .gif: plays `clip` (at its speed, or `frames` in total) and/or turns the model (turntable; the default without a clip). `yaw` and `pitch` (degrees) replace those of `view`. The viewport does not change; view.screenshot shows the viewport itself.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `ao` | boolean | `true` |  |
| `background` | string | — | #rrggbb |
| `clip` | any | — |  |
| `fps` | number 1..50 | — |  |
| `frame` | number ≥ 0 | — |  |
| `frames` | integer 1..1024 | — |  |
| `glow` | boolean | — |  |
| `height` | integer 16..4096 | — | default: width |
| `model` | integer ≥ 1 | — | model id (default: the active model) |
| `ortho` | boolean | `false` |  |
| `path` | string | **обязателен** |  |
| `pitch` | number | — |  |
| `samples` | integer 1..4 | — | smooth edges: samples per pixel side |
| `shading` | "solid" / "studio" / "sun" / "game" | — |  |
| `shadows` | boolean | — |  |
| `sun` | array of number | — | [yaw, pitch] in degrees: where the sun stands (yaw 0: in front of the model); turns shading to sun, unless it is game |
| `transparent` | boolean | — |  |
| `turntable` | boolean | — |  |
| `view` | "front" / "back" / "right" / "left" / "top" / "bottom" / "three_quarter" / "three_quarter_back" | `"three_quarter"` |  |
| `views` | integer 1..64 | `1` |  |
| `width` | integer 16..4096 | `512` |  |
| `yaw` | number | — |  |

## `view.screenshot`

Renders the active model (or the world after view.world show) offscreen (works headless) to a PNG file: view=current (the viewport camera; default), a named view fitted to the model (front, back, right, left, top, bottom, three_quarter, three_quarter_back) or turntable4 (front, right, back, left from 30 degrees above, tiled 2x2). width/height per view (default 512); grid overrides the overlay. The viewport camera is not moved. window=true instead captures the editor window as it looks (viewport and interface panels; windowed engine only).

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `grid` | boolean | — |  |
| `height` | integer 16..4096 | `512` |  |
| `path` | string | **обязателен** |  |
| `ui` | boolean | `false` | with the screens of the game |
| `view` | "current" / "turntable4" / "front" / "back" / "right" / "left" / "top" / "bottom" / "three_quarter" / "three_quarter_back" | — |  |
| `width` | integer 16..4096 | `512` |  |
| `window` | boolean | `false` |  |

## `view.settings`

The picture as this computer can draw it: vsync, fullscreen, max_fps (0: no limit), scale (the world is drawn smaller and stretched, the interface stays sharp; the window only), plants (metres at which grass and flowers are gone, 0: never), leaves (metres from which leaves are drawn without holes, which is faster; 0: all of them), far (metres of simplified land beyond the loaded chunks, 0: none), ao (soft shadows in corners), shadows (of the sun while the clock runs: 0 none, 2 up to 72 m, 3 up to 200 m), ui_scale (of the game's screens), safe (no shadows, no holes in leaves and no far land whatever the others say: turned on by itself after the graphics card failed). Only the view changes. Without params returns the current values.

Вид: control · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `ao` | boolean | — |  |
| `far` | number 0..8000 | — |  |
| `fullscreen` | boolean | — |  |
| `leaves` | number 0..4096 | — |  |
| `max_fps` | integer 0..1000 | — |  |
| `plants` | number 0..4096 | — |  |
| `safe` | boolean | — |  |
| `scale` | number 0.25..1 | — |  |
| `shadows` | 0 / 2 / 3 | — |  |
| `ui_scale` | number 0.5..2 | — |  |
| `vsync` | boolean | — |  |

## `view.timeline`

What the viewport shows of the animation: clip (id or name; 0: none) at frame (fractions between frames), play (runs in real time), pose (false: the parts at rest), onion [before, after, step]: ghosts of nearby frames. Giving a clip or a frame turns pose on. view.screenshot and view.pick see the same. Without params returns the current state.

Вид: control · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `clip` | any | — |  |
| `frame` | number ≥ 0 | — |  |
| `onion` | array of integer | — |  |
| `play` | boolean | — |  |
| `pose` | boolean | — |  |

## `view.world`

Shows the voxel world in the viewport instead of the active model (the window without --editor starts so). show; cut: a height, voxels at it and above are hidden and the cut stone gets a dark lid (false: off); fly: free flight (Tab in the window: WASD, Q, E, right button to look). The world has a camera of its own: view.camera moves the one that is shown, frame=true fits it to the first source of interest or to the loaded chunks. view.screenshot and view.pick follow. Only the view changes. follow: the camera hangs behind the eye of an entity with core:look, distance metres away or nearer if a block is in the way. Without params returns the current state.

Вид: control · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `bob` | number 0..1 | `0` | how much the first person sways while walking |
| `cut` | any | — |  |
| `distance` | number 0..64 | `4` | under 0.7: first person, core:view_model instead of the own model |
| `fly` | boolean | — |  |
| `follow` | any | — | entity, or false |
| `fov` | number 20..120 | `60` | degrees, vertical; of the following camera |
| `show` | boolean | — |  |

## `wiki.check`

What is wrong or not finished: links to nothing, entries without a text, empty fields of planned entries, cards the plan does not have, content files with mistakes.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `limit` | integer 1..5000 | `100` |  |
| `section` | string | — |  |

## `wiki.find`

Entries in short (entry: "section/id", title, status, group, part_of) by section, group, status and text in the title, id or description. found: how many there are in all.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `group` | string | — |  |
| `limit` | integer 1..1000 | `50` |  |
| `offset` | integer ≥ 0 | `0` |  |
| `section` | string | — |  |
| `status` | "idea" / "planned" / "in_game" | — |  |
| `text` | string | — |  |

## `wiki.get`

Everything about some entries: text, fields, links in both directions, cards of the plan. content: the file and line of the game it comes from.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `entries` | array of string | **обязателен** | section/id |

## `wiki.info`

The encyclopedia in short: sections with their fields and how many entries are an idea, planned or in the game. Start here, then wiki.find and wiki.get.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `wiki.new`

Starts an encyclopedia of the project: sections (monsters, items, mechanics: whatever the game has) with entries. One text file in the repository of the project; every edit is written to it at once. plan: the *.vfplan.toml whose cards entries may name, relative to the file.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `path` | string | **обязателен** | <name>.vfwiki.toml |
| `plan` | string | — |  |
| `title` | string | — |  |

## `wiki.open`

Opens an encyclopedia (*.vfwiki.toml).

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `path` | string | **обязателен** |  |

## `wiki.redo`

Repeats what wiki.undo took back.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `wiki.remove`

Removes entries with the links to them, and sections with their entries. Of an entry from the game's content only what was written about it goes.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `entries` | array of string | — |  |
| `sections` | array of string | — |  |

## `wiki.set`

Adds and changes entries and sections, all as one undo step; an error changes nothing. entry: "section/id"; an unknown one is new and needs a title; only "section" gives it a free id. Only given fields change; fields: {field: text, number, list or null}, a link holds ids of the section it goes to. rename: another id, links follow. An entry of the game's content gets its values and status from there, here only what the content does not say is added. sections: fields replaces the list; source: content files whose tables are entries (one '*' in the name), more: files that add values to them by id, key of a field: where it is in the content ("surface.state"). Many entries are easier to look through in groups of the section (match: ids with one '*'; group of an entry goes before it). parts of an entry: ids (one '*') shown inside it, as the leaves and the log of an oak.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `entries` | array of object | — |  |
| `plan` | string | — |  |
| `sections` | array of object | — |  |
| `title` | string | — |  |

## `wiki.show`

Shows the Encyclopedia page of the editor window, or with show = false the viewport again. entry: "section/id" or a section to go to, with edit as a form. text: what to search for.

Вид: control · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `edit` | boolean | `false` |  |
| `entry` | string | — |  |
| `show` | boolean | `true` |  |
| `text` | string | — |  |

## `wiki.undo`

Undoes the last change of the encyclopedia.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `world.autosave`

Saves the world by itself, in the background: every `seconds` of the world (the time of a pause does not count; 0: off) and with on_exit when the engine closes. Goes to the folder the world was saved to or loaded from last; a world without one is not saved. Off at the start. Without params returns the current state.

Вид: control · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `on_exit` | boolean | — |  |
| `seconds` | integer 0..86400 | — | 0: off, otherwise at least 5 |

## `world.biome`

The biome at 'pos' (y does not matter) and the height of the ground there; with 'find': of the nearest place with that biome. Nothing has to be loaded.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `find` | string | — |  |
| `pos` | array of integer | **обязателен** |  |

## `world.blueprint.info`

One blueprint: size, how many blocks of each type it takes, markers and joints.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `name` | string | **обязателен** | "pack:tower" of <pack>/blueprints/*.toml, or "own:house", see world.blueprint.list |

## `world.blueprint.list`

Blueprints of the content packs and those saved or opened here.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `world.blueprint.open`

Reads a blueprint file as 'own:<name>'; without 'name' it is called like the file.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed, dev_only, cheat

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `name` | string | — | a-z, 0-9 and _ |
| `path` | string | **обязателен** |  |

## `world.blueprint.place`

Builds a blueprint in the world. pos: its corner with the lowest x and z, on the height of its ground layer; turns: quarters clockwise seen from above, doors and stairs turn too. Then the neighbours connect. Returns the markers in world coordinates.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed, dev_only, cheat

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `name` | string | **обязателен** | "pack:tower" of <pack>/blueprints/*.toml, or "own:house", see world.blueprint.list |
| `pos` | array of integer | **обязателен** |  |
| `turns` | integer 0..3 | `0` |  |

## `world.blueprint.save`

Copies a box of the world, up to 128 voxels a side, into a blueprint 'own:<name>' and, with 'path', into a text file (docs/architecture/06, "Чертежи"). Blueprints without a file are gone when the engine stops. air: false leaves out the air, so placing it keeps what stands there. ground: how many layers are cellar. markers: named places for the game, in world coordinates.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed, dev_only, cheat

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `air` | boolean | `true` |  |
| `box` | array of array of integer | **обязателен** | [[min x,y,z],[max x,y,z]], max exclusive |
| `ground` | integer 0..128 | `0` |  |
| `markers` | array of object | — |  |
| `name` | string | **обязателен** | a-z, 0-9 and _ |
| `path` | string | — | file to write, *.toml |

## `world.create`

Replaces the voxel world by a new one: empty, filled on demand by a terrain (world.generate, world.interest.set). Without 'terrain' nothing is generated. Unsaved voxels are lost. Entities and resources stay, unless fresh: true: then all entities go, the resources of the game are as at the start and the ticks count from 0, as for a new game.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed, dev_only, cheat

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `fresh` | boolean | `false` | no entities, no progress of the old world |
| `keep` | array of string | — | fresh: resources that stay |
| `seed` | integer ≥ 0 | — | default: the seed of the engine |
| `terrain` | string | — | terrain of a content pack, e.g. "core:hills", see world.terrains |

## `world.create_chunks`

Loads the chunks (32^3) that a box touches, filled with air; loaded chunks stay as they are. Voxels can be edited only in loaded chunks. At most 131072 chunks per call.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed, dev_only, cheat

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `box` | array of array of integer | **обязателен** | [[min x, y, z], [max x, y, z]], max exclusive |

## `world.fill_box`

Fills a box with one voxel state (or a value of another channel). Returns how many voxels changed. Fails without changes if a part of the box is not loaded.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed, dev_only, cheat

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `box` | array of array of integer | **обязателен** | [[min x, y, z], [max x, y, z]], max exclusive |
| `channel` | string | `"core:blocks"` | voxel channel, see world.stats |
| `state` | string | — | core:blocks: voxel state, e.g. "core:granite" or "core:log[axis=x]" |
| `value` | integer ≥ 0 | — | other channels: the value |

## `world.find_voxels`

Counts voxels of a type (any state) or of one exact state in a box or in the whole loaded world. Returns `count`, their `bounds` and the first `limit` positions.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `box` | array of array of integer | — | [[min x, y, z], [max x, y, z]], max exclusive |
| `limit` | integer 0..65536 | `100` |  |
| `state` | string | — | exact state; omitted properties take their defaults |
| `type` | string | — | voxel type, e.g. "core:log" |

## `world.fluids`

Fluids that flow (voxel types with 'flow'): their types; still: nothing moves; moving: cells that will be looked at; waiting: cells at the edge of the loaded chunks; since the start: changed voxels, looked_at cells, dropped ones (too many at once). A state is type[level=source|1..reach|falling].

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `world.generate`

Loads the chunks (32^3) that a box touches now, from the terrain of the world; loaded chunks stay as they are. At most 131072 chunks per call.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed, dev_only, cheat

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `box` | array of array of integer | **обязателен** | [[min x, y, z], [max x, y, z]], max exclusive |

## `world.get_voxels`

Voxels of a box (up to 2^18) that differ from the channel default (air), ordered by y, z, x. `loaded` is false if a part of the box is not loaded.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `box` | array of array of integer | **обязателен** | [[min x, y, z], [max x, y, z]], max exclusive |
| `channel` | string | `"core:blocks"` | voxel channel, see world.stats |
| `limit` | integer 1..65536 | `1000` |  |

## `world.grow`

The blocks in the box live through that many seconds at once (rules 'changes' of the types): plants grow, leaves without a log fall. What needs changing neighbours, spreading and fire, does not happen.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed, dev_only, cheat

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `box` | array of any | **обязателен** | [[min], [max]], max exclusive |
| `seconds` | number | **обязателен** | up to 86400 |

## `world.growth`

Living blocks: chunks that have some, their beats (one every 32 ticks) and changes so far, structures grown and those that had no room.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `world.hash`

Deterministic hash of the world state (saved components of all entities, game resources and saved voxel channels, generated chunks included). `saved` covers what world.save keeps: without generated chunks, equal after world.load. Equal seeds and command journals must give equal hashes.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `world.interest.remove`

Removes a source of interest.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed, dev_only, cheat

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `name` | string | **обязателен** |  |

## `world.interest.set`

Adds or moves a source of interest: chunks around it are loaded while the simulation ticks, nearest first, and chunks that no source wants are unloaded (edited ones are kept aside with their contents). Without sources nothing is loaded or unloaded by itself. With 'entity' instead of 'pos' the source goes with that entity and ends with it.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed, dev_only, cheat

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `entity` | integer | — | instead of pos: the source follows it |
| `height` | integer 0..64 | `4` | up and down, in chunks |
| `name` | string | **обязателен** |  |
| `pos` | array of integer | — | voxel |
| `radius` | integer 0..64 | `8` | horizontal, in chunks |

## `world.light`

The light at a voxel, 0..15: sky (as by day), lamps [r, g, b]; level: how bright it is now, the brighter of the sky times daylight and the lamps. The voxel of a solid block is dark: ask for the air beside it.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `pos` | array of integer | **обязателен** |  |

## `world.load`

Replaces the world by a save: voxels, all entities, resources, tick and seed; on any error the running world stays. Entities get new ids and keep their numbers. Fields of resources set by content packs or saved by resource.save keep their values. Sources of interest are not part of a save. An old save with voxels only (entities: null) leaves the rest as it is. Voxel subscribers get no changes for it.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed, dev_only, cheat

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `allow_missing` | boolean | `false` | drop channels, components and resources that are not loaded instead of failing. Voxel states that the content does not have never fail: they stay as placeholders under their names, see 'lost' in the answer |
| `path` | string | **обязателен** | folder of the save |

## `world.place`

Places one block the way a person would: turned by the `orient` rules of its type (properties written in 'state' stay), doors with both halves, then the neighbours connect. look: the horizontal direction the person looks in; face: the side of the block that was clicked; hit_y: how high on it. Returns the state the block got, 'changed' and 'settled' (voxels the neighbour rules changed).

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed, dev_only, cheat

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `face` | "north" / "east" / "south" / "west" / "up" / "down" | `"up"` |  |
| `hit_y` | number 0..1 | `0` |  |
| `look` | "north" / "east" / "south" / "west" | `"north"` |  |
| `pos` | array of integer | **обязателен** |  |
| `state` | string | **обязателен** | e.g. "core:oak_door" |

## `world.raycast`

First voxel on a ray that is neither air nor fluid, with the face the ray enters. Chunks that are not loaded count as air.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `dir` | array of number | **обязателен** | direction, any length |
| `max_distance` | number | `256` |  |
| `origin` | array of number | **обязателен** |  |

## `world.save`

Saves the world into a folder: voxels, entities with core:persistent (awake and asleep), resources of the game, tick and seed. After the first time only changed chunks are written. Without 'path' saves where the world was saved or loaded last. An interrupted save leaves the previous one intact. background: true returns at once, see world.save_status. left_out: living entities without core:persistent, they are not part of the world. Events on their way are not saved.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed, dev_only, cheat

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `background` | boolean | `false` |  |
| `overwrite` | boolean | `false` | replace another save in this folder |
| `path` | string | — | folder of the save, e.g. "saves/my_world" |

## `world.save_status`

The folder of the world, the number of unsaved chunks, whether a background save runs and how the last save ended.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `world.set_voxels`

Writes single voxels, up to 65536 per call; the last write of a voxel wins. Returns how many writes changed a voxel. Fails without changes if a voxel is not loaded.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed, dev_only, cheat

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `channel` | string | `"core:blocks"` | voxel channel, see world.stats |
| `voxels` | array of object | **обязателен** |  |

## `world.sites`

Buildings and dungeons that the terrain has around a place, the nearest first: their pieces and markers. Computed: nothing has to be loaded, and what players changed does not show.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `max` | integer 1..256 | `16` |  |
| `name` | string | — | kind of site in the recipe |
| `pos` | array of integer | **обязателен** |  |
| `radius` | integer 1..65536 | `512` |  |

## `world.stats`

Loaded chunks and their bounds, memory, non-air voxels, edit counters and the voxel channels.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `world.stream_status`

Terrain and seed of the world, sources of interest, loaded, parked (edited, out of interest) and requested chunks. idle: every wanted chunk is loaded.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `world.terrains`

Terrains of the loaded content packs (<pack>/worldgen/*.toml).

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `world.time`

The time of day (resource core:day): on: the clock goes; hour 0..24, day, length of a day in seconds, daylight 0 (night) .. 1, sun_height in degrees (below 0: under the horizon).

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

Без параметров.

## `world.time.set`

Sets the time of day; what is left out stays. A world begins with on = false: the clock stands and the light does not depend on it. The time is saved with the world.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `day` | integer ≥ 0 | — |  |
| `hour` | number 0..24 | — |  |
| `length` | number ≥ 1 | — | seconds in a day |
| `on` | boolean | — | the clock goes |

## `world.use`

Uses a block the way a hand would: opens or closes a door (both halves), a gate, a hatch. What it switches is 'interact' of the type in voxels/*.toml. Returns the new state.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed, dev_only, cheat

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `pos` | array of integer | **обязателен** |  |

## `world.voxel_types`

Voxel types of the loaded content packs with their properties, flags and slice symbols.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `prefix` | string | — | only names starting with this, e.g. "core:" |

## `world.weather`

The weather (resource core:weather): now, on (it changes by itself), clouds, rain, fog, wet 0..1, wind [x, z], minutes_left, and the kinds of the packs (<pack>/weather/*.toml). With 'pos' also what falls on that voxel: none, rain or snow by the biome, amount 0 under a roof.

Вид: query · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `pos` | array of integer | — |  |

## `world.weather.set`

Changes the weather; what is left out stays. A world begins without any and with on = false. name: a kind of the packs, "" for none; it comes within about 20 seconds, with at_once now. minutes: until the next one, which comes only with on = true. Saved with the world.

Вид: command · владелец: engine · стоимость: cheap · флаги: ai_exposed

| Параметр | Тип | По умолчанию | Описание |
|---|---|---|---|
| `at_once` | boolean | `false` |  |
| `minutes` | number ≥ 0 | — |  |
| `name` | string | — | "pack:rain", "": none |
| `on` | boolean | — | it changes by itself |

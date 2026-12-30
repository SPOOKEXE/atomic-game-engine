# MCP tools

Each host lists only what it can honour. Call `tools/list`, or `negotiate`, before you rely on a
tool. Read the schema a tool advertises for its arguments and limits. Longer descriptions:
[MCP.md](../../../mono.engine/control/docs/MCP.md). Back to [the skill](../SKILL.md).

## Engine, worlds and instances

| Tool | Does |
|---|---|
| `engine_info` | This program's state. Call it first. Studio adds the open game, active scene and selection. |
| `world_list` | Every scene, its state, tick statistics and instance count. |
| `world_tree` | One scene's instance tree, limited by depth and count. Returns ids and a `store` token. |
| `instance_get` | Properties of one instance, or of up to 256 with `ids`. |
| `instance_set` | Writes one property. |
| `entity_create`, `entity_destroy` | Makes an instance or raw entity; destroys one with its descendants. Replica scenes refuse. |
| `engine_components` | Every registered component type. |
| `component_list` | Components one game declared, with fields and counts. |
| `entity_query` | Entities carrying all named components. |
| `component_get`, `component_set`, `component_remove` | Read, write, remove one component of one entity. Engine components cannot be removed. |

## Script, diagnostics, architecture, tests

| Tool | Does |
|---|---|
| `class_list`, `class_get` | The live class table and each property's type and access. |
| `script_check` | Type-checks Luau `source` or a repository `path`. Runs nothing. |
| `log_tail` | Recent log lines. In Studio, the output panel with script prints. |
| `log_level` | Reads or sets log severity by category. |
| `metrics_read` | Counters, gauges and distributions. |
| `profile_frame` | The last frame as a flame graph. The first call only turns collection on. |
| `update_counts` | Which places updated something, over how many rows, and which of them did it for nothing. The first call only turns collection on. |
| `layer_table`, `module_get`, `module_may_link` | The module stack, one module's links, whether an edge is allowed. |
| `test_run`, `test_result` | Starts suites without compiling, then reports them. |
| `get_render_graph` | The installed render graph, schedule and memory profile. |
| `screenshot` | Client: one PNG of the world and its interface. Studio: BMPs of the scene views, the whole window or both, in a folder of that Studio's own which it removes as it closes. |
| `render_observation_hooks`, `render_observation_records` | Named render hooks, then their frame, view, pass and stage records. The first call only turns recording on. |
| `visibility_observations` | Facts about each object from the last main camera submission. |
| `network_inspect`, `network_conditions` | Traffic and round trip; reads or changes the simulated network. Not in shipping builds. |

The server also has `resources/*` under `atomic://` (module `AGENTS.md` files, the module graph,
the script bindings) and `prompts/*`, such as `architecture-review`.

## Input (hosts with a window or an input loop)

| Tool | Does |
|---|---|
| `emulate_mouse_move`, `emulate_click`, `emulate_mouse_wheel` | Pointer, in client coordinates. |
| `emulate_key`, `emulate_text` | Keys and UTF-8 text. |
| `emulate_touch` | One finger: down, move, up or tap, in game screen coordinates. |
| `device_emulation` | Reads or sets the emulated device: size, safe area, input kinds. |

## Studio only

| Tool | Does |
|---|---|
| `world_run` | `play`, `server` or `edit` (stop and restore) for one scene. |
| `selection_get`, `select` | What is selected; replaces the selection. |
| `list_command_palette`, `run_palette_command` | Every operator, panel, widget and view toggle by id, and runs one. |
| `open_window`, `set_window_geometry` | Shows or places the Studio window. |
| `viewport_behavior_diagnostics` | Culling, LOD, light, particle and portal evidence from one viewport. |
| `asset_import`, `asset_import_status`, `asset_import_cancel` | Cooks files into the content store in the background. |

## Server only

| Tool | Does |
|---|---|
| `frame_statistics` | The last ten ticks as a flame graph. |
| `host_link`, `host_players` | Game socket counters; one row for each player. |
| `admission_list`, `admission_allow`, `admission_revoke`, `admission_open` | The client key whitelist. |
| `shard_status`, `shard_move_cell` | A split world's shards; gives a cell to another shard. |

## Data factory lifecycle (`--data-factory` hosts)

| Tool | Does |
|---|---|
| `negotiate` | Operations, schemas and limits of this host. |
| `world_create`, `world_reset`, `world_retire`, `world_select` | A factory-owned world, created paused. `world_select` is Studio's. |
| `lifecycle_inspect`, `data_factory_operation_audit` | Current revision; the replay ledger. |
| `pause`, `resume`, `step` | Control at completed tick boundaries. Pause `all_systems` before snapshot or step. |
| `snapshot`, `checkpoint`, `restore` | Retain a boundary; restore one. |
| `fork_world`, `seek_backward`, `apply_intervention` | Branch, replay back, edit properties. Present only with the host service. |
| `render_only`, `poll_render_only` | One static frame from a paused snapshot. |
| `run_script_package` | Replaces a paused world with a verified `atomic.data-script.v1` package. |

Every mutation takes the revision (`instance_id`, tick, `world_epoch`, `world_version`) and
refuses a stale one with `version_conflict`.

## Observations and exports

| Tool | Does |
|---|---|
| `get_scene_snapshot`, `get_scene_snapshot_chunk`, `release_scene_snapshot` | Stable-id scene record at a revision. |
| `get_camera_rendering_data` | Camera calibration. |
| `export_gltf_scene`, `get_gltf_scene_chunk`, `release_gltf_scene` | One scene as GLB. |
| `begin_raw_scene_extract`, `get_raw_scene_chunk`, `release_raw_scene_extract` | Raw meshes and textures. |
| `raycast`, `overlap_aabb`, `overlap_obb` | Queries against colliders. |
| `get_collider_occupancy`, `get_collider_bev`, `get_filled_occupancy`, `get_signed_distance_field` | Occupancy and distance grids. |
| `get_authored_navmesh_path` | A route over authored walkable geometry. |
| `get_temporal_sample`, `get_rig_export` | Poses from a snapshot; skeletons. |
| `get_event_narratives`, `get_authored_affordances` | What scripts declared. |
| `get_audio_observation`, `get_audio_waveform_chunk` | One audio record and its waveform bytes. |
| `physics_observation_hooks`, `physics_observation_records` | Physics stage records per factory world. |

## Capture

| Tool | Does |
|---|---|
| `get_capture_channels`, `get_resources` | What can be captured and kept. |
| `capture`, `capture_bundle`, `capture_multi_camera` | Queue a capture of a paused snapshot: one picture, several channels, or 2 to 6 cameras in one frame. |
| `poll_capture`, `cancel_capture`, `release_capture` | Ticket life. Release every ticket. |
| `get_resource`, `save_resource` | A plane as base64 ranges up to 1 MiB, or one file per plane. |
| `submit_view_camera_mutation`, `poll_view_camera_mutation`, `cancel_view_camera_mutation` | Patch the view camera of a paused snapshot. |

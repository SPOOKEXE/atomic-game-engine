# What each ECS component is for

**This is the file to edit. `docs/engine/ECS_COMPONENTS.md` is output.** `just
components` regenerates the catalogue from `ecs::Components` and merges these
lines into it; `just components-check` fails when a registered component has no
line here, or a line here names something nothing registers.

One component per line, `name | purpose`. A blank line or a line starting with
`#` is prose and is skipped, so this file reads as a document as well as
parsing as a table.

Keep a purpose to one sentence where it fits, two at most, and under forty
words. It lands in a markdown table cell, so no newlines and no bare `|`.

Say what the component **is**, and where it matters say what reads or writes
it. Do not restate the size, the alignment or the serialisation - those are
columns the tool fills in, and a hand-written copy of a generated fact is the
one that goes stale.

Where a row is a per-world singleton rather than per-entity data, say so. It is
the fact a reader most needs and the one the table cannot show.

## `ecs`, `world`, and the modules above `scene`

ecs.WorldTime | Per-world singleton clock: simulated seconds elapsed, the fixed tick delta, completed ticks, and the frame's wall delta and interpolation alpha.
ecs.DirtyBits | One row's changed-component bits, one bit per column position in its archetype's sorted set, so marking a write is an index the store already holds.
ecs.NotArchivable | A tag meaning this instance is left out of a save. `Archivable` is `!Has<NotArchivable>`, which is the same fact read the cheap way round.
ecs.Replicate | Present on an instance under a client-visible service, kept current by `scene::SyncReplicate`; `Replicates` is the author's `Instance.Replicates`, and false keeps the instance and its subtree on the server.
ecs.WithholdDescendants | A tag meaning `Instance.ReplicateDescendants` is false: the instance replicates and `scene::SyncReplicate` places everything under it as not shown, so clients forget the subtree. The author's alone, kept wherever the instance moves.
ecs.ClientLocal | Viewer-owned provenance for predicted instances; replication and game saves exclude the tagged instance and its descendants, and client mutation is allowed only on predicted rows.
ecs.AttributeTable | Per-world singleton holding every instance attribute a game has set, as a map per entity keyed by interned attribute name.
ecs.Hierarchy | Parent, first and last child and both sibling links for one instance, which is how the instance tree is stored rather than as a child vector per node.
ecs.InstanceClass | Which registered class an entity was created as, so `ClassName` and `:IsA` are a column read rather than a lookup in a side index.
ecs.InstanceName | An instance's name, interned, so a thousand parts called "Part" cost one string and comparing two names is an integer compare. Names are not unique.
ecs.InstanceProjection | Viewer-local source identity for a projected instance, used to remap reads between a canonical row and its local copy; restored metadata is inactive until rebuilt.
effects.Beam | An authored beam drawn between two attachments: colour and transparency along its length, the texture and its scroll, end widths and curve control.
effects.BeamCadenceCache | Per-world derived beam centreline and gradient samples with fixed-tick history; each view supplies facing and scroll, and snapshot restore clears the cache.
effects.Decal | A single image projected onto one face of its parent BasePart, with colour, transparency and draw order.
effects.EmitterSlot | Which row of the particle pool's block table an emitter owns, kept on the emitter's own row so the per-frame passes read a column instead of a hash map.
effects.ParticleEmitter | The authored settings of one particle emitter: size, colour, transparency and squash over a particle's life, the spawn shape and rate, and the material and flipbook facts.
effects.ParticleSystem | Per-world singleton particle pool: the particle slots a step writes, the per-emitter blocks, the free lists that hand slots and blocks out, and last step's statistics.
effects.RibbonBuffer | Per-world singleton holding the vertices and per-ribbon runs that this frame's beams and trails were built into, ready for the renderer.
effects.Trail | A trail following two attachments: its authored colour, transparency, lifetime and texture, plus the ring of recorded edge points it is drawn from.
effects.Texture | A tiled image projected onto one face of its parent BasePart, including tile size, offset, colour, transparency and draw order.
graph.PipelineSet | Per-world singleton holding the named render pipeline documents a game file carried. A legacy load path: `game` reads it once and then removes it.
physics.PhysicsClock | Per-world singleton physics clock: the step rate, simulated time owed but not yet spent, the running step's length, and which step of the tick it is.
physics.JointState | Per-world joint solver state: the world frame each joint with no `Attachment1` is pinned to, captured on the first step it is seen. Only these anchors outlive a step.
physics.PhysicsWorkBudget | Per-world deterministic scheduled physics work limits, shared tick accounting and sticky overload status.
physics.PhysicsWorld | Per-world singleton holding the broadphase grids, collider proxies, contact manifolds and solver arrays that one physics step builds and walks.
physics.observation-log | Per-world bounded log of completed physics-step summaries at the post-integration, pre-solve, and completed-solver boundaries.
replication.SnapshotBuffer | Per-world singleton on a replicated world: a ring of received poses per entity plus the render clock, sampled at a fixed delay behind the newest tick.
script.CodeSourceContainerSelector | Which language container the script actually runs, and the one part of the script trio a game may set at run time. Absent means Luau.
script.DataCaptureDriver | Per-world singleton holding the scene's retained data-capture callback. The client invokes it only at a paused capture barrier, and snapshot restore clears the VM-local handle.
script.EventNarratives | Per-world canonical bundle of validated script-declared narrative records, retained for data-scene reads and checkpoint serialization.
script.Disabled | A tag: the host must not run this script. Presence moves it to a different archetype so the run loop never visits the row at all.
script.JavaScriptSourceContainer | Where a script's JavaScript program is read from, as an asset-relative path. A separate component, so a world of Luau scripts pays nothing for the column.
script.LuaSourceContainer | Where a script's Luau program is read from, as an asset-relative path. Deliberately not scriptable, which is the sandbox boundary rather than a preference.
script.NpcPerception | One NPC's last committed visibility and target position, refreshed by perception cadence before combat consumes it.
script.NpcBehaviour | A tag: the behaviour cadence owns this NPC's movement. The committed direction lives on its Humanoid MoveDirection.
script.NpcCadencePending | Two transient NPC work admissions tied to the exact runtime, store incarnation and source revision; snapshot restore clears pending tokens.
script.ProceduralAuthority | Per-world authored recipe, named source facts and registered regions, with local revisions fencing asynchronous generation.
script.ProceduralPublished | Per-world accepted canonical regional artifacts and activation receipts, replaced atomically after source and digest checks.
script.ProceduralQueueOwner | Transient per-store procedural job host shared by runtime leases; teardown cancels and joins copied work, and snapshots restore an empty owner.
script.CharacterControllerHost | Per-world singleton naming the script runtime whose binding steps and predicts characters, held weakly; snapshots restore it empty and character.step sets it again.
script.BakedProceduralReference | A local world's signed-content demand for one ordinary procedural placement description, its region scope and its same-world MeshPart target.
script.ProceduralSceneRegion | Derived aggregate mesh ranges and canonical content digest for one procedural region; snapshot restore clears the local geometry index.
script.Program | The mirrored text of the source a client-runnable script points at, with the path it was read for as the freshness key. Written only by the mirror pass.
script.ScriptClock | Per-world singleton script clock: the update rate, simulated time owed but not yet spent, and which world tick was last observed.
script.SourceCache | Per-world singleton table of script text keyed by asset path, in the order programs were first set, with a write counter that makes noticing a change cheap.
script.SourceRoot | Per-world singleton folder that relative script source paths are read from on a cache miss, set from a Rojo project file's folder.
script.TextChatState | Per-world singleton chat message state: the recent log, the client's queued sends, the authority's fan-out queue and its rate-limit record. A restored world starts with none.
script.TeleportRequestHandler | Per-world singleton holding the `TeleportService.TeleportRequested` callback that decides whether the server processes a requested teleport. Transient, because a restored world must not revive a host callback.
script.TeleportHandoffs | Per-world singleton a listening server sets to hand teleported players between server processes: the places other servers hold, each player's client key, departures awaiting an answer, players with a teleport in flight, arrivals awaiting a claim, and answers collected from the handoff channel. Transient, because a handoff belongs to live connections.
script.TeleportRequestOutbox | Per-world singleton FIFO of local teleport requests waiting for the client to send, with the next monotonic request id. Transient, because an old request must not send after a world is restored.
world.TickExchangeEndpoints | Named tick-exchange channels opened by this world, with incarnations retained across snapshots to reject stale deliveries.
world.BusBudget | Per-world singleton capping bus traffic: how many requests this world may make per tick, and how many it has spent since the last barrier.
world.AuthorityTick | On a replica, the authority tick it last applied and its own simulated time then, which carry the server clock forward between messages.
world.Inbox | Per-world singleton holding what reached this world at the last barrier, sorted by sender and sequence, and replaced wholesale each barrier rather than appended to.
world.Outbox | Per-world singleton holding bus requests this world has made and not yet handed to the driver, in order, with the ticket and sequence counters that number them.
world.Replica | Marks a world as a mirror of one the server owns, naming the world it mirrors and whose copy it is. A replica may read its inbox but must never write to a bus.
world.ServerClock | The authority's Unix time at tick zero and its tick delta, replicated so a client reads the server's date. Rewritten only when the tick rate changes.
world.WallClock | Per-world anchor to real time: the Unix time and UTC offset read once at creation, and the os.clock() sample of the current tick, which snapshots leave out.

## `scene`

scene.AuthoredAffordance | Opt-in bounded gameplay semantics on a BasePart, read by data-scene affordance queries without inferring meaning from geometry; ordinary parts do not allocate the row.
scene.CameraCharacterHold | Local character and Humanoid camera hold while the source rig retires and the successor rig is pending.
scene.CameraBodyPose | Local last-presented body rows, joint palette and root pose retained while a replica's source rows retire.
scene.ActiveCamera | Resource: which entity the world is currently looked through, and the aspect ratio of whatever is drawing it. The matrices are not here: every consumer builds them against its own target with `ResolveCamera`.
scene.CompiledGraphs | Per-world singleton cache of each `MaterialGraph` compiled to shader code, keyed by entity and rebuilt when the graph's revision moves. Derived and never saved.
scene.LayeredShaders | Per-world singleton holding the surfaces `ResolveMaterials` generates from layer stacks, and what each part's stack was built from. Derived and never saved.
scene.MaterialLayer | On a `MaterialLayer` instance: the shader module holding its Layer function, the mask it reads, and how it blends over the layers below it.
scene.ParticleCollisionLog | Recent `PhysicalParticleField` hits, appended by `particles.physical` and read by each script runtime past its own cursor as `OnParticleCollision`. Bounded, local to each machine, never saved or replicated.
scene.PhysicalParticleField | An emitter of particles that collide with anchored parts and fire `OnParticleCollision`: spawn box, velocity, acceleration, rate, lifetime, radius, response (bounce, stick or die), caps and seed. Live particles are stepped on each machine and never cross the wire.
scene.PhysicalParticleSource | On a `PhysicalParticleField`: the `WeatherCompute` whose clock steps the particles and whose precipitation (rain, snow, hail or all) scales the spawn rate, with a scale.
scene.PhysicalParticleWorld | The live particles of every physical field in Q16 fixed point, stepped by `particles.physical` and drawn as small spheres. A record outlives its destroyed field until its last particle is gone. Never saved or replicated.
scene.RenderPass | On a `RenderPass` instance: a full-screen shader run after lighting or transparent draws, the surface that asks for it, and the image it writes.
scene.ShaderDiagnostics | Per-world singleton of why each shader script's latest text did not compile, by entity id. Process-local, so its saved form is empty.
scene.ViewEye | Temporary per-view camera frame used during presentation without changing the camera's authored transform.
scene.AnimationBuffer | World-owned canonical animation bytes and the revision presentation uses to decode a procedural clip once per edit.
scene.AnimationClip | On an `Animation` instance: which asset or `AnimationBuffer` supplies the clip and which `Skeleton::Rig` its channels were authored against, so playing a fox's walk on a dragon is refusable.
scene.AnimationPreview | Resource: an editor's previewed animation tracks and the bone poses they produce in a world that does not tick. Never saved, replicated or observed.
scene.AnimationTrack | One clip playing on one animator: its play head, speed, current and target weight, fade time, loop count, priority, loop flag, blend mode, and whether it is running or stopping.
scene.AnimationTrackLayer | A track's optional bone mask (saved bone names and their revision) and sync group, on tracks that use either.
scene.AnimationEvents | The track clock's marker, loop and stop reports for the last tick, read by each script runtime with a cursor. Never saved.
scene.Animator | On an `Animator` instance: which rig it poses, whether the root channel moves the body and by how much, and whether the pose may be evaluated less often at distance.
scene.UpdateCadence | Per-subject fixed-tick intervals and maximum staleness for each update domain, with stable phase identity, owner, revision and criticality policy.
scene.UpdateCadenceState | Authority-owned last-commit state for each update domain, including consumed revisions, generation, interval, phase and demotion hold.
presentation.PoseCadenceHistory | Viewer-local derived visual-pose commit history keyed by animator, with bounded admission and counts from the last presentation pass; its payload clears on snapshot restore and stays outside replication.
scene.AmbientOcclusionSettings | The SSAO quality `Lighting.AmbientOcclusionQuality` selects, Full or Half resolution with depth-aware upsampling, on the Lighting service entity so it reaches Play clients. Presentation only.
scene.Atmosphere | Per-world scattering authored on an `Atmosphere` instance under `Lighting`: the air's colour and decay, its density and offset, and the sun's glare and horizon haze. Presentation only.
scene.AtmosphereProcedural | Extra scattering controls on an `AtmosphereProcedural` instance: planet and atmosphere scale, Rayleigh and Mie strength, and bounded integration quality for the resident environment compute pass.
scene.Attachment | A named point on a part: the authored local `Frame` plus the `WorldFrame` every host recomposes each tick. The cache puts an emitter and a lamp where their part is, and its reported write is what signals a change.
scene.AudioState | Resource: the world's one ear and master gain - listener mode, listener instance and volume, set through `SoundService` and consumed by the client mixer.
scene.AwakeWorld | Held by an entity that wants the world to keep ticking, with a required `Reason` naming why. `world::DecideLifecycle` walks these rows.
scene.Bounds | Half the extent of a part on each local axis. Render culling reads it every frame, the broad phase every tick, and the `Size` property writes it.
scene.Bone | One joint of a rig on a `Bone` instance: its rest frame, the animated offset on top of it, its inverse bind frame, its resolved world frame, and its palette slot and parent slot.
scene.Camera | The lens: vertical field of view, near plane and far plane. It deliberately holds no aspect ratio, because that is a fact about a window and not about the world; plain Camera instances are local to their viewer.
scene.CameraSubject | The camera's follow target, chosen explicitly or automatically from the local player's Humanoid. Each camera keeps its own selection before and after becoming current.
scene.Clouds | The look of a `CloudCompute` (or `WeatherCompute`) cloud under `Lighting`: its lit colour, how much sky it covers and how opaque that is, the speed and heading it drifts at, and its one `Enabled` switch. Presentation only.
scene.CloudCompute | The shape of a `CloudCompute` cloud's shell-marched volume: cell and layer dimensions, fractal detail, deterministic seed, generator shader and bounded ray-march quality for the resident environment texture.
scene.CloudShadows | Sun shadow settings on a `CloudShadows` child of the cloud that draws a weather field (a linked `CloudCompute` or the `WeatherCompute` itself): strength, distance, resolution, cascades and update rate. Present, it replaces the drawn weather's own shadow settings; disabled, clouds cast no shadow.
scene.CloudSource | On a `CloudCompute`: the `WeatherCompute` whose field it draws with its own look, every `Clouds` and `CloudCompute` property laid over the field as presentation relative to the default cloud. That weather then stops drawing itself; unset, each cloud draws its own volume.
scene.Constraint | A generic six-degree-of-freedom joint between two attachments: a motion mode and a limit per axis, plus the drive target, stiffness, damping and force caps. Each Roblox constraint class is a prototype of this one row.
scene.JointAdmission | Resource: the joint row count, the rows left out past the physics joint cap and the highest entity id solved, recounted by physics every scheduled tick and read by each joint's `Active`.
scene.JointInstance | The two parts, local C0 and C1 frames, and enabled state shared by legacy rigid joints such as Weld.
scene.WeldConstraint | A direct rigid link between two parts whose initial relative frame is captured by the physics world.
scene.Character | On a character `Model`: handles to its root part and its `Humanoid`. Controls, tools and camera code all start here; which player keeps it is the `Player`'s roster.
scene.CharacterChanges | Resource: the ordered queue of possession and roster changes since the last drain, emptied into the `CharacterAdded`, `CharacterRemoving` and `CharacterRosterChanged` script signals.
scene.CharacterIntent | On a `Humanoid`: what its driver asks for (move, facing, latched jump) and the driver lease (kind, holder, generation). The step consumes it; runtime only and never replicated.
scene.CharacterFidelity | On a `Humanoid`: the simulation tier `character.tier` gave it, why, its tick interval, its last step tick and what promotes it (importance, a promotion deadline, last health and state revision). Snapshot only; never replicated or carried through a portal.
scene.CharacterFidelitySettings | World resource: the viewer distances, hysteresis and promotion time `character.tier` tiers characters by, and whether tiers are on. Written by `CharacterService:SetFidelitySettings`.
scene.CharacterOutfit | On a character `Model`, or `StarterPlayer` for new spawns: the name of the built-in outfit preset it wears. Saved and replicated as text.
scene.CharacterRoot | Tag on a character's root part: the bound controller's step owns its transform, so `IntegrateMotion` skips it while the solver still sees it as a kinematic body.
scene.CharacterState | On a `Humanoid`: the committed state name, the one before it, seconds in it and a revision, plus the bounded `ChangeState` request queue and disabled set the state policy reads. Saved and replicated as text.
scene.CharacterStateEvents | Resource: the state changes the last character step committed, read by each script runtime with a cursor for `Humanoid.StateChanged` and its siblings. Never saved.
scene.CharacterLimb | On a rig limb, an equipped tool's handle or a worn accessory's handle: which root part it hangs off, the optional bone it follows, and its rest pose in that bone's (or root's) frame, posed every frame.
scene.Collider | The collision shape: kind, extent or baked geometry name, layer and mask, and whether contacts are only reported rather than solved. Read by both physics phases every tick.
scene.CollisionShapes | Resource: the world's table of baked convex hulls and triangle meshes, looked up by the name a `Collider::Geometry` field carries.
scene.DeviceProfile | Resource: the device a client world is played on while one is emulated (family, the input kinds it offers, ten-foot); absent on real hardware, where the input resources answer instead.
scene.HeadsetState | Resource: a headset's tracked head, hands and floor in tracking space with the previous frame's poses, tracked flags and recenter requests, read by `VRService`.
scene.ControllerState | Resource: this host's mapped gamepad and raw joystick state for up to eight local devices, including connection changes and sticky button edges consumed by gameplay and scripts.
scene.EditableImage | Script-drawable RGBA8 pixels with dimensions, presentation packing policy and a revision the client watches for upload changes.
scene.MeshSoftBody | Makes its parent part soft: stiffness, rigidity, recovery (the memory foam pull back to shape), pressure, damping and collision; deforms an EditableMesh in place, or draws a split copy of any other mesh in the parent's look.
scene.MeshCloth | Makes its parent part's mesh cloth of any shape: elasticity, rigidity, wind, damping, collision, self collision and tearing, free under gravity except where its ClothPin children hold it to the part.
scene.ClothPin | A sphere in its MeshCloth's part frame whose vertices follow the part, at a strength from loose to exact.
scene.SoftTissue | Soft tissue on its parent part: the surface follows the part's pose closely by Recovery, except in its SoftTissueRegion children, which lag and jiggle as lumps.
scene.SoftTissueRegion | A sphere of its SoftTissue's part that follows loosely by Softness and keeps its own shape as one lump by Jiggle.
scene.DeformCollider | A sphere, capsule, box or plane in its parent bone's, attachment's or part's frame that cloth, strands, spring chains and soft tissue of its Group in the same model are kept out of.
scene.DeformColliderGroup | The ColliderGroup of a deformable: which DeformColliders it meets beside parts.
scene.DeformInertia | How much of the body's motion a deformable feels: world and local inertia, speed limits, a centrifugal share and teleport handling.
scene.ClothLimits | A MeshCloth's limits from its animated place: max distance, a backstop sphere, a per-vertex weight attribute, its layer and proxy edge length.
scene.ClothStrand | A thread, strap, cable or fringe under a part or bone: up to 64 points in the parent's frame, how many lead points it holds, radius, bending, angle limit, mass, wind, damping, tear stretch and how it draws. Its particles live in the deform runtime.
scene.SpringBoneChain | A SpringBoneController's swing: gravity, stiffness back to the animated pose, damping, an angle limit and a blend weight for the bone chain its IKHierarchyChain names, and the SkinMesh part it dual-quaternion skins onto that chain.
scene.EditableMeshFit | A fixed box the renderer and mesh tracking fit an `EditableMesh` into its part with, instead of the box its positions span, so a mesh whose vertices move every frame (an in-place soft body) does not shift; local to the writing machine.
scene.EditableMesh | Script-built geometry with presentation packing policy and a revision the client watches for upload changes; authored arrays remain canonical for editing and collision.
scene.BodyIdentity | Globally unique persistent body key and lifetime generation, preserved by rename and reparent and refused when a live key collides.
scene.BodyIdentityAuthority | Per-world authority holding the stable namespace and next sequence used to mint persistent body identities.
scene.EditableMeshCollision | Resource: which revision of each `EditableMesh` already has a collision shape baked for it, so a mesh a script is still editing is baked once per change and not once per tick.
scene.Gravity | Per-world gravity acceleration applied to dynamic simulated bodies before physics integrates them; omitting the resource disables gravity, while `PrepareGravity` supplies Earth's default.
scene.GpuParticleField | Authored configuration for a generic device-local particle field, including spawn samples, bounds, velocity response, visual layers and styles; live particle positions stay on the GPU.
scene.GpuParticleSource | On a `GpuParticleField`: the `WeatherCompute` whose precipitation it draws. The weather supplies where and how fast rain, snow and hail fall; the field supplies their look, a population cap and a rate scale.
scene.Humanoid | On a `Humanoid`: the tuning the bound controller reads (walk and jump speed, step height, slope limit, ground snap, auto-rotate), health, and the ground facts, move direction and external velocity the character step commits.
scene.InputState | Resource: this host's keyboard, mouse and focus state for the current frame, with last-frame copies and sticky press edges. It is a machine's own input, never another's.
scene.TouchState | Resource: this host's touch screen as a ring of finger and gesture events (start, move, end, tap, pinch) with a write count each script runtime reads up to, plus whether touch is present. It is a machine's own input, never another's.
scene.ImageGraph | On an `ImageGraph` instance: the signed graph asset, world-unique key, selected output, typed input overrides and local revision the client watches to resolve ordinary image outputs.
scene.Light | A point, spot or surface light: colour, brightness, range, cone angle, face and enabled flag. The client walks these rows and fills its lighting uniforms.
scene.LightingService | On the single `Lighting` service instance: ambient and outdoor ambient colour, sun brightness, time of day, geographic latitude and the default render feature policy.
scene.BloomEffect | On a child of `Lighting`: whether bloom contributes and its intensity, brightness threshold and spread radius.
scene.StarsEffect | On a child of `Lighting`: the procedural point-star field drawn per pixel in the sky pass, with density, size, brightness, tint, twinkle and horizon fade.
scene.DepthOfFieldEffect | On a child of `Lighting`: whether depth of field contributes and its blur intensity, focus distance, focus range and radius.
scene.FogEffect | On a child of `Lighting`: whether distance fog contributes, its colour and the start and end distances of its linear fade.
scene.GodRaysEffect | On a child of `Lighting`: whether sun shafts contribute and their intensity, brightness threshold and spread radius.
scene.LODAuto | Automatically produced coarse mesh artifacts, their triangle ratios, generation strategy, level count, projected quad-area target, and optional final billboard texture. On a container its policy reaches every drawable descendant without a nearer row.
scene.LODCustom | Per-level authored mesh overrides and an optional final billboard texture. Nil fields inherit the matching `scene.LODAuto` field and valid fields take precedence.
scene.LODHider | The distance from each view's eye past which an item is not drawn. Applies to every drawable below its holder unless a nearer row overrides; zero never hides.
scene.LODSettings | Per-item LOD distance floors, inherited by drawable descendants. An all-zero row inherits the active view's default mesh LOD distances.
scene.RenderEffects | A bounded list of compute and post-processing graph nodes attached to one visual, with selection masks, ordering, revisions, stages, and enabled state; Studio offers compatible enabled visual nodes from the active profile plus `None` to clear a slot.
scene.LocalPlayer | Resource: the `Player` this host is looking through, or null on a server. It backs the `Players.LocalPlayer` property.
scene.LocalTransparency | A per-viewer override of `Visual::Transparency`, written only through `SetLocalTransparency`, that fades a part standing between the camera and what it is watching.
scene.MaterialCatalogue | Resource: the derived table of texture sets per material name, filled by the content pump and read by `ResolveMaterials`. It is not authored and not saved.
scene.ContentEffect | Optional row on a `Material`, `ParticleEmitter`, `Beam`, `Trail`, `PhysicalParticleField`, `GpuParticleField` or cloud: the `SurfaceEffect` grade (thermal, night vision, CCTV, swirl) its own final colour goes through, and a shader: a physical particle field's surface shader (`Shader`) or an emitter's, field's or cloud's `Content` hook (`ContentShader`).
scene.MaterialRef | On a `Material` instance: which material asset it names and which shader draws the parts wearing it. `ResolveMaterials` reads it onto every such part.
scene.MeshCatalogue | Resource: what the content pump learned about each loaded mesh - triangle count and the texture sheets its submeshes name. It backs `MeshPart.TrianglesCount`.
scene.Motion | Linear and angular velocity in world space. Physics integrates it every tick for every body carrying `Simulated`; gravity and the control pass write it.
scene.NetworkOwner | Which `Player` simulates this body; a null handle means the server does. `ReclaimAbandonedOwnership` scans it every tick and clears owners that have gone.
scene.PhysicsProperties | Per-part density, friction and elasticity overrides, used by the narrow phase and by the mass computation only when the `Custom` flag is set.
scene.Pivot | The handle an instance is posed about, stored in its own frame and composed as `Transform::Frame * Offset`. `PivotOf`, `PivotTo` and the editor gizmo read it.
scene.PlayerCharacters | On a `Player`: the bounded roster of character models it keeps, the active one it possesses and the possession revision moves are stamped with. It backs `Player.Character` and the roster methods.
scene.PlayerIdentity | On a `Player`: the stable `UserId` a game keys saved data by, the display name shown instead of the instance name, and this player's own respawn delay.
scene.PlayerNetworkComponent | On a `Player`: extra artificial one-way latency in milliseconds, so a host can test under a worse connection than the one it actually has.
scene.PlayerRespawn | Present only between losing a character and gaining the next, and holds the tick `UpdateRespawns` will spawn the replacement on.
scene.RosterMember | Tag on a character `Model` some player's roster holds, so `ReclaimOrphanedCharacters` can tell a character whose player left from an NPC.
scene.PlayerTeam | On a `Player`: which `Team` instance it belongs to. A player on no team simply has no row.
scene.PlayersService | On the single `Players` service instance: the admission cap, the next auto-assigned user id, the default respawn delay, and whether characters load automatically.
scene.StarterPlayer | On the `StarterPlayer` service: whether a world without a `PlayerModule` gets the engine defaults, and the `ModuleScript` that drives characters.
scene.PlayerCameraSettings | On `StarterPlayer` and every `Player` (copied on join): camera zoom limits, `CameraMode` and whether shift lock is allowed. Stored only; the default camera script reads them.
scene.LocalMoveIntent | Resource on a client: the local player's move, facing and jump request from `Player:Move`, `Player:SetFacingDirection` and `Humanoid.Jump`, with the portal crossing the move was read against. Sent as a move input or applied through the player's lease; never replicated.
scene.RenderPose | Resource on a predicting client: where its own character's root is drawn this frame, read by `BasePart:GetRenderCFrame`. Never replicated.
scene.PortalTransit | How many times a body has been through a wormhole and the cumulative map the crossings applied. The wormhole ride writes it and it travels with the body.
scene.PortalTransitSeen | Which `PortalTransit::Serial` this viewer has already snapped its interpolation for, so one crossing is corrected once and never twice.
scene.Wormhole | One wormhole mouth: the other mouth it pairs with (this one is side A), the far world's name (which makes the other mouth a stand-in for that world's), the mouth shape and size, and the throat's depth, squash, rim softness and lens radius. Resolved into a bounded pair snapshot the renderer lenses and captures from.
scene.WormholeCrossingLog | The authority protocol steps (Offer, Commit, Cancel) recorded at throat centres since the last read, capped so an unread log stays bounded.
scene.WormholeFramePiece | One static box of a doorway mouth's frame, made and moved by physics from its mouth so the opening is the only way into bent space.
scene.WormholeFarCasts | Camera-arm pieces past a cross-world mouth that a world's scripts asked to be cast in the far world, and the host's answers from the last frame.
scene.WormholeRider | A body or camera inside a throat: its point, direction, speed and carried axes on the 4D surface, and the collider and motion parked while it rides.
scene.WormholeRiding | The replicated view of a body rider, so observers draw it lensed and a predicting client continues it through the throat.
scene.WormholeTraveller | What an owner-moved thing (a camera's controller, a script, a tween) wrote last and what this system wrote back, so its moves carry through a mouth smoothly.
scene.PostProcessing | Resource: the fragment shader that replaces the engine's own tonemap for this world. An invalid name leaves the default pass in place.
scene.PreviousTransform | Where `Transform::Frame` stood when the current tick began. The presentation pass blends between the two so drawing stays smooth between ticks.
scene.PublishedCatalogue | Resource: the published mesh names in manifest order, as the content pump saw them. It backs `ContentService:GetPublishedMeshes`.
scene.Rendered | Marks exactly the entities a draw list should contain, added and removed only by `SyncRendered`; the `Mark` byte is that walk's own scratch and is zero between passes.
scene.RenderedSignature | Resource: a rolling hash of the instance tree `SyncRendered` last ran against, so the walk can early-out on a frame where nothing structural moved.
scene.RigidBody | Mass, linear and angular damping, and body kind for a physics body. Gravity queries it every tick and the contact solver reads it per contact.
scene.RigKeypoint | One authored named semantic point under a skeleton: its joint slot and joint-local frame. The data-rig export derives its current world frame from the named joint pose.
scene.Service | On each service instance: who may see its children, and whether an author is allowed to delete or reparent it. Checked at install and at lookup.
scene.ShaderSource | The fragment-stage GLSL a `ShaderScript` holds, verbatim and not interned, with a revision bumped on every write so a compiler knows when to rebuild.
scene.ShaderLens | A placed spherical HDR image-warp region. It only bends what is behind it and adds no colour. Its lens shader name and numeric controls are authored world data; the renderer resolves a bounded value snapshot before presentation.
scene.LightEmitter | A glow placed by its parent part or attachment: colour, brightness, reach and whether it peaks at the centre or on the inscribed sphere. Resolved into the lens snapshot and drawn additively after every lens, so a glow needs no lens and a lens never glows.
scene.ClothGroup | One cloth simulation: the gravity, wind, damping, thickness, friction, substeps and collision settings every ClothLattice under it steps with.
scene.ClothLattice | One authored cloth grid: where it is built, its size, particle columns and rows, mass, elasticity, rigidity and tear stretch. Its particles live in the deform runtime, not in this row.
scene.ClothSeam | Joins an edge of one ClothLattice to an edge of another, pulling them together or keeping their gap, with its own elasticity.
scene.ClothAnchor | Holds a point, edge, corner or the whole of its parent ClothLattice to a target instance, or to where it was built, with a strength from a pull to a pin.
scene.MeshTracker | Names the mesh-bearing instance whose vertices and surface points its TrackedVertex and TrackedTriangle children report, and whether they compute normals and colours.
scene.TrackedVertex | One vertex index of its parent MeshTracker's mesh. Its world position, normal, UV, colour and PBR values are computed when read.
scene.TrackedTriangle | A surface point on its parent MeshTracker's mesh: a triangle, barycentric weights and an offset along the normal, the same spot in every pose. Computed when read.
scene.SoftBody | Makes its Mesh soft: the stiffness, volume pressure, shape retention, damping, mass, collision and substeps the deform runtime steps it with, and which of the deformed and rest shapes a presenting side draws.
scene.SoftBodyLayer | A sphere in its parent SoftBody's mesh frame whose vertices give way more or crease more than the rest of the body.
scene.IKBoneController | The settings every IK bone controller solves with: its target and pole instances, solver, iterations, tolerance, blend weight, and whether it solves itself each presented frame.
scene.IKHierarchyChain | An IK chain read off the bone tree: a root bone and how many first-child bones below it to follow.
scene.IKCustomChain | An IK chain listed bone by bone, up to 32, in the order a script set it.
scene.Simulated | Tag meaning physics owns this body's motion. `Anchored = false` adds it and `Anchored = true` removes it; every dynamic query filters on its presence.
scene.SkyboxCompute | Procedural sky controls on a `SkyboxCompute` instance: zenith, horizon and ground colours, deterministic stars and sun size, generated into one resident environment texture.
scene.SkyboxTextures | Six CDN texture names on a `SkyboxTextures` instance, one per cube face. Only the first such instance below `Lighting` is selected and demanded.
scene.Skeleton | On a skinned drawable: what the file called the rig, and how many palette slots the mesh's vertex joint indices may name. `Bone` rows under it are the joints.
scene.Sound | What a sound is rather than a sound playing: asset name, volume, stereo pan, roll-off distances, looped and playing. The client's mixer walks these rows every frame.
scene.ChatChannel | On a `ChatChannel` under `ChatService`: whether every player joins it and whether only the server may post. Its instance name is the channel name.
scene.ChatMember | On a `ChatMember` under a channel: the `Player` it admits, whether they may send, whether they are muted, and whether the sender is named by `DisplayName`.
scene.SpawnLocation | On a spawn pad: which team colour it serves, whether it takes anyone regardless, and whether it is a spawn at all. `FindSpawn` reads all three.
scene.Surface | The physical material name a part feels like, resolved against the world's `SurfaceTable` once per contact. Separate, on purpose, from what the part looks like.
scene.Sun | Per-world singleton directional light: the direction it shines and the ambient standing in for sky on the faces it misses.
scene.SurfaceAppearance | The seven texture maps, shader name, alpha mode and cutoff a drawable is rendered with. `ResolveMaterials` writes it and the PBR paths read it.
scene.SurfaceBounces | Resource: how deep a mirror may show another mirror, or zero to let the engine decide. Set through the `workspace.SurfaceBounces` property.
scene.SurfaceCamera | Authored camera subtype for a mirror pane: render-texture size, redraw cap, tag filter, post-grade, projection face and surface slot; unlike a plain Camera, it is not a viewer-local runtime class.
scene.SurfaceLens | The off-axis frustum, oblique clip plane and pane mapping `AimSurfaceCameras` fits to a mirror every frame. Derived from where the local eye stands, never authored.
scene.SurfaceLimit | Resource: how many surface panes may be drawn at once, from zero upward. Set through the `workspace.MaxSurfaces` property.
scene.SurfaceTable | Resource: the world's material table, mapping a `Surface::Material` name to the friction and restitution the narrow phase combines with.
scene.TagTable | Resource: the registered tag names, at most thirty-two, whose index is the bit `Tags::Mask` sets. A mask means nothing without the table beside it.
scene.Tags | One bit per registered tag, named by the world's `TagTable`. Read by tag-filtered surface cameras and by every `CollectionService:GetTagged` call.
scene.Team | On a `Team` instance: the side's colour, which is the thing spawn pads are matched against. Deliberately nothing else.
scene.TextContent | The text a `StringValue` or `LocalizationTable` holds, verbatim and not interned. Written through the `Value` property and by Rojo `.txt`/`.csv` sync.
scene.BoolValue | The boolean stored by a `BoolValue` instance.
scene.CFrameValue | The coordinate frame stored by a `CFrameValue` instance.
scene.Color3Value | The colour stored by a `Color3Value` instance.
scene.IntValue | The signed 64-bit integer stored by an `IntValue` instance.
scene.NumberValue | The double-precision number stored by a `NumberValue` instance.
scene.ObjectValue | The entity reference stored by an `ObjectValue` instance.
scene.Vector3Value | The vector stored by a `Vector3Value` instance.
scene.Terrain | Component: the authored recipe on the generated Terrain instance under Workspace. It stores the graph, seed, chunk extent and resolution, vertical extent and view distance, while generated ground remains derived.
scene.TerrainChunk | Which chunk a generated `TerrainChunk` part is and which recipe built it. Local derived state: never saved or replicated, and a stale row is rebuilt.
scene.RootMotionClips | Per-world root-joint curves and clip timelines (length and markers) the simulation reads for root motion and the track clock. Not saved: hosts record them again from the content they hold.
scene.RootMotionDrives | This tick's root-motion velocity and turn rate by body, rebuilt each tick by `ApplyRootMotion` and read by `StepCharacters`.
scene.ClimbingAffordance | On a body climbing a Climbable part: the part it climbs. Set by the character walk, removed the tick climbing stops, never saved.
scene.AffordanceInteractionLog | Resource: a bounded log of accepted Interactable interactions (part, character, affordance Id) that each script runtime reads past its own cursor. Never saved.
scene.TextureCatalogue | Resource: the flipbook facts - grid, frame count and rate - the content pump learned about each loaded texture.
scene.Tool | On a `Tool` instance: where its handle sits relative to the grip point. `EquipTool` and the grip pose read it, and it decides where a held handle is drawn.
scene.Accessory | On an accessory: the matching handle and character attachment references. The hierarchy determines equip state; the pose pass carries its handle as one CharacterLimb.
scene.Transform | Where a thing is: a world-space CFrame, never relative to a parent. The component almost every system reads.
scene.Transient | Marks a viewer-owned subtree omitted from authored game saves, so local viewport state cannot become shared world content.
scene.VectorField2D | A planar vector field over its local XZ plane: constant, radial and tangential flow, optionally bounded and faded, that descendants select as their nearest field ancestor.
scene.VectorField3D | A three-dimensional vector field: constant, radial and axis-directed tangential flow, optionally bounded and faded, that descendants select as their nearest field ancestor.
scene.Visual | What a drawable looks like: mesh, tint, transparency, visibility, shadow casting, editor lock, and which mirror surface it shows. The draw-list walk reads it every frame.
scene.ObservationTrace | Optional caller-chosen id stamped on observation records about this body. It travels with the body through wormholes, so one id follows a player across worlds and processes.
scene.Volume | A placed participating medium: coloured, bounded density with extinction, falloff, noise and ray-march controls. `ResolveVolumes` copies enabled instances into a bounded value snapshot for the renderer.
scene.VolumeFieldSample | The density factor a field-sourced `Volume` last sampled, written each tick by `weather.volumes` and multiplied in by `ResolveVolumes`. Derived on both sides, so never saved or replicated.
scene.VolumeSource | On a `Volume`: the `WeatherCompute` whose sample at the volume's centre scales its density each tick, the channel read (fog, humidity, condensate or rain) and a scale.
scene.WorldBounds | Resource: how far the world reaches from the origin on each axis. Camera framing, the bounce loop and wire quantisation all read it.

## `gui`

gui.Adornment | The half of a 3D adornment this module owns: which instance a `SelectionBox` or handle adornment is drawn around, in what colour, and whether it draws.
gui.AdornmentInteraction | Opt-in pointer input for a 3D adornment. The renderer marks its geometry pickable only while enabled, so decorative adornments never steal scene input.
gui.AnimationPlayback | An authored `UIAnimation` clip: bounded typed tracks and markers, explicit timeline start, and whether its presentation sample is active.
gui.AspectRatio | `UIAspectRatioConstraint`: forces the parent element's resolved size to a width-over-height ratio, derived from whichever axis dominates.
gui.Background | The box a `GuiObject` draws for itself: fill colour and transparency, plus the border's colour, thickness and inset mode.
gui.Binding | A declarative attribute-to-text binding: its source, attribute, named target and fallback string.
gui.BindingDependency | Local resolved source and revision used to invalidate one binding when its input changes.
gui.BindingOutput | The local derived string and validity result of evaluating a `gui.Binding`.
gui.Billboard | What a `BillboardGui` adds: the adornee it hangs off, its stud and extents offsets, lighting, and the distance past which it stops drawing.
gui.Button | What makes a `GuiButton` a button: whether the fill shifts under the pointer and further on press, plus two reserved flags.
gui.Canvas | The screen-sized rectangle a `ScreenGui` collects onto, in pixels. Derived, because a screen gui authors no canvas: its canvas is the viewport.
gui.CanvasTransform | The derived scale and origin mapping a collector's logical canvas into presentation pixels.
gui.Corner | `UICorner`: the radius the parent element's corners are rounded by, resolved against the parent's smaller axis.
gui.DragDetector | `UIDragDetector`: makes the parent element draggable, deciding what a pointer drag does to `Element::Position` and how far it may move.
gui.Element | The base row every `GuiObject` has: position, size, anchor, rotation, draw order and the visibility, clipping and input flags the layout pass reads.
gui.Entry | What makes a `TextBox` editable: the placeholder text and colour, the multi-line and editable flags, and the caret and selection offsets.
gui.FlexItem | `UIFlexItem`, on the flexed child rather than on the layout: how one element grows into or shrinks out of a flexed list's spare room.
gui.Gradient | `UIGradient`: a colour and transparency ramp multiplied into whatever the parent already draws, at an authored angle and size-relative offset.
gui.GridLayout | `UIGridLayout`: places the parent's children in equal cells on a grid, with a cell size, cell padding, fill direction and start corner.
gui.Group | What a `CanvasGroup` composites its subtree with: one colour and one transparency applied to the whole group rather than to each child.
gui.GuiServiceState | `GuiService`'s own state: the selected element, the focused `TextBox`, whether a platform menu covers the game, and whether selection may seed itself.
gui.HandleShape | Where a `HandleAdornment` sits relative to its adornee, as a local `CFrame` and size-relative offset.
gui.BoxHandleShape | The three-dimensional size of a `BoxHandleAdornment`.
gui.SphereHandleShape | The radius of a `SphereHandleAdornment`.
gui.CylinderHandleShape | The outer radius, inner radius, height and arc angle of a `CylinderHandleAdornment`.
gui.LineHandleShape | The length and overlay thickness of a `LineHandleAdornment`.
gui.ConeHandleShape | The height, radius and hollow-base choice of a `ConeHandleAdornment`.
gui.HandlesShape | The face mask drawn by a `Handles` instance.
gui.ArcHandlesShape | The axis mask drawn by an `ArcHandles` instance.
gui.Label | The text a `TextLabel`, `TextButton` or `TextBox` shows: the string, font, size, colour and alignment, with the wrap, scale and rich-text flags.
gui.LabelLocalizationArguments | Named string, number and date values substituted into a localized label message.
gui.LabelPresentation | Optional text presentation metadata: a stable localization key and style class, plus the explicit choice to use the style text colour.
gui.Layer | What every `LayerCollector` shares: display order, whether it is enabled, `ZIndex` behaviour, whether it resets on spawn, and the top-bar inset.
gui.Mask | `UIMask`: enables a rounded rectangle clip around a `GuiObject` and its subtree, with a radius resolved from the element's extent.
gui.ListLayout | `UIListLayout`: stacks the parent's children along one axis, with padding, alignment, sort order, flex behaviour and wrapping.
gui.ModalScope | `UIModalScope`: marks the parent subtree as the active input scope while enabled.
gui.NodeCanvas | The view state of a typed graph editor: its pan, zoom and background grid policy, while graph nodes and links remain ordinary instances beneath it.
gui.NodeCanvasNode | The stable id, node kind, bypass state, title, resize policy and input-port layout of one graph node; links refer to its id rather than its local entity handle.
gui.NodeCanvasNodeStatus | What a graph node's work is doing, drawn over the node by its canvas: the state outline colour, a progress bar and one status line.
gui.NodeCanvasGroup | A named visual grouping of direct graph-node children, with optional edge-fitting or tight-fitting layout and ordinary Frame background colour.
gui.NodeCanvasPort | A stable typed input or output terminal beneath a graph node, with a connection limit, checked before a wire is made and positioned on a requested graph-node edge.
gui.NodeCanvasLink | A persistent, colourable wire between named node ports in one graph, stored with endpoint names rather than entity handles.
gui.NodeCanvasStyle | A node canvas's own look: dot or line grid, its colour and transparency, and the selection colour for nodes with no accent.
gui.NodeCanvasNodeStyle | How a graph node draws itself: accent, title colour, icon, subtitle, footer, badge, corner radius, whether its header shows and whether it is collapsed.
gui.NodeCanvasPortStyle | How a graph port draws: the shape of its dot and the label beside it inside the node.
gui.NodeCanvasLinkStyle | How a graph wire draws beyond colour and width: its route, dashes, port colour blending, the insert button and the value text it carries.
gui.NodeCanvasWaypoint | A point a graph wire is routed through, in the canvas's node coordinates, optionally carrying the wire's value tag.
gui.NodeCanvasWidget | One editable control on a graph node (slider, number, toggle, dropdown, text or colour) with its key, caption, range and value.
gui.Padding | `UIPadding`: space held back inside the parent element on each of its four edges before its children are placed.
gui.PageLayout | `UIPageLayout`: shows one of the parent's children at a time and slides the rest aside, with a tween time, easing curve and circular wrap.
gui.PageMotion | Engine state for a sliding `UIPageLayout`: which pages it is between, when the slide began, and how far along the eased curve it is.
gui.Picture | The image an `ImageLabel` or `ImageButton` shows: the asset name, tint, scale mode, slice and tile settings, and the hover and pressed swaps.
gui.PlayerGuiTemplateOrigin | Stable path from a StarterGui template, used to reconnect a retained local collector when the server replaces its source rows.
gui.PresentationState | The local, derived override sample of an `AnimationPlayback`, rebuilt from the caller's explicit UI timeline and never saved or replicated.
gui.Resolved | Where the layout pass actually put a 2D element: absolute position, size and rotation, the clip rectangle, the drawn text size and the paint order.
gui.ResolvedStyle | Viewer-local result of resolving theme tokens, class rules, interaction state and direct properties.
gui.Scale | `UIScale`: a factor multiplied into the parent's resolved size and text size after layout, so scaling a container does not re-flow its contents.
gui.ScrollMotion | Local overscroll state for a `ScrollingFrame`: how far a drag has pulled the canvas past its end, and the spring returning it after release.
gui.ScrollState | What the layout worked out about a `ScrollingFrame`: the pixel canvas extent, the visible window after any bar inset, and the two thumb rectangles.
gui.Scrolling | What a `ScrollingFrame` authors: the canvas size and position, which axes scroll, and the bars' thickness, colour, images and inset.
gui.Selection | Where a gamepad's selection goes from a `GuiObject` in each direction, which object is drawn over it while selected, and its seeding order.
gui.SelectionOutline | The box a `SelectionBox` or `SelectionSphere` draws: the line thickness, and the filled face's colour and transparency.
gui.SettingsMenuExtensions | Resource: script-authored actions appended to the local escape menu, with stable ids, labels and the callback token dispatched when a player activates one.
gui.SizeLimits | `UISizeConstraint`: clamps the parent element's resolved size between a minimum and a maximum, in pixels.
gui.SpatialCanvas | Where a `SurfaceGui` or `BillboardGui` was resolved to for the display looking at it: its pixel size, world plane, lighting and draw distance.
gui.Stroke | `UIStroke`: an outline drawn around the parent outside its own border, with its own colour, thickness, transparency, join and sizing.
gui.StyleClass | Stable style class names attached to one GUI element for bounded rule matching.
gui.StyleDirect | Authored mask recording which visual properties were explicitly assigned on an element.
gui.Surface | What a `SurfaceGui` adds: the adornee part and which face, how the pixel canvas is sized, its lighting, z-offset and draw distance.
gui.TableLayout | `UITableLayout`: lays the parent's children out as rows and their children as cells, so one column is the same width in every row.
gui.TextCompositionState | Viewer-local input-method candidate text and range for the currently edited `TextBox`.
gui.TextSizeLimits | `UITextSizeConstraint`: clamps the pixel size a scaled label may pick between a floor and a ceiling.
gui.ThemeBinding | Authored reference selecting the UI theme for one collector.
gui.UIStyle | An authored bounded style rule with optional class, interaction state and typed declarations.
gui.UITheme | Authored typed tokens shared by GUI style rules through a collector's theme binding.
gui.Viewport | What a `ViewportFrame` renders into itself: the camera to render from, the frame's own ambient and directional light, and a tint over the result.
gui.VirtualAnchorState | Viewer-local keyed scroll anchor preserved while a virtual page changes.
gui.VirtualCollection | A bounded keyed data page, total item count, extent policy and overscan for one virtual scrolling collection.
gui.VirtualFocusState | Viewer-local stable key and index used to restore focus after virtual row recycling.

playergui.Projection | Per-player runtime state mapping canonical GUI collectors to local copies and tracking character changes and locally destroyed copies until respawn.
playergui.Source | Marks an authoritative GUI source and links it to its viewer-local copy; the mapping is cleared when snapshot data is restored.

script.PortalObservationLog | Resource: bounded rings of portal arrival, input and handoff records, stamped with each subject's trace id. Hooks and the server observation sink read them; the oldest rows are overwritten and counted.
script.PortalPlayerInput | Per-player forwarded input clock and bounded native movement queue. Preserves control timing across route adoption and reports physics-applied input; character replacement invalidates the queue.
script.PortalTransfers | Snapshot state for bounded portal handoffs: host incarnation, pending source fences, destination reservations, authenticated peer receipts and retry ticks. The installed transfer admission system consumes owned simulation messages.
scene.WeatherCompute | Authored world-unit weather controls on a WeatherCompute cloud provider: versioned seed, thermodynamics, wind, progression, sparse quality and optional consumer responses.
scene.WeatherAcceptedDefinition | Canonical accepted weather controls for unfinished ticks; pending desired edits remain on the authored provider.
scene.WeatherClock | Accepted per-provider weather epoch, integer tick, phase and cumulative wind anchor, independent of local world elapsed time.
scene.WeatherClockEstimate | Local-only receipt and RTT estimate for weather display time; saved state resets it and canonical weather clocks remain authoritative.
scene.WeatherClockPublication | Local reliable weather-clock publication generation and heartbeat schedule; pending state covers periodic updates and pause/resume anchors.
scene.WeatherWorldPause | Local world suspension control shared by weather-clock updates.
scene.WeatherClockInbox | Bounded local final-anchor inbox retained until replicated weather providers arrive.
weather.RuntimeState | Persistent authoritative storm charge, hail growth and event sequence driven by canonical weather ticks.
weather.Events | Bounded copied authoritative lightning and hail journal with stable event identity, endpoints and delayed-thunder inputs.
weather.RuntimeCache | Disposable prepared weather arithmetic and changed-input epochs; definitions and timelines remain on their ECS rows.
weather.Listener | Local-only thunder listener cursor and bounded due events derived from accepted lightning observations.
weather.StatefulState | Authoritative full-precision canonical weather solver state with source budgets and forcing history; replicas reconstruct device-local state.
weather.StatefulCheckpoint | Complete versioned canonical stateful-weather checkpoint published at a bounded cadence for save, late join and replay.
weather.GroundQuery | Local host callback for authoritative storm impacts against accepted terrain and collider geometry; reset on load and excluded from replication.
weather.EpochHistory | Saved authoritative named-stream epoch high-water marks that prevent event identity reuse after provider deletion, recreation or renaming; excluded from replication.
weather.StatefulInitializationFailure | Saved authoritative initialization-refusal revision that allows corrective weather edits without publishing an invalid atmosphere or checkpoint; excluded from replication.
scene.OutsideWorld | Tag on an instance that is not `Workspace` or below it. Derived by `SyncWorldMembership` on each host; never authored, saved or replicated.
scene.Unpresented | Tag on an instance that is neither in `Workspace` nor a `ViewportFrame` or inside one: never shown, so nothing animates or skins it. Derived by `SyncWorldMembership` on each host; never authored, saved or replicated.
scene.WorldMembershipMemo | Resource: what `SyncWorldMembership` last compared the tree against. Saves nothing and loads empty, so the first sync after a load walks the tree.
scene.SplitCollisionCell | One cell of a split mesh collider: the owning part, the `EditableMesh` it names and the revision it was cut from. Cells bake on their own, only when a body is near.
scene.SurfaceWetness | Asks the renderer for a UV-space water state over its parent part (film, soak, drops, dry clock), stepped from rain, splashes and wipes with the part's Porosity, Absorb, Bead, DryTime and SoakTime; the Wet and RainDrops layers draw it.
scene.RainSettings | Resource: the side of the camera-centred box the renderer's rain exposure map covers (Workspace.RainExposureExtent).
scene.SurfaceWetnessStrokes | This machine's ring of recent Splash and Wipe calls on a SurfaceWetness, applied once each by serial; never saved or sent.
scene.SurfaceWetnessDrops | The drop list a script last gave a SurfaceWetness with SetDrops, drawn as the RainDrops layer draws its own; never saved or sent.
scene.SurfaceWetnessReading | The SurfaceWetness state as the renderer last read it back: means and a coarse grid for GetWetness; never saved or sent.
scene.ScreenSpaceReflectionSettings | `Lighting.ScreenSpaceReflections`: whether screen-space reflections trace off, at half or at full resolution; a service without one traces none.
scene.Tension | Makes its parent part's drawn mesh report stretch and squash each frame: the attribute channel it writes, what it measures against (rest shape or a pattern attribute), slack, smoothing and memory.
scene.WrinkleMesh | Draws its parent part's mesh split up to three times and solves fine folds where the coarse surface is squashed: fold radius, pre-stretch, bending, wavelength and crest sharpness.
scene.ContactField | `MeshPart.ContactField`: the resolution of the signed distance brick a mesh part presses SkinContacts with instead of its box.
scene.SkinContact | Makes its parent part's skin dent where contactors press it: softness, falloff, rim bulge, recovery, self contact and the pressure and memory channels it writes.
scene.MeshDeformer | Runs a ComputeService graph, named by Program, over its parent part's deformed mesh each frame, in Order with the other deformers.
scene.ContactFieldBrick | A mesh part's baked signed distance brick, keyed by the rest shape and Size it came from. Not saved: baked again on first use.
scene.DeformReadback | When a script last asked for a part's deformed positions and the positions the presenting side last read back. Not saved.
scene.SkinContactState | A SkinContact's contacts as the presenting side last read them back, and the contactors then in touch, for `GetContacts`. Not saved.
scene.SkinContactLog | Resource: contactors that began touching a SkinContact, numbered so every script runtime fires `Touched` once for each. Not saved.

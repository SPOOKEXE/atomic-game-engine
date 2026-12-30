#include <engine/ecs/Components.hpp>
#include <engine/ecs/Schema.hpp>
#include <engine/ecs/TypeDescriptor.hpp>
#include <engine/replication/Defaults.hpp>

#include <algorithm>
#include <string>
#include <vector>

namespace engine::replication {

	namespace {
		// The prefixes a world's shared state lives under.
		//
		// **`scene.` is the game's state and `gui.` is the game's interface**,
		// and the two are one question asked in three dimensions and in two.
		// `physics.` is derived from the shared state every tick and
		// reconstructed on the far side; a module that wants its components on
		// the wire says so rather than inheriting it from a naming convention.
		//
		// **`gui.` joined at v0.15 and that is what makes an authored interface
		// arrive.** A `ScreenGui` crossed as a name and a class with no
		// `gui.Element` on it, so a client held the shape of an interface and
		// none of it - which reads as the server having authored nothing.
		//
		// A script-declared component never needs a prefix or an entry here. The
		// `replicated` tag is what shares it: `Authority::DiscoverSchemas` picks
		// it up, sends the definition by name, and the join snapshot carries it
		// so a sealed client can register it mid-session.
		constexpr std::string_view SHARED_PREFIXES[] = {"scene.", "gui."};

		// The tags that take a row's deltas off the wire, by component. See
		// `ReplicatedComponent::Suppressors` and `DefaultReplicatedComponents`.
		constexpr std::string_view DEFORM_DRAWABLES[] = {
			"scene.ClothLattice",
			"scene.ClothStrand",
			"scene.SoftBody",
			"scene.MeshSoftBody",
			"scene.MeshCloth",
			"scene.SoftTissue",
		};
		constexpr std::string_view DERIVED_POSES[] = {
			"scene.CharacterLimb",
			"scene.ClothLattice",
			"scene.ClothStrand",
			"scene.SoftBody",
			"scene.MeshSoftBody",
			"scene.MeshCloth",
			"scene.SoftTissue",
		};
		constexpr std::string_view TYPED_LABELS[] = {"gui.Entry"};
		// Copied authority weather records are named individually. Derived caches
		// and listener receipt state remain private even though they share a module.
		constexpr std::string_view WEATHER_COMPONENTS[] = {
			"weather.Events", "weather.RuntimeState", "weather.StatefulCheckpoint"
		};
		bool PartOfWeather(std::string_view component) {
			for (const auto named : WEATHER_COMPONENTS)
				if (component == named) return true;
			return false;
		}

		// The authored half of an effect. The particle pool, the slots into it, the
		// ribbon vertices, the points a trail recorded and a decal's fade and stamps
		// are each machine's own.
		constexpr std::string_view EFFECT_COMPONENTS[] = {
			"effects.Beam",
			"effects.Decal",
			"effects.EffectEvent",
			"effects.EffectPlayback",
			"effects.InterfaceEmitter",
			"effects.ParticleEmitter",
			"effects.ParticleMesh",
			"effects.ProjectedDecal",
			"effects.Texture",
			"effects.Trail",
			"effects.VisualEffect"
		};
		bool PartOfAnEffect(std::string_view component) {
			for (const std::string_view named : EFFECT_COMPONENTS)
				if (component == named) return true;
			return false;
		}

		// The authored half of vegetation. The plants, and the log of what happened
		// to them, are each machine's own.
		constexpr std::string_view VEGETATION_COMPONENTS[] = {
			"vegetation.VegetationLayer", "vegetation.VegetationClearings", "vegetation.VegetationSpecies"
		};
		bool PartOfVegetation(std::string_view component) {
			for (const std::string_view named : VEGETATION_COMPONENTS)
				if (component == named) return true;
			return false;
		}

		bool UnderASharedPrefix(std::string_view component) {
			for (const std::string_view prefix : SHARED_PREFIXES) {
				if (component.starts_with(prefix)) {
					return true;
				}
			}
			return false;
		}

		// What an instance *is*, and all three of them named rather than a
		// prefix.
		//
		// **`ecs.` used to be a prefix with one exception written into it, and
		// the exception is how two components went missing.** The rule read
		// "`scene.` or `ecs.Hierarchy`", so `ecs.InstanceName` and
		// `ecs.InstanceClass` crossed in a join snapshot - `Store::Save` carries
		// every component - and never in a delta. An entity the world already
		// held arrived named, an entity created while a client was connected
		// arrived with no name and no class, and nothing said so: a client's own
		// `Player` had four children whose names were empty strings.
		//
		// A prefix cannot fail loudly. This list can: `engine.replication.defaults`
		// walks every registered `ecs.` component and requires each one to be
		// either here or in the exclusions it names, so the next component added
		// to `ecs` is a red test rather than a silence. `AGENTS.md` rule 6.
		//
		// **Once per change, not once per creation, and the difference is the
		// v0.7 bug again.** Saying a name in the `Structure` message that creates
		// the entity would be one reliable copy and nothing per tick after it -
		// but `.Name` is a writable property a script sets whenever it likes, and
		// a fact that crosses only at birth is exactly the shape of the part that
		// was recoloured at runtime and kept its old colour on every client for
		// ever. So they are signed like every other write-once component, which
		// costs a hash of two four-byte columns per tick and **zero bytes on a
		// tick where nothing was renamed**. The recovery walk is what guarantees
		// arrival: a value stays in `Unconfirmed` and is re-offered every tick
		// until the client acknowledges a tick it was in, which is the same
		// promise every other replicated value gets and needs no second one.
		//
		// That is also the answer to what a repeated class name costs. It is
		// text on a wire - `ecs.InstanceClass` crosses as `Classes::Describe`'s
		// name, because a `ClassId` is a registration index and rule 4 forbids
		// one - but it crosses on the tick an instance is created and on no
		// other, so a per-connection string table would be a dictionary
		// negotiated to compress a message that is already only sent once. The
		// steady-state saving would be zero.
		constexpr std::string_view INSTANCE_COMPONENTS[] = {
			"ecs.Hierarchy",
			"ecs.InstanceName",
			"ecs.InstanceClass",
		};

		bool PartOfAnInstance(std::string_view component) {
			for (const std::string_view named : INSTANCE_COMPONENTS) {
				if (component == named) {
					return true;
				}
			}
			return false;
		}

		// What a script *is*, named rather than taken by prefix - and the one it
		// leaves out is the reason why.
		//
		// **`script.SourceCache` must never be here.** It is a world resource:
		// one table of every program the world holds, keyed by path, with no
		// entity to hang it on. Interest filters entities, so a resource can
		// only cross whole - and whole means `ServerScriptService`'s programs on
		// every client, which is the leak `scene::VisibleToClients` was added to
		// close for the instances themselves. `script.Program` is the row that
		// crosses instead: it sits on the instance, so it is hidden by exactly
		// the rule that hides the instance, and `script::MirrorSourcePrograms`
		// never writes one for a `Script`.
		//
		// A prefix could not have said that, and the suite is what keeps it
		// true: `engine.replication.defaults` walks every registered `script.`
		// component and requires each to be classified here or named in the
		// exclusions it carries.
		constexpr std::string_view SCRIPT_COMPONENTS[] = {
			"script.LuaSourceContainer",
			"script.JavaScriptSourceContainer",
			"script.CodeSourceContainerSelector",
			"script.Disabled",
			"script.Program",
		};

		bool PartOfAScript(std::string_view component) {
			for (const std::string_view named : SCRIPT_COMPONENTS) {
				if (component == named) {
					return true;
				}
			}
			return false;
		}

		// The two written by a system every tick, so the dirty bits already
		// know.
		//
		// Hashing either would be a pass over the world to learn what was free.
		// Everything else is written once by a script and then never - observing
		// those buys a dirty column paid every tick and read never, and *not*
		// signing them is the v0.7 bug where a part recoloured at runtime kept
		// its old colour on every client for ever.
		//
		// **Tried widening this to everything a grep for `SetComponent`/`Set<T>`
		// found no write site for, at v0.18, and reverted it the same day.**
		// `scene.Visual` and `scene.Bounds` passed that search and are exactly
		// as write-once as `scene.Transform` looked from the same angle - and
		// `mono.unified_tests/tests/Harness.cpp` still failed five cases,
		// because a real system reaches both through `Store::EachBatch<T>`,
		// which hands out raw column pointers and sets no bit *by design*
		// (`GetMutable<T>` does mark) - the cost that path exists to avoid is exactly the
		// per-row check `Observed` would add back. A grep across call sites
		// cannot rule that out for a component it has not been told is safe;
		// only a system's own author can say a component is never reached that
		// way, and none of the ten beyond `Transform` and `Motion` have made
		// that claim. `Authority::Resign`'s profile against
		// `examples/ReplicationStress.luau` found the two functions above
		// costing roughly 3% of the tick each at twenty thousand carriers - real
		// and worth reducing, but not by guessing a component's write path from
		// outside the module that owns it.
		bool WrittenEveryTick(std::string_view component) {
			return component == "scene.Transform" || component == "scene.Motion" ||
				   component == "scene.WeatherClock" || component == "weather.RuntimeState";
		}
	}

	// The components a signature cannot cover, because a signature hashes the
	// object representation.
	//
	// **A `std::string` is a pointer in its object representation, so
	// hashing one answers about the allocation and not about the text.**
	// Two boxes holding the same words hash differently, one box hashes
	// differently after a reallocation that did not change a character, and
	// - the failure that matters - text edited in place inside a capacity
	// that did not move hashes the *same*. `Authority::Resign` refuses a
	// non-trivial type outright and says to observe it instead; these are
	// the ones that took it up on that.
	//
	// **What `Observed` costs is a dirty bit per row and nothing per tick**,
	// which is the opposite trade from `Signature` and the right one here:
	// a label's text and a script's program are written by an author and
	// then left alone for the life of the world, so the bit is set on the
	// tick somebody wrote and never again. A signature over
	// `script.Program` would be a hash of every kilobyte of Luau in the
	// world, sixty times a second, to learn that nobody had touched it.
	//
	// `Authority::Survey` is what turns the observation on, so declaring one
	// here is the whole of the wiring.
	bool CannotBeSigned(std::string_view component) {
		// **`scene.EditableMesh` joins this list for the same reason as
		// the three above it, arriving at a different scale.** Five
		// `std::vector`s are five pointers in the object representation
		// a signature would hash - it would answer about the allocation
		// and never about a vertex actually moving. `Observed` is exactly
		// right here rather than merely convenient: every mutator in
		// `scene/EditableMesh.hpp` reaches the row through `Store::
		// GetMutable`, which marks the dirty bit for free - there is no
		// `EachBatch` or raw-pointer door for this type the way there is
		// for `Visual` and `Bounds`, so there is no hole `Observed`
		// leaves open for it.
		//
		// **`scene.TextContent` and `scene.ShaderSource` were dropped for eight
		// versions and nothing said so, which is the failure this list is the
		// cure for rather than an instance of.** The node-canvas records have the
		// same shape: hand-written `Write`/`Read` pairs expressly so authored
		// text can cross, but a `Trivial` gate cannot distinguish it from an
		// opaque allocation. Observation is the declared safe path.
		//
		// `gui.VirtualCollection` carries page vectors and is updated by its
		// source provider. Its declared maximum page size lets an oversized row
		// use the chunked overlay path, while observation avoids hashing vector
		// addresses instead of the authored records.
		// Label arguments and bindings also own bounded strings. They are
		// authored rows, so excluding them would make localized labels and
		// binding declarations disappear from replicas.
		// GPU particle fields own bounded spawn samples. Their codec carries
		// authored emitter data; observation avoids hashing vector addresses.
		//
		// They are the same shape as `script.Program` one row up: an author
		// writes the text and then leaves it alone for the life of the world, so
		// the dirty bit is set on the tick somebody wrote and never again.
		// `gui.NodeCanvasNodeStatus` carries a node's status line and is written
		// when a graph run changes it, so its dirty bit is set per change too.
		// An `AnimationBuffer` is a clip's bytes and a track layer its bone mask;
		// without them a client holds the `Animation` and samples nothing.
		// The node canvas style rows and widgets are authored text in the same
		// way; a link's value text changes once per run that changes it.
		return component == "gui.Label" || component == "gui.LabelLocalizationArguments" ||
			   component == "gui.LabelShaping" || component == "gui.Entry" || component == "gui.Binding" ||
			   component == "gui.NodeCanvasNode" || component == "gui.NodeCanvasNodeStatus" ||
			   component == "gui.NodeCanvasGroup" || component == "gui.NodeCanvasNodeStyle" ||
			   component == "gui.NodeCanvasPortStyle" || component == "gui.NodeCanvasLinkStyle" ||
			   component == "gui.NodeCanvasWidget" || component == "gui.VirtualCollection" ||
			   component == "script.Program" || component == "scene.AnimationBuffer" ||
			   component == "scene.AnimationTrackLayer" || component == "scene.MorphWeights" ||
			   component == "scene.MorphTargets" || component == "scene.FaceController" ||
			   component == "scene.FacePoses" || component == "scene.FaceSpeech" ||
			   component == "scene.FootLockController" || component == "scene.EditableMesh" ||
			   component == "scene.EditableImage" || component == "scene.TextContent" ||
			   component == "scene.ShaderSource" || component == "scene.ImageGraph" ||
			   component == "scene.LocalizationSource" || component == "scene.GpuParticleField" ||
			   component == "scene.SurfaceMasks" || component == "scene.GpuBodyField" ||
			   component == "scene.InstanceGroup" || component == "scene.TerrainRoad" ||
			   component == "scene.FoliageField" || component == "scene.TerrainRegion" ||
			   component == "scene.WeatherAcceptedDefinition" || component == "weather.Events" ||
			   component == "weather.StatefulCheckpoint" || PartOfVegetation(component);
	}

	bool LocalToTheClient(std::string_view component) {
		// Monotonic receipt times and visual slew debt belong to the receiving machine.
		if (component == "scene.WeatherClockEstimate" || component == "scene.WeatherClockPublication" ||
			component == "scene.WeatherClockInbox" || component == "scene.WeatherWorldPause" ||
			component == "weather.RuntimeCache" || component == "weather.Listener" ||
			component == "weather.GroundQuery" || component == "weather.StatefulState" ||
			component == "weather.StatefulInitializationFailure" || component == "weather.EpochHistory")
			return true;
		if (component == "ecs.ClientLocal" || component == "ecs.InstanceProjection" ||
			component == "ecs.MembershipJournal")
			return true;
		// What this machine hears and has reported of its sounds.
		if (component == "scene.SoundProgress" || component == "scene.LocalSound" ||
			component == "scene.LocalSoundGroup" || component == "scene.SoundSpot" ||
			component == "scene.SoundLengths" || component == "scene.SoundEvents")
			return true;
		// What this machine shows in place of a cell it has not loaded.
		if (component == "scene.LocalReveal") return true;
		// What this machine's own views must forget.
		if (component == "scene.PlacementCut") return true;
		// How far this machine has got with loading a streaming cell.
		if (component == "scene.CellResidency") return true;
		// And what its own scripts asked of that and have been told.
		if (component == "scene.StreamingLeases" || component == "scene.StreamingEvents") return true;
		// Which cells the authority simulates is its own business.
		if (component == "scene.Suspended" || component == "scene.CellActivities" ||
			component == "scene.SimulatedSubtrees")
			return true;
		// So is what it holds until a planet has its map.
		if (component == "scene.AwaitsGround") return true;
		// And so is which shard of a distributed world it runs.
		if (component == "scene.WorldShard") return true;
		// The token is a secret between the hosts and one client.
		if (component == "scene.ShardPassenger") return true;
		// Which shard makes a character is nothing a client can see.
		if (component == "scene.ShardBirth") return true;
		// To a client an instance is one instance, whichever shard has the real one.
		if (component == "scene.ShardGhost" || component == "scene.ShardGuest") return true;
		// Each machine finds out for itself who is in which region.
		if (component == "scene.RegionVisits") return true;
		// A fit box belongs to the machine moving the mesh's vertices.
		if (component == "scene.EditableMeshFit") return true;
		// What a machine's own scripts posed and welded on the rigs it draws.
		if (component == "scene.ScriptedPoses" || component == "scene.LocalWeldOffsets") return true;
		// Generated plants are built from the replicated recipe by each machine that draws.
		if (component == "scene.FoliageBuilt") return true;
		// Each machine sees for itself who walks through them.
		if (component == "scene.TrampleMemory") return true;
		// A pose library and a retarget profile are searched and baked with where
		// they are, and what a track plays is what crosses. The rest is worked
		// out again by each machine that draws.
		if (component == "scene.MotionDatabase" || component == "scene.RetargetProfile" ||
			component == "scene.MotionMatcherState" || component == "scene.AnimatorSamples" ||
			component == "scene.MorphPoses" || component == "scene.FaceBlends" ||
			component == "scene.FootLocks" || component == "game.MotionLibraries")
			return true;
		// And so is the ground gathered from the regions, what is kept to make it solid, and
		// its rivers. A pack of edits is one no client is near.
		if (component == "scene.TerrainGathered" || component == "scene.TerrainHeights" ||
			component == "scene.TerrainRivers" || component == "scene.TerrainPack")
			return true;
		// Each machine keeps its own lists of its own colliders.
		if (component == "scene.ShapedColliders") return true;
		// What a machine derives for itself, every other machine derives too.
		if (component == "scene.HostDerived" || component == "vegetation.VegetationRow") return true;
		// **The client makes its own main camera, and the component that says
		// *which* camera that is, is the one to keep local.** `ActiveCamera`
		// names the live one and `client::AimReplicaViewer` mints a predicted
		// camera and points it there - a replica may not mint an authoritative
		// entity - so a replicated `ActiveCamera` would be a second answer to
		// which eye the world is seen through, and the two would fight every
		// frame. `LocalMoveIntent` and `RenderPose` are this machine's own
		// request and drawn root.
		//
		// **`scene.Camera` itself must cross, and that is not a hedge.** It is a
		// *lens*, not a viewpoint: a `SurfaceCamera` carries one, so a mirror
		// with no replicated `Camera` cannot be aimed at all -
		// `AimSurfaceCameras` finds nothing, the pane samples nothing, and the
		// mirror is a flat grey rectangle on every client. That is not
		// hypothetical: excluding it broke `studio.playlink`'s "a mirror arrives
		// on the client whole", which is the case that exists to catch exactly
		// this. An authored `Camera` instance is scene content like any other.
		if (component == "scene.ActiveCamera" || component == "scene.ViewportPoints" ||
			component == "scene.LocalMoveIntent" || component == "scene.RenderPose") {
			return true;
		}

		// A client's own input, device and identity. Sending the server's copy
		// would tell every client what some other machine is pressing.
		if (component == "scene.InputState" || component == "scene.ControllerState" ||
			component == "scene.TouchState" || component == "scene.LocalPlayer" ||
			component == "scene.DeviceProfile" || component == "scene.HeadsetState" ||
			component == "inputactions.WorldActions") {
			return true;
		}

		// What this machine's scripts hold down, and the devices its own scripts
		// and bridge feed or replay. The owners are runtimes of this process, and
		// a server's copy would press keys on every client.
		if (component == "scene.AutomationState" || component == "scene.VirtualDeviceRegistry" ||
			component == "scene.VirtualDevicePlayback") {
			return true;
		}

		// Which language somebody reads in: a viewer's own choice, and what their
		// client told the server about it. Nobody else is told either.
		if (component == "scene.LocalizationViewer" || component == "scene.PlayerLocale") {
			return true;
		}

		// **The authority's bookkeeping about a life that has not started yet.**
		// `scene.PlayerRespawn` is a deadline `scene::UpdateRespawns` computes
		// and only the authority runs that pass, so a replicated one is a row a
		// client can do nothing with - and it is added and removed on every
		// death and spawn, which is an archetype move and a structural message
		// per respawn per player for a number nobody reads.
		//
		// `scene.PlayersService` and `scene.PlayerIdentity` are deliberately not
		// here: `MaxPlayers`, `UserId` and `DisplayName` are what a game's own
		// interface shows, and Roblox puts all three on the client too.
		//
		// **`scene.CharacterChanges` is a *queue*, and the whole of it is
		// per-machine.** Each side records its own transitions and drains them
		// into its own VM - a client learns it has a character by receiving
		// `PlayerCharacters` and rebuilding the link locally - so shipping the
		// authority's list would fire every client's `CharacterAdded` twice, once
		// for its own record and once for a copy of somebody else's.
		if (component == "scene.PlayerRespawn" || component == "scene.CharacterChanges") {
			return true;
		}

		// **Intent is input, and input travels as a message.** A client sends
		// `game::MoveInput` and the authority writes the row under the player's
		// lease, so a replicated row would be a second, later copy of what the
		// client already said - and the lease inside it is the authority's.
		if (component == "scene.CharacterIntent" || component == "scene.VehicleIntent") {
			return true;
		}

		// How a viewer blends between a clip and a limp body. The bodies cross and
		// each viewer poses from them.
		if (component == "scene.RagdollPose") {
			return true;
		}

		// What physics found a wheel doing, rewritten every step. The wheel's own
		// transform is what a client draws.
		if (component == "scene.WheelState") {
			return true;
		}

		// **The tier is the authority's scheduling, and it moves every step.**
		// `LastStepTick` changes on each stepped tick, so a replicated row would
		// be a delta per character per tick; a client picks its own pose cadence
		// from its camera (`scene::CharacterPoseCadence`).
		if (component == "scene.CharacterFidelity") {
			return true;
		}

		// **A statement about hosting, not about what the world looks like.**
		// `scene.AwakeWorld` is how a game tells its host that a world with
		// nobody in it still has to tick - NPCs, an economy, a round timer. A
		// client neither needs it nor has any business setting it, and a
		// replicated one would be a client asking a server to keep a machine
		// running.
		if (component == "scene.AwakeWorld") {
			return true;
		}

		// **A wet surface's runtime state, kept by each machine.** The strokes
		// ring, the scripted drops and the reading are written by this machine's
		// own `Splash`, `Wipe`, `SetDrops` and wetness sampling, and their
		// serialisers write nothing ("never saved and never sent"). The strokes
		// ring is 900 bytes, more than a delta message holds, so treating it as
		// shared logged a refusal on every change.
		if (component == "scene.SurfaceWetnessStrokes" || component == "scene.SurfaceWetnessDrops" ||
			component == "scene.SurfaceWetnessReading") {
			return true;
		}

		// What the authority's water step still owes a lake. A client reads the
		// `Level` it is paid into.
		if (component == "scene.WaterLedger") {
			return true;
		}

		// **Derived every frame on whichever machine draws.** A previous
		// transform is what interpolation is measured from and the client builds
		// its own in `replication::SnapshotBuffer`; the render gate is computed
		// by the client's own presentation pass. Sending either is paying wire
		// for something the far side is about to overwrite.
		//
		// **`scene.RenderedSignature` is the memo behind the second of them, and
		// sending it is wrong rather than merely wasteful.** The stamp means
		// "the walk has already been run against a tree that folds to this", and
		// that is a claim about the machine holding it. A client handed the
		// authority's stamp has had no walk run against its own tree at all, so
		// the first `SyncRendered` matches, skips, and leaves `scene.Rendered`
		// as whatever arrived. The symptom is one frame drawn wrong with nothing
		// in the frame to explain it - which is exactly the bug the component's
		// own serialisation refuses to persist for, at
		// `scene/Registration.cpp`'s `WriteRenderedSignatures`. The wire was the
		// second door into that room and it was open.
		if (component == "scene.PreviousTransform" || component == "scene.Rendered" ||
			component == "scene.RenderedSignature" || component == "scene.TicksSincePose") {
			return true;
		}

		// The world-membership markers and their memo, for the same two reasons:
		// every host derives its own from its own tree, and an arriving memo
		// would let the first `SyncWorldMembership` skip a walk it owes.
		if (component == "scene.OutsideWorld" || component == "scene.InsideWorld" ||
			component == "scene.Unpresented" || component == "scene.WorldMembershipMemo" ||
			component == "scene.PhysicsRoot" || component == "scene.PhysicsRootMember" ||
			component == "scene.SplitCollisionCell") {
			return true;
		}

		// **This viewer's record of which crossings it has already corrected
		// for, and the authority's copy of it defeats the correction.**
		//
		// `scene::SnapPortalTransit` collapses the interpolation onto where a
		// body arrived, once per crossing, and knows which crossings are done
		// from this row - it writes the serial after it snaps. The authority
		// runs the same pass and writes the same serial, so a replicated row
		// arrives on the client in the very snapshot that carries the crossing
		// it describes. The client's own pass then finds
		// `seen->Serial == went.Serial` on its first look and returns without
		// snapping, and the body interpolates from the room it left to the room
		// it arrived in - a smear across however far apart the two panes are.
		//
		// `scene.PortalTransit` itself is a fact about the body and stays
		// shared: it is what tells a client a crossing happened at all.
		if (component == "scene.PortalTransitSeen") {
			return true;
		}

		// **A fact about this viewer's own camera, not about the part.**
		// `scene::LocalTransparency` exists so a poppercam can thin out
		// whatever stands between the eye and its subject on *this* machine
		// without editing `Visual::Transparency`, which every other client
		// draws by. Replicating it would put one viewer's occlusion fade on
		// every screen, which is the exact bug the split between the two
		// fields exists to prevent - see the component's own header.
		if (component == "scene.LocalTransparency") {
			return true;
		}

		// **The same argument as `scene.Camera`'s, arriving one step further
		// on.** A `SurfaceCamera` crosses because it is authored scene content;
		// the *frustum fitted to its pane* does not, because that fit is made
		// from where the local eye is standing. The authority's answer is
		// correct for the authority's camera and wrong for every client
		// watching - which is the rule `client/Replicated.hpp` states for the
		// placement, and a lens is the placement's other half.
		//
		// Both ends run `AimSurfaceCameras` and recompute it, so what crosses is
		// the mirror and never the aim. Replicating it would pay wire to send
		// every client a frustum aimed at somebody else's eye, which the
		// receiver then overwrites - wrong *and* wasteful, and wrong in a way
		// that would only show on a second machine.
		//
		// `scene.Wormhole` is deliberately not here: its pairing, shape and
		// throat are authored, and an observer's lens and cubes are rebuilt
		// from them on every client rather than sent.
		if (component == "scene.SurfaceLens") {
			return true;
		}

		// Which `GravityController` reaches a body is worked out on each machine from the tree,
		// which crosses.
		if (component == "scene.OwnGravity") {
			return true;
		}

		// **The rule the interface set turns on: what the authority decided
		// crosses, what this machine's display, pointer or keyboard decided does
		// not.**
		//
		// A `TextLabel`'s words, colour and rectangle are authored - a server
		// wrote them and every client should read the same thing. Where that
		// rectangle *lands* is not: `gui.Resolved` is what `gui::Layout`
		// computes from the local window's size, so a replicated one would be
		// the server's answer for the server's display, overwritten by the next
		// layout pass on every client that has a different one. `scene.Rendered`
		// and `scene.PreviousTransform` are excluded one section up for exactly
		// this reason.
		//
		// `gui.SpatialCanvas` is the same fact for a surface: it is fitted by
		// whoever holds a camera, which is the machine looking.
		//
		// **`gui.GuiServiceState` is the sharpest of the three, because sending
		// it would be wrong rather than merely wasteful.** It holds
		// `FocusedTextBox` - which box *this* person is typing into - and there
		// is one row of it per world. Two clients typing into two boxes would be
		// two clients writing one row, and the authority would hand each of them
		// back the other's answer. A client's own keyboard is its own, exactly
		// as `scene.InputState` is.
		//
		// **`gui.ScrollState` is `gui.Resolved`'s case restated for one class.**
		// It is the pixel canvas, the visible window and the two thumb
		// rectangles a `ScrollingFrame` worked out - all of them derived from an
		// `AbsoluteSize` that is this display's. What an author wrote is
		// `gui.Scrolling`, and that crosses.
		// **`gui.PageMotion` and `gui.ScrollMotion` are the sharpest of the
		// set, because what they hold is a *clock reading*.** Every other row
		// here is local because it is recomputed from what was sent; these two
		// are local because the number in them means nothing anywhere else. A
		// client handed the authority's `StartedAt` would evaluate a tween
		// against that machine's uptime and slide from an arbitrary place, or
		// not slide at all. What crosses is `PageLayout::CurrentPage` and
		// `Scrolling::CanvasPosition` - the destination - and each end animates
		// to it on its own clock, which is also what makes a laggy client
		// arrive rather than stutter.
		// **`gui.Canvas` is `gui.Resolved` written three lines earlier, and it
		// crossed for four versions while its twin did not.** `gui::Layout`
		// sets both on the same collector in the same block - the canvas
		// rectangle, and then `Resolved::AbsolutePosition` and
		// `::AbsoluteSize` taken straight off it - and neither holds an
		// authored field: a collector's canvas is the local viewport, which is
		// a fact about this display. `Components.hpp` says so of `Canvas` in
		// its own words, "holds the resolved rectangle rather than any authored
		// field". Only the exclusion was missing, so the authority's screen
		// rectangle crossed to every client and was overwritten by that
		// client's next layout pass.
		// Composition, binding output, virtual focus, presentation, and resolved
		// style are also viewer-local answers. Their authored inputs cross in
		// separate rows, while these values depend on this viewer and frame.
		if (component == "gui.Canvas" || component == "gui.CanvasTransform" || component == "gui.Resolved" ||
			component == "gui.SpatialCanvas" || component == "gui.GuiServiceState" ||
			component == "gui.ScrollState" || component == "gui.PageMotion" ||
			component == "gui.ScrollMotion" || component == "gui.SettingsMenuExtensions" ||
			component == "gui.TextCompositionState" || component == "gui.BindingOutput" ||
			component == "gui.BindingDependency" || component == "gui.VirtualFocusState" ||
			component == "gui.VirtualAnchorState" || component == "gui.PresentationState" ||
			component == "gui.ResolvedStyle" || component == "gui.PointerInteraction" ||
			component == "gui.LoadedImages" || component == "gui.VideoPlayback" ||
			component == "gui.VideoEvents" || component == "gui.LocalizationCache" ||
			component == "gui.LayoutMemory" || component == "gui.ScreenAreas") {
			return true;
		}

		// A retained host callback belongs to one VM and may only run on the
		// authority. A replica cannot reconstruct it from bytes, nor should it
		// receive the server's teleport policy.
		if (component == "script.TeleportRequestHandler") {
			return true;
		}

		// Marked as not outliving the run that made it, so replicating it would
		// be shipping a thing whose whole point is that it is not kept.
		return component == "scene.Transient";
	}

	std::span<const ReplicatedComponent> DefaultReplicatedComponents() {
		// **Built on first use rather than at static-initialisation time**,
		// because it walks the component registry and that registry is filled by
		// `RegisterSceneComponents` during start-up. A table built before that
		// would be empty and nothing would say so.
		static const std::vector<ReplicatedComponent> table = [] {
			std::vector<ReplicatedComponent> found;

			for (size_t index = 0; index < ecs::Components::Count(); index++) {
				if (ecs::Schemas::Of(ecs::ComponentId{static_cast<uint32_t>(index)}) != nullptr) continue;
				const ecs::TypeDescriptor &type =
					ecs::Components::Describe(ecs::ComponentId{static_cast<uint32_t>(index)});

				const std::string_view name = type.Name.Text();
				// Attributes are selected by visible owner. Workspace surface budgets
				// have no owning entity, so their two values cross as world resources.
				// `world.ServerClock` is the authority's Unix time, which a replica's
				// `os.time()` and `Workspace:GetServerTimeNow()` read. `scene.Gravity`
				// is what a client predicts its own character's fall with, and
				// `scene.CharacterFidelitySettings` the distances it picks its pose
				// cadence by. `scene.CollisionGroups` names the layer bits every
				// replicated collider carries, and `scene.SurfaceTable` is what a
				// client predicts a contact with. `scene.TagTable` names the bits
				// of every replicated `Tags` mask. `world.WorldOrigin` is what every
				// `Transform` is relative to. `scene.FallHeight` is where a client
				// removes the bodies it made itself. `scene.SurfaceMaskTable` is the
				// colour each painted mask is shown in. `scene.TrampleCalls` is where scripts pressed
				// plants down, and `scene.GlobalWind` the wind that bends them.
				const bool resource = name == "ecs.AttributeTable" || name == "scene.SurfaceBounces" ||
									  name == "scene.SurfaceLimit" || name == "world.ServerClock" ||
									  name == "scene.Gravity" || name == "scene.CharacterFidelitySettings" ||
									  name == "scene.CollisionGroups" || name == "scene.SurfaceTable" ||
									  name == "scene.TagTable" || name == "world.WorldOrigin" ||
									  name == "scene.FallHeight" || name == "scene.SurfaceMaskTable" ||
									  name == "scene.TrampleCalls" || name == "scene.GlobalWind";
				const bool shared = resource || UnderASharedPrefix(name) || PartOfAnInstance(name) ||
									PartOfAScript(name) || PartOfWeather(name) || PartOfAnEffect(name) ||
									PartOfVegetation(name);
				if (!shared || LocalToTheClient(name)) {
					continue;
				}

				// **A type with no serialisation cannot cross and is skipped
				// rather than declared.** Declaring one would have the authority
				// refuse it per tick - a component that looks replicated,
				// reports nothing and costs a check for ever.
				//
				// **A *tag* is not that, and reading it as one kept
				// `script.Disabled` off the wire.** `Serialisable` is false for
				// an empty struct because there are no bytes to write, not
				// because there is no way to say it - and `WriteComponents` has
				// always handled a zero-sized component by naming the entity and
				// writing nothing, which is the same test `BuildComponents`
				// applies one layer down. A script the author disabled must not
				// run on a client either.
				//
				// Taking a tag off crosses as a removal, like any component's.
				if (type.Size > 0 && !type.Serialisable) {
					continue;
				}

				// **A type that is not trivially copyable cannot be *signed*,
				// so it crosses only if somebody decided it should be
				// observed.** `Authority::Resign` warns and declines one, so
				// declaring an unnamed non-trivial component is a warning per
				// host per run describing a component nobody meant to send: the
				// catalogues are the case - `scene.TextureCatalogue` and its two
				// siblings are resources holding maps, they hang off no entity,
				// and they arrived here only because they share the prefix.
				//
				// Which is a decision per component rather than something a
				// prefix can infer - and `CannotBeSigned` is where the three
				// that have been made are written down, one line from the
				// argument for each.
				// An effect can be signed and is observed all the same: its row is
				// the widest there is and is written about once, so hashing every
				// emitter every tick would learn nothing.
				const bool observed =
					resource || WrittenEveryTick(name) || CannotBeSigned(name) || PartOfAnEffect(name);
				if (!type.Trivial && !observed) {
					continue;
				}

				// **A limb's transform is derived on whichever machine draws**, so
				// sending it every tick spends wire on a row `scene::PoseCharacters`
				// overwrites the moment it lands: five extra rows per character per
				// tick, each a ten-byte quantised `CFrame`, against roughly ten
				// bytes for the root alone.
				//
				// `scene.CharacterLimb` is the tag because it already means exactly
				// this - an entity carrying one *is* an entity whose frame is a
				// product of its root and its rest offset. Nothing new had to be
				// declared, which is also why this needed no second consumer to
				// check the idea against: the second consumer would have wanted the
				// same tag it already has.
				//
				// The offsets still cross, because `scene.CharacterLimb` is itself
				// replicated and is not what this filters. Only `scene.Transform`
				// rows for those entities stop, and only as deltas - the baseline a
				// newly admitted client receives still carries one copy, so its
				// first frame is right before any derivation has run. `D00115`.
				//
				// **`gui.Label` is the second row on that mechanism, and it is
				// there for a person rather than for a budget.** The text of a
				// `TextBox` is what somebody is typing: `gui::Type` writes
				// `Label::Text` in the replica as they type, so the two ends are
				// *meant* to disagree - and an authority that went on offering its
				// own copy would wipe a half-typed word, either through a delta or
				// through an audit reporting the box as divergent and repairing it
				// back. `gui.Entry` is the tag because a `TextBox` is the only class
				// that carries one, which is the same "it already means exactly
				// this" the limb tag is chosen for.
				//
				// The baseline still carries one copy, so an authored placeholder
				// or default text arrives; what stops is the per-tick repeat, and
				// what it costs is that a script writing `TextBox.Text` after a
				// client has joined does not reach that client. That is the honest
				// half of the trade and it is the same one Roblox makes from the
				// other side, where the server's write lands on top of whatever
				// somebody had typed.
				//
				// **A cloth, strand or soft body is the third, and all three of
				// its rows there are drawing.** Its `Transform`, `Bounds` and
				// `EditableMesh` are written only by its deform system, and only
				// on a machine that presents: a server never writes them, and a
				// client writes its own over whatever arrived before it draws. A
				// Studio Play server that a panel shows presents too, and sent
				// each mesh as an oversized overlay every tick: ClothBench's link
				// carried 620 KB a tick that its client wrote over. The class's
				// own component is the tag, as `CharacterLimb` is for a limb. An
				// `EditableMesh` a soft body deforms in place is not one of these:
				// it is the author's mesh, and an edit of it must still cross.
				// What keeps its pictures off is its content key
				// (`scene::EditableMeshContentKey`).
				const std::span<const std::string_view> suppressors =
					name == "scene.Transform" ? std::span<const std::string_view>(DERIVED_POSES)
					: name == "scene.Bounds" || name == "scene.EditableMesh"
						? std::span<const std::string_view>(DEFORM_DRAWABLES)
					: name == "gui.Label" ? std::span<const std::string_view>(TYPED_LABELS)
										  : std::span<const std::string_view>();

				found.push_back(
					ReplicatedComponent{
						name,
						observed ? ChangeDetection::Observed : ChangeDetection::Signature,
						resource,
						suppressors,
					}
				);
			}
			// What an instance is goes first. A new entity's first values cross
			// one component at a time in this order, and a part with every
			// surface but no name or parent is not yet an instance a script can
			// find.
			std::stable_partition(found.begin(), found.end(), [](const ReplicatedComponent &component) {
				return PartOfAnInstance(component.Name);
			});
			return found;
		}();
		return table;
	}
}

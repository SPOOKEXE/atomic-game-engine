#pragma once

// What a game file is.
//
// **A game is a universe and every world in it.** v0.7's roadmap line says the
// save file for a game contains the universe plus all subworlds, and that
// sentence is this module: `world::Universe` is the container and a world is a
// scene. A compact `.agame` carries the lot in one document. An `.auniverse`
// manifest keeps the same authored data while referring to standalone
// `.aworld` documents, so a large project can review and merge its worlds
// independently without inventing a second world schema.
//
// **Text, and specifically XML, for a reason that is not taste.**
// `world::Universe::Save` already writes a binary snapshot and keeps working;
// this is a different job. A snapshot is a running universe frozen mid-tick,
// including entity ids, tick counters and bus state - restoring one into a
// different build is not promised and never was. A game file is *authored
// content*: it has to survive an engine version, be reviewable in a diff, be
// mergeable by two people, and be repairable by hand when something goes wrong.
// Those are text's properties, and they are worth the bytes.
//
// **Which means nothing here writes an entity id.** Instances carry a
// document-local `id` attribute used only to resolve references within the same
// file, exactly as `.rbxlx` does - rule 4, arriving at a save format: a name
// crosses and a number does not.
//
// **Properties equal to their class default are not written.** A `Part` exposes
// fifteen properties and a scene sets three of them; writing all fifteen turns
// a readable file into a wall and a one-property change into a diff nobody can
// read. The consequence is stated rather than hidden: a file written by one
// build and loaded by a later one picks up that build's defaults for anything
// it did not name. That is the behaviour you want - a default that improves
// should improve existing content - and it is the same choice Roblox made.
//
// @tier L10 · shared

#include <engine/core/Name.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/game/Xml.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/script/Debugger.hpp>
#include <engine/world/Universe.hpp>
#include <engine/world/World.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace engine::script {
	class Runtime;
	struct RuntimeLimits;
}

namespace engine::game {

	// Coarse preparation stages reported while a world is built off-thread.
	//
	// @since v0.22
	enum class WorldImportPhase : uint8_t {
		// Reading bytes from the selected file.
		Read,
		// Decoding and validating the XML document.
		Decode,
		// Building the standalone ECS contents.
		Build,
		// Putting back the cells a partitioned document left in bundles.
		Cells,
		// Encoding transferable snapshot bytes.
		Encode,
		// Restoring the prepared bytes into the destination universe.
		Commit,
	};

	// A world prepared away from its destination universe.
	//
	// Only settings and bytes cross the thread boundary. Committing creates the
	// destination world on its owning thread and restores this snapshot into it.
	//
	// @since v0.22
	struct PreparedWorldImport {
		// Authored world settings decoded from the document.
		world::WorldSettings Settings;
		// Portable ECS snapshot built from the document.
		std::vector<std::byte> Snapshot;
	};

	// Receives the current preparation phase and phase-local fraction.
	using WorldImportProgress = std::function<void(WorldImportPhase, float)>;

	// The format this build writes and accepts.
	//
	// A number in the file rather than a guess from its shape. A reader that
	// inferred the version from which elements were present would accept a
	// truncated file from the future as an old one.
	//
	// **2 moved a world's settings into a `<WorldProperties>` element.** They
	// were attributes on `<World>` in format 1, which put three tunables and
	// the world's identity on one line and left nowhere for a fourth to go
	// without making that line longer. `<Universe>` was already an element for
	// exactly this reason; this is the per-world half of the same shape.
	//
	// **Format 1 still reads.** The settings are looked for in the child and
	// fall back to the attributes, so a file written before this change loads
	// with its own numbers rather than with the defaults - a migration that
	// silently substituted 60 for somebody's 30 would be worse than a refusal.
	//
	// **3 adds one universe-level rendering profile library and a selected
	// profile name to each world's properties.** The graph text remains graph's
	// own format and is embedded once, so adding a second world does not copy
	// every render node.
	inline constexpr uint32_t FORMAT_VERSION = 3;

	// The format of a world document whose baked cells were left out. See
	// `CellBake.hpp`.
	inline constexpr uint32_t PARTITIONED_FORMAT_VERSION = 4;

	// The extension a whole game takes.
	inline constexpr std::string_view GAME_EXTENSION = ".agame";

	// The extension a multi-file universe manifest takes.
	inline constexpr std::string_view UNIVERSE_EXTENSION = ".auniverse";

	// The extension one exported world takes.
	//
	// **A different extension from a whole game, because they are different
	// documents and confusing them is a lost afternoon.** Opening a world as a
	// game gets you a universe with no worlds; importing a game as a world gets
	// you nothing. The root element says which, so the reader refuses either
	// mistake rather than half-reading it - the extension is the courtesy.
	inline constexpr std::string_view WORLD_EXTENSION = ".aworld";

	// One remote processed-content origin declared by a universe manifest.
	// It is metadata only: callers decide whether network access is allowed.
	//
	// @since v0.21
	struct UniverseCdn {
		// User-facing source name.
		std::string Name;

		// Origin URL or location passed to the content adapter.
		std::string Location;
	};

	// Local durable storage requested by a deployed universe.
	//
	// The folder is always relative to the manifest while writing and resolved
	// beside it while loading. This keeps a package portable and prevents a
	// downloaded manifest from selecting an arbitrary host path.
	//
	// @since v0.21
	struct UniverseDataStore {
		// Whether this feature is enabled.
		bool Enabled = false;
		// Persistence backend selected by the deployed universe manifest.
		std::string Backend = "binary";
		// Root entity associated with this record.
		std::filesystem::path Root = "stores";
	};

	// Controls how a multi-file universe is written.
	//
	// @since v0.21
	struct UniverseFileOptions {
		// Whether loading the manifest also discovers unlisted `.aworld` files
		// below its directory. Discovery never follows symbolic links.
		bool RecursiveWorldDiscovery = false;

		// The network capability and origins the exported universe requests.
		// Loading the document never grants this capability by itself.
		bool HttpEnabled = false;

		// Public key expected to sign content manifests from these origins.
		std::string PublisherKey;

		// Remote processed-content origins declared by the manifest.
		std::vector<UniverseCdn> Cdns;

		// Local live DataStore configuration embedded in the export.
		UniverseDataStore DataStore;

		// A content store's `baked/` folder. When set, each world that streams is
		// baked, its cell bundles are written here for the publisher, and its
		// document leaves them out. Empty writes every world whole.
		std::filesystem::path BakedCells;
	};

	// What a game file says about itself, and the settings behind it.
	//
	// @since v0.7
	struct GameInfo {
		// The universe's name, as the studio shows it and a file remembers it.
		core::Name Name;

		// How the universe spends its workers.
		world::UniverseSettings Universe;

		// Every world the file carried, in document order.
		//
		// Names rather than handles: this is what a file said, and resolving it
		// to a `WorldId` is the caller's business after `LoadGame` has run.
		std::vector<core::Name> Worlds;

		// Named render graphs shared by every world in this universe.
		//
		// Worlds store only the profile name they select. Keeping the graph once
		// here makes an export self-contained without duplicating the same node
		// document into every world.
		graph::PipelineSet RenderingProfiles;

		// The manifest's local processed content store, resolved beside it.
		// Empty for a monolithic `.agame` or a manifest that declares none.
		std::filesystem::path Assets;

		// Capabilities and remote content locations requested by a multi-file
		// manifest. A product must ask before enabling them.
		bool HttpEnabled = false;

		// Whether unlisted worlds were requested for recursive discovery.
		bool RecursiveWorldDiscovery = false;

		// Public key expected to sign declared remote content.
		std::string PublisherKey;

		// Remote processed-content origins requested by the universe.
		std::vector<UniverseCdn> Cdns;

		// Local live DataStore configuration. Its root remains universe-relative;
		// a host resolves it against the durable deployment location rather than
		// against a temporary package extraction.
		UniverseDataStore DataStore;
	};

	// Registers every class a document can name.
	//
	// **Called by every entry point in this module rather than left to a
	// caller.** `game`'s CMakeLists names `Engine::scene` and `Engine::script`
	// for exactly this reason: a reader that depended on somebody else having
	// registered `Part` first fails with "no class named 'Part'" on a perfectly
	// good file, which sends whoever reads the message looking at the file
	// instead of at the program. A dedicated server hosting its first game file
	// found it that way.
	//
	// Idempotent and process-wide, like every other registration.
	void RegisterGameClasses();

	// --- one world ---------------------------------------------------------

	// Writes one world's instance tree and script text into an open element.
	//
	// The element is expected to be open and is not closed here - a caller
	// writing a whole game has a `<World>` open, and a caller exporting one
	// world has a `<World>` open too. One function, so the two documents cannot
	// describe a world differently.
	//
	// @param writer The document being built.
	// @param store  The world to write. Not `const`: reading properties walks
	//               the store, and `Store::Each` caches a query plan.
	void WriteWorldBody(XmlWriter &writer, ecs::Store &store);

	// Reads one world's instance tree and script text into an empty store.
	//
	// **The store must be empty.** Merging into a populated world is a
	// different operation with different answers about name collisions, and
	// pretending one function does both is how the wrong one gets called.
	//
	// @param document The parsed document, for resolving child indices.
	// @param element  The `<World>` element.
	// @param store    The world to build into.
	// @param error    Filled in with why, on failure.
	// @return `false` when the document names a class or property this build
	//         does not have, or when the store refused an instance.
	bool ReadWorldBody(
		const XmlDocument &document, const XmlElement &element, ecs::Store &store, std::string &error
	);

	// --- one instance ------------------------------------------------------

	// An identity local to one document, paired with its in-memory entity.
	struct InstanceDocumentIdentity {
		// Identifier used within this document.
		uint32_t LocalId = 0;
		// Entity written or restored for that identifier.
		ecs::Entity Instance;
	};

	// A reference to an instance outside a single-node document.
	struct InstanceDocumentExternalReference {
		// The property on the written instance.
		core::Name Property;
		// The target in the source store, to be mapped by the caller.
		ecs::Entity Target;
		// The document-local id of the instance holding the reference.
		uint32_t Item = 0;
		// The saved script component `Property` is a field of, when it is not a
		// property of the instance's class.
		core::Name Component;
		// The instance holding it, in the source store.
		ecs::Entity Holder;
	};

	// Writes one instance without its children. Document-writable external
	// references are returned separately because a local id cannot name them.
	// The caller must map these source-store handles to its own stable identities.
	//
	// @param store The world containing the instance.
	// @param instance The instance to write.
	// @param externalReferences Filled with references outside the document; cleared on failure.
	// @param identities Optional output for the written instance; cleared on failure.
	// @return The document, or empty when the instance cannot be written.
	std::string WriteInstanceNodeDocument(
		ecs::Store &store,
		ecs::Entity instance,
		std::vector<InstanceDocumentExternalReference> &externalReferences,
		std::vector<InstanceDocumentIdentity> *identities = nullptr
	);

	// Writes one instance and everything under it as a standalone document.
	//
	// **What makes an instance movable between two worlds.** An `ecs::Entity`
	// is a handle inside one store and means nothing in another, so a subtree
	// cannot be handed across - it has to be described and rebuilt. This is the
	// describing half, and it is the same writer a game file uses, so an
	// instance that survives a save survives a move.
	//
	// Carries only the script text the subtree actually names, rather than the
	// whole world's: moving one part should not drag every program in the
	// source world along with it.
	//
	// @param store    The world it lives in.
	// @param instance The root of the subtree.
	// @param identities Optional output for the instances actually written; cleared on failure.
	// @param keepLocal Also write viewer-local instances. For a subtree that stays
	//                  with the same viewer, such as a teleport's loading gui;
	//                  a game file never holds them.
	// @return The document, or empty when the entity is dead or is not an
	//         instance.
	std::string WriteInstanceDocument(
		ecs::Store &store,
		ecs::Entity instance,
		std::vector<InstanceDocumentIdentity> *identities = nullptr,
		bool keepLocal = false
	);

	// Validates the structure and serialized property values without creating instances.
	// Setters, external references and world-specific constraints are checked on replay.
	// @param document The instance document to inspect.
	// @param error Filled in with why, on failure.
	// @return True when the document passes these read-only checks.
	bool ValidateInstanceDocument(std::string_view document, std::string &error);

	// Rebuilds an instance document into a world, under a parent.
	// Serialized classes and values are checked before mutation. A setter or
	// callback failure may still leave partial instances and source entries.
	//
	// **References out of the subtree do not survive**, and are warned about
	// rather than refused. A property pointing at something that stayed behind
	// is a handle into the world being left; leaving it at its default is what
	// a missing target already means everywhere else in this format.
	//
	// @param store    The world to build into. Need not be empty - unlike
	//                 `ReadWorldBody`, this merges, which is the whole point.
	// @param document The document, as `WriteInstanceDocument` produced it.
	// @param parent   What to parent the subtree to, or a null entity to make
	//                 it a root.
	// @param error    Filled in with why, on failure.
	// @param identities Optional output for instances successfully read; cleared on failure.
	// @return The rebuilt instance, or a null entity.
	ecs::Entity ReadInstanceDocument(
		ecs::Store &store,
		std::string_view document,
		ecs::Entity parent,
		std::string &error,
		std::vector<InstanceDocumentIdentity> *identities = nullptr
	);

	// Writes disjoint instance trees with shared document-local references.
	// Roots must be live, non-transient instances and must not overlap.
	// Transient and client-local descendants are omitted, as in a single document.
	// @param store The source world.
	// @param roots The ordered roots to write.
	// @param identities Optional output for all written instances.
	// @param externalReferences Optional output for references that leave the forest.
	// @return The document, or empty when the roots cannot be written.
	std::string WriteInstanceForestDocument(
		ecs::Store &store,
		std::span<const ecs::Entity> roots,
		std::vector<InstanceDocumentIdentity> *identities = nullptr,
		std::vector<InstanceDocumentExternalReference> *externalReferences = nullptr
	);

	// A forest document parsed and checked, and not yet in any world. Holds no
	// handle into a store, so a worker may build one.
	struct PreparedInstanceForest {
		// The parsed document.
		XmlDocument Document;
		// The document-local id of each root, in document order.
		std::vector<uint32_t> Roots;
		// Every instance in the document.
		uint32_t Instances = 0;
	};

	// Parses and checks a forest document without touching a world.
	//
	// @param out Written only on success.
	// @return False with `error` set when the document is not one this build reads.
	bool PrepareInstanceForest(std::string_view document, PreparedInstanceForest &out, std::string &error);

	// Builds a prepared forest into a world, or nothing at all.
	//
	// @param parents One for each root in document order, or one for all.
	// @param viewerLocal Whether the instances belong to this viewer only, as
	//                    they have to in a replica.
	// @param roots The rebuilt roots in document order, cleared on failure.
	// @param identities Optional output for all rebuilt instances.
	bool RestoreInstanceForest(
		ecs::Store &store,
		const PreparedInstanceForest &forest,
		std::span<const ecs::Entity> parents,
		bool viewerLocal,
		std::string &error,
		std::vector<ecs::Entity> &roots,
		std::vector<InstanceDocumentIdentity> *identities = nullptr
	);

	// Points one reference at an instance, as a document that held both would.
	//
	// @param component The saved script component `property` is a field of, or an
	//                  invalid name for a property of the instance's class.
	bool WriteForestReference(
		ecs::Store &store,
		ecs::Entity instance,
		core::Name property,
		core::Name component,
		ecs::Entity target,
		std::string &error
	);

	// Rebuilds a forest and resolves references across all its roots. A failed
	// read leaves no instance behind.
	// @param store The destination world.
	// @param document A document produced by WriteInstanceForestDocument.
	// @param parent Parent for each root, or a null entity.
	// @param error Filled with the reason for failure.
	// @param roots The rebuilt roots in document order, cleared on failure.
	// @param identities Optional output for all rebuilt instances.
	// @return True when every root was rebuilt.
	bool ReadInstanceForestDocument(
		ecs::Store &store,
		std::string_view document,
		ecs::Entity parent,
		std::string &error,
		std::vector<ecs::Entity> &roots,
		std::vector<InstanceDocumentIdentity> *identities = nullptr
	);

	// Writes one world as a standalone document, without touching a disk.
	//
	// **The half of `ExportWorld` an editor needs on its own.** Duplicating a
	// world and renaming one are both a write followed by a read - and going
	// through a temporary file to do it would make two ordinary editor actions
	// depend on somewhere being writable.
	//
	// @param universe The universe holding it.
	// @param world    Which world.
	// @param error    Filled in with why, on failure.
	// @param identities Optional output for the instances written, cleared on failure.
	// @param maximumBytes Maximum encoded output bytes.
	// @param partitioned Leave the contents of baked cells out. The caller has
	//                    just baked them; a world still missing its cells is
	//                    written this way whatever is asked.
	// @return The document, or empty when the world is unknown, remote, or its authored content cannot be
	// encoded.
	std::string WriteWorldDocument(
		world::Universe &universe,
		world::WorldId world,
		std::string &error,
		std::vector<InstanceDocumentIdentity> *identities = nullptr,
		size_t maximumBytes = std::numeric_limits<size_t>::max(),
		bool partitioned = false
	);

	// What makes a world document come back as the scene it was written from.
	//
	// A document carries no entity ids, so reading one mints new handles. A
	// restore that replaces a world, as Stop does, passes this so the restored
	// world keeps each instance's own handle and never mints a handle the
	// replaced store issued: a handle taken before then names the same
	// instance or nothing.
	struct WorldDocumentRestore {
		// The replaced store's `Store::Lineage`, read before it was destroyed.
		ecs::StoreLineage Previous;
		// Handles to give back, by document-local id, from `WriteWorldDocument`'s
		// identities. Keep only instances still alive when the store was
		// replaced: one destroyed since may have had its index reused, and that
		// later handle would be the next one this instance's index issues.
		std::vector<InstanceDocumentIdentity> Keep;
	};

	// Reads a standalone world document, creating a world for it.
	//
	// @param universe The universe to create it in.
	// @param document The document, as `WriteWorldDocument` produced it.
	// @param rename   A name to use instead of the document's, or an invalid
	//                 Name to keep what the document said.
	// @param error    Filled in with why, on failure.
	// @param identities Optional output for restored instances, cleared on failure.
	// @param restore  Optional handles and lineage of the world this replaces.
	//                 A kept handle that is already taken gets a new one.
	// @return The new world, or an invalid handle.
	world::WorldId ReadWorldDocument(
		world::Universe &universe,
		std::string_view document,
		core::Name rename,
		std::string &error,
		std::vector<InstanceDocumentIdentity> *identities = nullptr,
		const WorldDocumentRestore *restore = nullptr
	);

	// Exports one world as a standalone document.
	//
	// @param universe The universe holding it.
	// @param world    Which world.
	// @param path     Where to write.
	// @param error    Filled in with why, on failure.
	// @return `false` when the world is unknown, remote, or the file would not
	//         be written.
	bool ExportWorld(
		world::Universe &universe, world::WorldId world, const std::filesystem::path &path, std::string &error
	);

	// Imports a standalone world document, creating a world for it.
	//
	// @param universe The universe to create it in.
	// @param path     The document to read.
	// @param rename   A name to use instead of the document's, or an invalid
	//                 Name to keep what the file said. **The parameter exists
	//                 because importing the same world twice is a real thing an
	//                 author does**, and two worlds cannot share a name.
	// @param error    Filled in with why, on failure.
	// @return The new world, or an invalid handle.
	world::WorldId ImportWorld(
		world::Universe &universe, const std::filesystem::path &path, core::Name rename, std::string &error
	);

	// Puts back what a document left outside itself, on the thread that prepares
	// the import.
	//
	// @param place    The world's name in the document.
	// @param progress Told how much of it is in, from zero to one.
	// @return False with `error` set to give the import up.
	using WorldImportFill = std::function<bool(
		ecs::Store &store,
		std::string_view place,
		const std::function<void(float)> &progress,
		std::string &error
	)>;

	// Reads, decodes, and builds a standalone world without touching a universe.
	//
	// @param fill Run on the built world, for whoever has a content source.
	//             Without one a partitioned world is prepared as its document
	//             is, with its cells still in their bundles.
	bool PrepareWorldImport(
		const std::filesystem::path &path,
		PreparedWorldImport &out,
		std::string &error,
		const WorldImportProgress &progress = {},
		const WorldImportFill &fill = {}
	);

	// Adds one prepared world to its destination universe on the owning thread.
	world::WorldId CommitWorldImport(
		world::Universe &universe, const PreparedWorldImport &prepared, core::Name rename, std::string &error
	);

	// Selects whether script startup starts a new cadence or resumes a snapshot.
	enum class ScriptClockStart : uint8_t {
		// Start a fresh cadence using the requested rate.
		Reset,
		// Keep a restored cadence, initializing it when the resource is absent.
		Preserve,
	};

	// Starts every script a world holds, and keeps them running.
	//
	// **The one place three programs agree about what "running a game" means.**
	// The studio's Play, a dedicated server hosting a game file, and a client
	// playing one single-player all need the same four steps: open a VM over
	// the world, run the scripts the host's role selects, install the heartbeat
	// on the fixed tick delta, and keep the VM alive for as long as the world
	// is. Three copies of that would be three places for the heartbeat's delta
	// to become wall time, which is the desync rule 5 names arriving through
	// the call a script uses most.
	//
	// **The runtime is returned as a `shared_ptr` and the scheduler holds one
	// too.** A script that connects to `RunService.Heartbeat` *is* the
	// simulation for what it built, so the VM has to outlive the call that
	// started it - the same arrangement `examples::LoadScene` uses and for the
	// same reason. A caller that drops its copy leaves the world holding the
	// last one.
	//
	// **One VM per world, with the language selected by its scripts.** Every
	// role-selected script with source must use the same language. An empty
	// world uses `limits.EmptyLanguage`; mixed languages are refused before
	// runtime creation. Engine default scripts (`script::IsEngineDefaultScript`)
	// are left out of that check. In a JavaScript world that holds Luau
	// defaults, and in every JavaScript replica, a Luau companion runtime
	// (`script::Runtime::Companion`) runs them and the two systems below step it
	// beside the main one. `script::Runtime::Luau` on the result finds the
	// world's Luau runtime either way.
	//
	// @param store     The world.
	// @param scheduler The systems to install the heartbeat into.
	// @param limits    What bounds a script, including the host's role.
	// @param error     Filled in with the first script failure, if any. A
	//                  failure does not stop the others - a world where half
	//                  the scripts silently did not start is a bug report with
	//                  nothing in it.
	// @param breakpoints Optional. Adopted by the runtime **before** its scripts
	//                    run, which is the only ordering that lets a breakpoint
	//                    on a script's top level fire at all - that code has
	//                    already executed by the time this returns.
	// @param scriptTickRate Fixed script heartbeat rate, or zero to use the world rate.
	// @param clockStart Whether to reset the script clock or keep restored cadence.
	// @return The runtime, or nullptr when selected scripts mix languages.
	std::shared_ptr<script::Runtime> StartWorldScripts(
		ecs::Store &store,
		ecs::Scheduler &scheduler,
		const script::RuntimeLimits &limits,
		std::string &error,
		const script::Debugger *breakpoints = nullptr,
		double scriptTickRate = 0.0,
		ScriptClockStart clockStart = ScriptClockStart::Reset
	);

	// The "script-heartbeat" system `StartWorldScripts` installs, for a host
	// that replaces a world's runtime and must point the heartbeat at the new
	// one. Each tick it starts and stops scripts through
	// `script::Runtime::UpdateScripts` before the beat, for the runtime and its
	// companion; `client` also refreshes the local player's PlayerGui
	// projection first.
	ecs::Scheduler::System WorldScriptHeartbeat(std::shared_ptr<script::Runtime> runtime, bool client);

	// The "script-render-stepped" system `StartWorldScripts` installs on a
	// client world: `script::Runtime::RenderStepped` each presented frame with
	// the frame's wall seconds, then clears `InputState::FrameMouseDelta`. A host
	// replacing the runtime replaces this too.
	ecs::Scheduler::System WorldScriptRenderStepped(std::shared_ptr<script::Runtime> runtime);

	// Where "script-render-stepped" sits in `PreRender`: after the client's own
	// prediction has been published (`replica-camera`), and before anything aims
	// from or draws through the eye the camera script places there.
	ecs::SystemOrder ScriptRenderSteppedOrder();

	// --- the whole game ----------------------------------------------------

	// Writes a universe and every local world in it.
	//
	// **A remote world is written as a name and a setting, not as content.** A
	// world held by a supervised host has no store here, so its instances are
	// not this process's to save - and writing an empty one would be a save
	// file that quietly deleted somebody's scene.
	//
	// @param universe The universe to write.
	// @param name     The game's name.
	// @param path     Where to write.
	// @param error    Filled in with why, on failure.
	// @return `false` when the file would not be written.
	bool SaveGame(
		world::Universe &universe, core::Name name, const std::filesystem::path &path, std::string &error
	);

	// Writes a universe with its shared rendering profile library.
	bool SaveGame(
		world::Universe &universe,
		core::Name name,
		const graph::PipelineSet &renderingProfiles,
		const std::filesystem::path &path,
		std::string &error
	);

	// Writes a manifest and one standalone document per local authored world.
	//
	// World files are written below a sibling `worlds/` directory and named in
	// the manifest. The manifest is written last, so a failed world write never
	// publishes references to incomplete content.
	//
	// @param universe         The universe to write.
	// @param name             The universe's authored name.
	// @param renderingProfiles Its shared rendering profile library.
	// @param path             The `.auniverse` manifest path.
	// @param options          Discovery behavior recorded in the manifest.
	// @param error            Filled in with why, on failure.
	// @return `false` when any world or the manifest could not be written.
	bool SaveUniverse(
		world::Universe &universe,
		core::Name name,
		const graph::PipelineSet &renderingProfiles,
		const std::filesystem::path &path,
		const UniverseFileOptions &options,
		std::string &error
	);

	// Replaces a universe from a multi-file manifest.
	//
	// Relative world references cannot leave the manifest directory. Recursive
	// discovery is deterministic, bounded, and skips file and directory links.
	//
	// @param universe The universe to replace.
	// @param path     The `.auniverse` manifest to read.
	// @param out      Filled in with its name, settings, profiles, and worlds.
	// @param error    Filled in with why, on failure.
	// @return `false` when the manifest or any referenced world is invalid. A
	//         manifest rejected before construction leaves the existing universe
	//         untouched; failure after construction begins leaves it empty.
	bool LoadUniverse(
		world::Universe &universe, const std::filesystem::path &path, GameInfo &out, std::string &error
	);

	// Adds a game file's worlds to a universe, keeping what is already there.
	//
	// **The merging counterpart to `LoadGame`, and the reason both exist.**
	// Loading replaces: it empties the universe first, because one that is half
	// of one game and half of another is `ecs::Store::Load`'s hazard a layer up.
	// Importing is the other operation - bringing a colleague's scenes into the
	// game already open - and it is what `ImportWorld` does for one world.
	//
	// A world whose name is taken is renamed with a numeric suffix rather than
	// refused; two worlds cannot share a name and being made to guess a free
	// one is the worse answer.
	//
	// **A failure part-way keeps what already read.** The worlds imported
	// before the bad one are good, and discarding them because the fourth scene
	// names a missing class would throw away work that loaded perfectly.
	//
	// @param universe The universe to add to.
	// @param path     The `.agame` or `.auniverse` to read.
	// @param out      Filled in with what the file said, and the names the
	//                 worlds were actually created under.
	// @param error    Filled in with why, when fewer worlds arrived than the
	//                 file held.
	// @return How many worlds were created.
	size_t ImportUniverse(
		world::Universe &universe, const std::filesystem::path &path, GameInfo &out, std::string &error
	);

	// Replaces a universe's worlds with a game file's.
	//
	// **Every existing world is destroyed first**, for `ecs::Store::Load`'s
	// reason: a universe that is partly one game and partly another looks like
	// it works, right up until two scripts named the same thing disagree about
	// which world they are in.
	//
	// @param universe The universe to build into.
	// @param path     The document to read.
	// @param out      Filled in with what the file said.
	// @param error    Filled in with why, on failure.
	// @return `false` when the file would not be read or parsed. On failure the
	//         universe is left **empty** rather than half loaded.
	bool
	LoadGame(world::Universe &universe, const std::filesystem::path &path, GameInfo &out, std::string &error);

	// Builds the document a `SaveGame` would write, without touching a disk.
	//
	// For a test, and for a studio comparing what is on screen against what was
	// last saved - which is how the title bar knows to show a modified marker
	// without keeping a second copy of the world to diff against.
	//
	// @param universe The universe to write.
	// @param name     The game's name.
	// @return The document, or empty when authored content cannot be encoded.
	std::string WriteGame(world::Universe &universe, core::Name name);

	// Builds a game document carrying the universe's rendering profiles.
	std::string
	WriteGame(world::Universe &universe, core::Name name, const graph::PipelineSet &renderingProfiles);
}

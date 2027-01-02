#include <engine/assets/ContentHash.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/script/CharacterController.hpp>
#include <engine/script/Clock.hpp>
#include <engine/script/DataCaptureDriver.hpp>
#include <engine/script/DataModel.hpp>
#include <engine/script/DataSceneService.hpp>
#include <engine/script/DeviceActions.hpp>
#include <engine/script/EventNarratives.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/LocalizationService.hpp>
#include <engine/script/PortalTransfer.hpp>
#include <engine/script/ProceduralJobs.hpp>
#include <engine/script/RemoteEvent.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/script/TeleportRequest.hpp>
#include <engine/script/TextChatService.hpp>
#include <engine/script/UpdateCadenceService.hpp>
#include <engine/script/VirtualDeviceService.hpp>
#include <engine/script/WebSockets.hpp>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <utility>
#include <vector>

namespace engine::script {

	namespace {
		// A retained callback is meaningful only inside the VM which created it.
		// Keep the resource present across a snapshot so the component set remains
		// compatible, but restore it empty instead of reviving a stale VM handle.
		void WriteTransientDataCaptureDriver(core::ByteWriter &, const void *, size_t) {}

		void ReadTransientDataCaptureDriver(core::ByteReader &, void *destination, size_t count) {
			auto *drivers = static_cast<DataCaptureDriver *>(destination);
			for (size_t index = 0; index < count; index++)
				drivers[index] = {};
		}

		void WriteEventNarratives(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *narratives = static_cast<const EventNarratives *>(source);
			for (size_t index = 0; index < count; index++) {
				ScriptValue bundle = narratives[index].Bundle;
				std::vector<std::byte> bytes;
				if (Encode(bundle, bytes) != CodecStatus::Ok) bytes.clear();
				writer.WriteUInt32(static_cast<uint32_t>(bytes.size()));
				writer.WriteRaw(bytes.data(), bytes.size());
			}
		}

		void ReadEventNarratives(core::ByteReader &reader, void *destination, size_t count) {
			auto *narratives = static_cast<EventNarratives *>(destination);
			for (size_t index = 0; index < count; index++) {
				const uint32_t size = reader.ReadUInt32();
				const auto bytes = reader.ReadRawView(size);
				ScriptValue bundle;
				ScriptValue canonical;
				if (reader.Failed() || Decode(bytes, bundle) != CodecStatus::Ok ||
					!CanonicalEventNarratives(bundle, canonical)) {
					reader.Fail();
					return;
				}
				narratives[index].Bundle = std::move(canonical);
			}
		}

		// Written as text with a length, never as the object representation.
		//
		// The row holds a `core::Name` and a `std::string`, and both would be a
		// pointer on the wire - the same reason `scene` registers explicit
		// writers for everything holding a name. `WriteName` writes the text;
		// `WriteString` writes a length and the bytes.
		void WriteSourceCaches(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *caches = static_cast<const SourceCache *>(source);
			for (size_t index = 0; index < count; index++) {
				const SourceCache &cache = caches[index];
				writer.WriteUInt32(static_cast<uint32_t>(cache.Entries().size()));

				// Insertion order, which is program order. Sorting here would
				// only hide a table that had been built differently, and two
				// loads of one game file writing different bytes is exactly the
				// thing a byte-identical snapshot is supposed to catch.
				for (const SourceRow &row : cache.Entries()) {
					writer.WriteName(row.Path);
					writer.WriteString(row.Text);
				}
			}
		}

		void ReadSourceCaches(core::ByteReader &reader, void *destination, size_t count) {
			auto *caches = static_cast<SourceCache *>(destination);
			for (size_t index = 0; index < count; index++) {
				SourceCache &cache = caches[index];
				std::vector<SourceRow> decoded;
				const uint32_t rows = reader.ReadUInt32();
				for (uint32_t at = 0; at < rows && !reader.Failed(); at++) {
					SourceRow row;
					row.Path = reader.ReadName();
					row.Text = std::string(reader.ReadString());
					decoded.push_back(std::move(row));
				}

				// A truncated buffer leaves the reader failed and this table
				// empty rather than half a game's scripts. Same rule the store
				// holds for a snapshot: partly one thing and partly another
				// looks like it works.
				if (reader.Failed()) decoded.clear();
				cache.ReplaceEntries(std::move(decoded));
			}
		}

		// The path and the text, both written out rather than memcpy'd.
		//
		// A `core::Name` is an id in memory and text on a wire - the warning
		// `ecs::DescribeType` carries - and a `std::string` is a pointer either
		// way, so neither half of this row could cross as its object
		// representation.
		void WritePrograms(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *programs = static_cast<const Program *>(source);
			for (size_t index = 0; index < count; index++) {
				writer.WriteName(programs[index].Path);
				writer.WriteString(programs[index].Text);
			}
		}

		void ReadPrograms(core::ByteReader &reader, void *destination, size_t count) {
			auto *programs = static_cast<Program *>(destination);
			for (size_t index = 0; index < count; index++) {
				programs[index].Path = reader.ReadName();
				programs[index].Text = std::string(reader.ReadString());
			}
		}

		// The path as its text, for the same reason every other row holding a
		// name has a writer of its own.
		//
		// **This was raw serialisation until v0.15 and it was wrong in two
		// places at once.** A `core::Name` is a process-local counter, so the
		// object representation put an *interning index* into a save file and
		// onto a wire: a game file written by one process and read by another
		// resolved a script's path to whatever that process had interned in that
		// slot, and a replicated container would have named a different file on
		// every client. `ecs::Store::SNAPSHOT_VERSION` 4 and
		// `replication::PROTOCOL_VERSION` 9 are what refuse the old encoding
		// rather than misreading it.
		void WriteLuaContainers(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *containers = static_cast<const LuaSourceContainer *>(source);
			for (size_t index = 0; index < count; index++) {
				writer.WriteName(containers[index].Path);
			}
		}

		void ReadLuaContainers(core::ByteReader &reader, void *destination, size_t count) {
			auto *containers = static_cast<LuaSourceContainer *>(destination);
			for (size_t index = 0; index < count; index++) {
				containers[index].Path = reader.ReadName();
			}
		}

		void WriteJavaScriptContainers(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *containers = static_cast<const JavaScriptSourceContainer *>(source);
			for (size_t index = 0; index < count; index++) {
				writer.WriteName(containers[index].Path);
			}
		}

		void ReadJavaScriptContainers(core::ByteReader &reader, void *destination, size_t count) {
			auto *containers = static_cast<JavaScriptSourceContainer *>(destination);
			for (size_t index = 0; index < count; index++) {
				containers[index].Path = reader.ReadName();
			}
		}
	}

	namespace {
		uint64_t NextCacheIdentity() {
			static std::atomic<uint64_t> next{1};
			const uint64_t identity = next.fetch_add(1, std::memory_order_relaxed);
			if (identity == 0) std::abort();
			return identity;
		}
	}

	SourceCache::SourceCache() : Incarnation(NextCacheIdentity()) {}

	SourceCache::SourceCache(const SourceCache &other)
		: Rows(other.Rows), Incarnation(NextCacheIdentity()), Generation(other.Generation) {}

	SourceCache::SourceCache(SourceCache &&other) noexcept
		: Rows(std::move(other.Rows)), Incarnation(NextCacheIdentity()), Generation(other.Generation) {
		other.Incarnation = NextCacheIdentity();
	}

	SourceCache &SourceCache::operator=(const SourceCache &other) {
		if (this == &other) return *this;
		auto copy = other.Rows;
		Rows.swap(copy);
		Generation = other.Generation;
		Incarnation = NextCacheIdentity();
		return *this;
	}

	SourceCache &SourceCache::operator=(SourceCache &&other) noexcept {
		if (this == &other) return *this;
		Rows = std::move(other.Rows);
		Generation = other.Generation;
		Incarnation = NextCacheIdentity();
		other.Incarnation = NextCacheIdentity();
		return *this;
	}

	void SourceCache::ReplaceEntries(std::vector<SourceRow> rows) {
		Rows = std::move(rows);
		Generation++;
	}

	void SourceCache::Set(core::Name path, std::string_view text) {
		// Bumped even when the text is the same, because the alternative is a
		// comparison paid on every write to save a mirror pass that costs a name
		// compare per script. Over-reporting costs one walk; under-reporting
		// costs a client the edit.
		Generation++;

		for (SourceRow &row : Rows) {
			if (row.Path == path) {
				row.Text.assign(text);
				return;
			}
		}
		Rows.push_back(SourceRow{path, std::string(text)});
	}

	const std::string *SourceCache::Find(core::Name path) const {
		for (const SourceRow &row : Rows) {
			if (row.Path == path) {
				return &row.Text;
			}
		}
		return nullptr;
	}

	// What each component is for, shown on hover in Studio and written into
	// `docs/engine/ECS_COMPONENTS.md` by `just components`. Hidden rows are
	// bookkeeping the Components panel leaves out unless asked.
	constexpr ecs::ComponentDoc SCRIPT_COMPONENT_DOCS[] = {
		{"script.CodeSourceContainerSelector",
		 "Which language container the script actually runs, and the one part of the script trio a game may "
		 "set at run time. Absent means Luau."},
		{"script.DataCaptureDriver",
		 "Per-world singleton holding the scene's retained data-capture callback. The client invokes it only "
		 "at a paused capture barrier, and snapshot restore clears the VM-local handle.",
		 true},
		{"script.EventNarratives",
		 "Per-world canonical bundle of validated script-declared narrative records, retained for data-scene "
		 "reads and checkpoint serialization.",
		 true},
		{"script.Disabled",
		 "A tag: the host must not run this script. Presence moves it to a different archetype so the run "
		 "loop never visits the row at all.",
		 true},
		{"script.JavaScriptSourceContainer",
		 "Where a script's JavaScript program is read from, as an asset-relative path. A separate component, "
		 "so a world of Luau scripts pays nothing for the column."},
		{"script.LuaSourceContainer",
		 "Where a script's Luau program is read from, as an asset-relative path. Deliberately not "
		 "scriptable, which is the sandbox boundary rather than a preference."},
		{"script.NpcPerception",
		 "One NPC's last committed visibility and target position, refreshed by perception cadence before "
		 "combat consumes it.",
		 true},
		{"script.NpcBehaviour",
		 "A tag: the behaviour cadence owns this NPC's movement. The committed direction lives on its "
		 "Humanoid MoveDirection.",
		 true},
		{"script.NpcCadencePending",
		 "Two transient NPC work admissions tied to the exact runtime, store incarnation and source "
		 "revision; snapshot restore clears pending tokens.",
		 true},
		{"script.ProceduralAuthority",
		 "Per-world authored recipe, named source facts and registered regions, with local revisions fencing "
		 "asynchronous generation.",
		 true},
		{"script.ProceduralPublished",
		 "Per-world accepted canonical regional artifacts and activation receipts, replaced atomically after "
		 "source and digest checks.",
		 true},
		{"script.ProceduralQueueOwner",
		 "Transient per-store procedural job host shared by runtime leases; teardown cancels and joins "
		 "copied work, and snapshots restore an empty owner.",
		 true},
		{"script.CharacterControllerHost",
		 "Per-world singleton naming the script runtime whose binding steps and predicts characters, held "
		 "weakly; snapshots restore it empty and character.step sets it again.",
		 true},
		{"script.BakedProceduralReference",
		 "A local world's signed-content demand for one ordinary procedural placement description, its "
		 "region scope and its same-world MeshPart target."},
		{"script.ProceduralSceneRegion",
		 "Derived aggregate mesh ranges and canonical content digest for one procedural region; snapshot "
		 "restore clears the local geometry index.",
		 true},
		{"script.Program",
		 "The mirrored text of the source a client-runnable script points at, with the path it was read for "
		 "as the freshness key. Written only by the mirror pass.",
		 true},
		{"script.ScriptClock",
		 "Per-world singleton script clock: the update rate, simulated time owed but not yet spent, and "
		 "which world tick was last observed.",
		 true},
		{"script.ShardCalls",
		 "Per-world singleton remote calls of a split world on their way to another shard, and how many of "
		 "each other shard's were heard. Never saved, so a shard that dies loses the ones it held.",
		 true},
		{"script.SourceCache",
		 "Per-world singleton table of script text keyed by asset path, in the order programs were first "
		 "set, with a write counter that makes noticing a change cheap.",
		 true},
		{"script.DataModelAttributes",
		 "Per-world singleton attributes scripts set on `game`, which is no entity and so has no row in the "
		 "attribute table. Each side's own: a client is not sent the server's.",
		 true},
		{"script.SourceRoot",
		 "Per-world singleton folder that relative script source paths are read from on a cache miss, set "
		 "from a Rojo project file's folder.",
		 true},
		{"script.RemoteTraffic",
		 "Per-world singleton queues of `RemoteEvent` calls: a client's requests, the authority's pushes for "
		 "each player, and arrivals no script listens to yet. A restored world starts with none.",
		 true},
		{"script.TextChatState",
		 "Per-world singleton chat message state: the recent log, the client's queued sends, the authority's "
		 "fan-out queue and its rate-limit record. A restored world starts with none.",
		 true},
		{"script.TeleportRequestHandler",
		 "Per-world singleton holding the `TeleportService.TeleportRequested` callback that decides whether "
		 "the server processes a requested teleport. Transient, because a restored world must not revive a "
		 "host callback.",
		 true},
		{"script.TeleportBaggage",
		 "Per-client singleton of what a leaving client keeps: the chosen and arrived teleport guis and the "
		 "SetTeleportSetting values. The host copies it into the world the client arrives in.",
		 true},
		{"script.TeleportFlights",
		 "Per-world singleton list of players whose teleport is posted and not settled, with the router "
		 "ticket each waits on. Transient, because a flight belongs to a live router.",
		 true},
		{"script.TeleportHandoffs",
		 "Per-world singleton a listening server sets to hand teleported players between server processes: "
		 "the places other servers hold, whether it can reserve one, each player's client key, departures "
		 "awaiting an answer, arrivals awaiting a claim, and answers collected from the handoff channel. "
		 "Transient, because a handoff belongs to live connections.",
		 true},
		{"script.TeleportNoticeLog",
		 "Per-world singleton ring of recent teleport steps. Script runtimes and the host each read it past "
		 "their own cursor. Transient, because a restored world must not replay them.",
		 true},
		{"script.TeleportOptions",
		 "The state of a TeleportOptions instance: which server to join, whether to reserve one, and the "
		 "encoded teleport data. Never replicated, because an access code admits whoever holds it."},
		{"script.TeleportRequestOutbox",
		 "Per-world singleton FIFO of local teleport requests waiting for the client to send, with the next "
		 "monotonic request id. Transient, because an old request must not send after a world is restored.",
		 true},
		{"script.VirtualDeviceActions",
		 "Resource: which source of the named input actions each virtual device is, and what the actions "
		 "were last told. Local to the client, and never saved or sent.",
		 true},
		{"script.VirtualDeviceIngress",
		 "Resource: raw samples scripts and host bridges pushed to virtual devices, waiting for the next "
		 "tick of the script runtime that owns the device. Bounded, and never saved or sent.",
		 true},
		{"script.Translator",
		 "The locale a `Translator` answers in. One row for each locale a script asked for. Transient and "
		 "never replicated, because each run and each client makes its own."},
		{"script.WebSocket",
		 "What a `WebSocket` instance shows: its state, URL and peer. Transient and never replicated, "
		 "because the connection belongs to one running script host. A restored one reads closed."},
		{"script.WebSocketServer",
		 "The port a `WebSocketServer` listens on, zero once closed. Transient and never replicated, as "
		 "`script.WebSocket` is."},
		{"script.PortalObservationLog",
		 "Resource: bounded rings of portal arrival, input and handoff records, stamped with each subject's "
		 "trace id. Hooks and the server observation sink read them; the oldest rows are overwritten and "
		 "counted.",
		 true},
		{"script.PortalPlayerInput",
		 "Per-player forwarded input clock and bounded native movement queue. Preserves control timing "
		 "across route adoption and reports physics-applied input; character replacement invalidates the "
		 "queue.",
		 true},
		{"script.PortalTransfers",
		 "Snapshot state for bounded portal handoffs: host incarnation, pending source fences, destination "
		 "reservations, authenticated peer receipts and retry ticks. The installed transfer admission system "
		 "consumes owned simulation messages.",
		 true},
	};

	void RegisterScriptComponents() {
		ecs::Components::Document(SCRIPT_COMPONENT_DOCS);

		// **Three where there was one `script.Source`.** An instance holds a
		// program per language and something choosing between them -
		// `LuaSourceContainer` carries why that is not one field with a flag.
		// A game file written before this reads as a world of scripts with no
		// containers, which is a world of empty scripts rather than a world that
		// refuses to load: save-format breaks are acceptable while this is
		// pre-release, and this one is visible rather than silent.
		ecs::Components::Register<LuaSourceContainer>(
			"script.LuaSourceContainer", WriteLuaContainers, ReadLuaContainers
		);
		ecs::Components::Register<JavaScriptSourceContainer>(
			"script.JavaScriptSourceContainer", WriteJavaScriptContainers, ReadJavaScriptContainers
		);
		ecs::Components::Register<CodeSourceContainerSelector>("script.CodeSourceContainerSelector");
		ecs::Components::Register<Disabled>("script.Disabled");
		ecs::Components::Register<SourceCache>("script.SourceCache", WriteSourceCaches, ReadSourceCaches);

		// After the containers, because the order decides component ids and the
		// rule every registration list in this engine follows is **add at the
		// end**.
		ecs::Components::Register<Program>("script.Program", WritePrograms, ReadPrograms);
		ecs::Components::Register<ScriptClock>("script.ScriptClock");
		ecs::Components::Register<DataCaptureDriver>(
			"script.DataCaptureDriver", WriteTransientDataCaptureDriver, ReadTransientDataCaptureDriver
		);
		ecs::Components::Register<EventNarratives>(
			"script.EventNarratives", WriteEventNarratives, ReadEventNarratives
		);
		RegisterTeleportRequestComponents();
		RegisterPortalTransferComponents();
		RegisterUpdateCadenceServiceComponents();
		RegisterProceduralComponents();
		ecs::Components::Register<SourceRoot>("script.SourceRoot");
		RegisterTextChatComponents();
		RegisterRemoteEventComponents();
		RegisterCharacterControllerComponents();
		RegisterTeleportComponents();
		RegisterLocalizationServiceComponents();
		RegisterVirtualDeviceComponents();
		RegisterDeviceActionComponents();
		RegisterDataModelComponents();
		RegisterWebSocketComponents();
	}

	namespace {
		// Where a relative path is read from. Asked by name first, for the
		// reason `MirrorSourcePrograms` gives: `Resource<SourceRoot>` in a
		// process that never registered it would register the compiler's
		// spelling and abort the later named registration.
		std::filesystem::path SourceFolderOf(const ecs::Store &store) {
			static const core::Name ROOT("script.SourceRoot");
			if (ecs::Components::Find(ROOT).IsValid()) {
				if (const SourceRoot *root = store.Resource<SourceRoot>(); root && !root->Directory.empty()) {
					return root->Directory;
				}
			}
			return core::Paths::Assets();
		}

		bool ReadCached(const ecs::Store &store, core::Name path, std::string &out) {
			const auto *cache = store.Resource<SourceCache>();
			const std::string *text = cache != nullptr ? cache->Find(path) : nullptr;
			if (text != nullptr) out = *text;
			return text != nullptr;
		}

		bool ReadFile(const std::filesystem::path &path, std::string &out) {
			std::ifstream file(path, std::ios::binary);
			if (!file) return false;
			std::ostringstream contents;
			contents << file.rdbuf();
			out = contents.str();
			return true;
		}
	}

	std::filesystem::path ProgramFile(const ecs::Store &store, const std::filesystem::path &named) {
		// The system ends a path at a NUL, so what is checked would not be what opens.
		if (named.native().find(std::filesystem::path::value_type{}) !=
			std::filesystem::path::string_type::npos)
			return {};
		const auto suffix = named.extension();
		if (suffix != ".luau" && suffix != ".lua" && suffix != ".js" && suffix != ".mjs" && suffix != ".ts")
			return {};
		// A drive or a root with nothing before it would replace the folder.
		if (named.has_root_path() && !named.is_absolute()) return {};
		const auto whole = [](const std::filesystem::path &path) {
			std::error_code failed;
			return std::filesystem::absolute(path, failed).lexically_normal();
		};
		const auto file = whole(named.is_absolute() ? named : SourceFolderOf(store) / named);
		for (const std::filesystem::path &folder : {SourceFolderOf(store), core::Paths::Assets()}) {
			const auto inside = file.lexically_relative(whole(folder));
			if (!inside.empty() && *inside.begin() != "..") return file;
		}
		return {};
	}

	namespace {
		// `ReadSource` for a path an instance names rather than one the host does.
		bool ReadNamedSource(const ecs::Store &store, core::Name path, std::string &out, std::string &error) {
			if (ReadCached(store, path, out)) return true;
			// A replica's paths came from its server, and its programs arrive as
			// `Program` rows and nowhere else.
			if (store.AdoptOnly()) {
				error = "the server has not sent " + std::string(path.Text());
				return false;
			}
			const std::filesystem::path file = ProgramFile(store, std::filesystem::path(path.Text()));
			if (!file.empty() && ReadFile(file, out)) return true;
			// The path as written: where it resolved to is this machine's business.
			error = "could not open " + std::string(path.Text());
			return false;
		}
	}

	bool HoldSourceFile(ecs::Store &store, const std::filesystem::path &file) {
		const core::Name path(file.string());
		std::string text;
		if (ReadCached(store, path, text) || !ProgramFile(store, file).empty()) return true;
		if (!ReadFile(file, text)) return false;
		if (store.Resource<SourceCache>() == nullptr) store.SetResource(SourceCache{});
		store.ResourceMutable<SourceCache>()->Set(path, text);
		return true;
	}

	void MirrorSourcePrograms(ecs::Store &store, SourceMirror &mirror) {
		if (store.AdoptOnly()) {
			return;
		}

		// **Asked by name, and this is not defensive programming.** Every
		// `Components::Of<T>` below - including the one inside
		// `Store::Resource<SourceCache>` - registers `T` under the *compiler's*
		// spelling of it when nothing has named it yet, and the explicit
		// `Register<SourceCache>("script.SourceCache")` that comes later then
		// aborts the process with "a type has one name". This runs at the head
		// of every beat, including in a world whose host never opened a script
		// class, so it is the first thing in the process that could do that.
		//
		// A process with no script components registered holds no script
		// instances either, so there is nothing here to mirror.
		static const core::Name CONTAINER("script.LuaSourceContainer");
		if (!ecs::Components::Find(CONTAINER).IsValid()) {
			return;
		}

		const SourceCache *cache = store.Resource<SourceCache>();
		const uint64_t generation = cache != nullptr ? cache->Revision() : 0;
		const uint64_t identity = cache != nullptr ? cache->Identity() : 0;
		const bool rebuild = generation != mirror.Generation || identity != mirror.CacheIdentity;

		// **Collected first and written after**, because adding a `Program` to
		// an instance that has none moves its row to another archetype, and a
		// structural change inside `Each` is deferred - which would make the
		// state this function reads back a tick later than the state it wrote.
		std::vector<std::pair<ecs::Entity, core::Name>> pending;

		const ecs::ClassId local = LocalScriptClass();
		const ecs::ClassId module = ModuleScriptClass();

		// The Luau container is in every script class's component set, whichever
		// language the instance is set to run - `ScriptsIn` walks the same way
		// and for the same reason.
		store.Each<const LuaSourceContainer>([&](ecs::Entity instance, const LuaSourceContainer &lua) {
			// The query already has the Luau path; only JavaScript needs another component lookup.
			core::Name path = lua.Path;
			if (ActiveLanguageOf(store, instance) == Language::JavaScript) {
				const JavaScriptSourceContainer *javascript = store.Get<JavaScriptSourceContainer>(instance);
				path = javascript != nullptr ? javascript->Path : core::Name{};
			}
			if (!path.IsValid()) {
				return;
			}

			// **The cheapest question first, and it is the one that answers on
			// every ordinary tick.** A row that already names this path is
			// finished unless the table moved, so the class lookup below - which
			// is a class id and two `IsA` walks - is only paid for a script that
			// needs looking at. Ordering it the other way measured 45 µs a tick
			// over fifty scripts against 29 µs, at `-O0`, for the same answer.
			const Program *held = store.Get<Program>(instance);
			if (!rebuild && held != nullptr && held->Path == path) {
				return;
			}

			const ecs::ClassId owner = store.ClassOf(instance);
			if (!ecs::Classes::IsA(owner, local) && !ecs::Classes::IsA(owner, module)) {
				return;
			}

			pending.emplace_back(instance, path);
		});

		std::string text;
		std::string error;
		for (const std::pair<ecs::Entity, core::Name> &entry : pending) {
			if (!ReadNamedSource(store, entry.second, text, error)) {
				continue;
			}

			// **Written only when it differs, and that is what bounds the
			// wire.** A rebuild is triggered by any write to the table, so one
			// script saved in an editor would otherwise mark every script in the
			// world changed and send every program again.
			const Program *held = store.Get<Program>(entry.first);
			if (held != nullptr && held->Path == entry.second && held->Text == text) {
				continue;
			}

			store.Set(entry.first, Program{entry.second, text});
		}

		mirror.Generation = generation;
		mirror.CacheIdentity = identity;
	}

	bool ReadSource(const ecs::Store &store, core::Name path, std::string &out, std::string &error) {
		out.clear();
		error.clear();

		if (!path.IsValid()) {
			error = "no source path";
			return false;
		}

		// **The cache first, and a hit never touches the disk.** That ordering
		// is what makes an unsaved edit in the studio the thing that runs, and
		// it is why `ReadSource` exists as one function instead of two callers
		// each remembering to check.
		if (const auto *cache = store.Resource<SourceCache>()) {
			if (const std::string *text = cache->Find(path)) {
				out = *text;
				return true;
			}
		}

		// An absolute path is used as it stands. `operator/` already drops the
		// left side for an absolute right side, so this is what the standard
		// does anyway - said out loud because a reader checking whether
		// `--script /tmp/x.luau` works should not have to know that.
		const std::filesystem::path named(path.Text());
		const std::filesystem::path resolved = named.is_absolute() ? named : SourceFolderOf(store) / named;

		std::ifstream file(resolved, std::ios::binary);
		if (!file) {
			error = "could not open " + resolved.string();
			return false;
		}

		std::ostringstream contents;
		contents << file.rdbuf();
		out = contents.str();
		return true;
	}

	bool ReadProgram(
		const ecs::Store &store, ecs::Entity instance, core::Name &path, std::string &out, std::string &error
	) {
		out.clear();
		error.clear();

		path = ActiveSourceOf(store, instance);
		if (!path.IsValid()) {
			// Named, because the caller that raises this is `require` and "no
			// source path" tells an author nothing about which module.
			error = "'" + std::string(store.InstanceNameOf(instance).Text()) + "' has no source";
			return false;
		}

		if (ReadCached(store, path, out)) return true;

		// **The path is compared rather than trusted.** A row is a mirror of
		// whatever the instance pointed at when it was written, and an author
		// who has since pointed the instance somewhere else must not get the old
		// program back - which is exactly what a replica would do with a
		// container that changed and a row that had not caught up.
		if (const Program *program = store.Get<Program>(instance); program != nullptr) {
			if (program->Path == path) {
				out = program->Text;
				return true;
			}
		}

		return ReadNamedSource(store, path, out, error);
	}

	bool IsSourceContainer(const ecs::Store &store, ecs::Entity instance) {
		static const core::Name CONTAINER("LuaSourceContainer");
		const ecs::ClassId container = ecs::Classes::Find(CONTAINER);
		return container.IsValid() && store.Alive(instance) && store.IsA(instance, container);
	}

	bool ReadScriptSourceText(
		const ecs::Store &store, ecs::Entity instance, std::string &out, std::string &error
	) {
		if (!IsSourceContainer(store, instance)) {
			error = "Source belongs to a Script, LocalScript or ModuleScript";
			return false;
		}
		core::Name path;
		return ReadProgram(store, instance, path, out, error);
	}

	bool WriteScriptSourceText(
		ecs::Store &store, ecs::Entity instance, std::string_view text, std::string &error
	) {
		if (!IsSourceContainer(store, instance)) {
			error = "Source belongs to a Script, LocalScript or ModuleScript";
			return false;
		}
		if (store.AdoptOnly() && !ecs::Store::IsPredicted(instance)) {
			error = "Source cannot be set here: this world is a replica, and the authority owns this script";
			return false;
		}

		const auto hash = assets::Hasher::Of(std::as_bytes(std::span(text.data(), text.size())));
		const bool javascript = ActiveLanguageOf(store, instance) == Language::JavaScript;
		const core::Name key("source/" + hash.ToHex() + (javascript ? ".js" : ".luau"));

		if (store.Resource<SourceCache>() == nullptr) store.SetResource(SourceCache{});
		store.ResourceMutable<SourceCache>()->Set(key, text);
		SetSourcePath(store, instance, key);
		return true;
	}
}

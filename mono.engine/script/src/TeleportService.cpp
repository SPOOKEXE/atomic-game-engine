// `TeleportService`, and the two classes it hands scripts, in neither language.
//
// Roblox's service with place names where Roblox has place ids. The server's
// calls move players; a client's calls ask for its own player to be moved, and
// `TeleportRequested` decides. Every call ends in `TeleportPlayers` or
// `QueueTeleportRequest`, so the rules live in `Teleport.cpp`.
//
// **What crosses is a name and a payload, never an entity.** The destination
// rebuilds the player from its own class definitions, so two worlds never have
// to agree about what a `Player` is made of.
//
// @tier L9 · shared

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/script/Codec.hpp>
#include <engine/script/LuauTags.hpp>
#include <engine/script/ScriptCall.hpp>
#include <engine/script/ServiceSurface.hpp>
#include <engine/script/Teleport.hpp>
#include <engine/script/TeleportRequest.hpp>
#include <engine/world/Postbox.hpp>

#include <array>
#include <cstddef>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace engine::script {

	namespace {
		namespace scene = engine::scene;
		using ecs::Store;

		constexpr const char *TELEPORT_METHODS_KEY = "engine.teleportservice.methods";

		// Bounds on `SetTeleportSetting`, which lives as long as the client does.
		constexpr size_t MAXIMUM_TELEPORT_SETTINGS = 128;
		constexpr size_t MAXIMUM_TELEPORT_SETTING_BYTES = 64u * 1024u;

		[[noreturn]] void Refuse(ScriptCall &call, const char *method, std::string_view why) {
			call.Raise((std::string(method) + ": " + std::string(why)).c_str());
			std::abort();
		}

		// Whether this world only copies somebody else's. Both flags, because the
		// bus and the store each record it.
		bool IsCopy(Store &store) {
			return world::Postbox(store).IsReplica() || store.AdoptOnly();
		}

		std::string OptionalText(ScriptCall &call, size_t index) {
			return call.IsNil(index) ? std::string{} : call.AsString(index);
		}

		ScriptValue ReadData(ScriptCall &call, size_t index, const char *method) {
			ScriptValue data;
			if (call.IsNil(index)) return data;
			CodecStatus why = CodecStatus::Ok;
			if (!call.ReadValue(index, data, why))
				Refuse(call, method, std::string("the data cannot cross a world boundary: ") + Describe(why));
			return data;
		}

		ecs::Entity LocalPlayerOf(const Store &store) {
			const auto *local = store.Resource<scene::LocalPlayer>();
			return local == nullptr || !store.Alive(local->Instance) ? ecs::NULL_ENTITY : local->Instance;
		}

		ecs::Entity AsPlayer(ScriptCall &call, size_t index, const char *method) {
			const ecs::Entity player = call.AsInstance(index);
			if (!call.World().Alive(player) || !call.World().IsA(player, scene::PlayerClass()))
				Refuse(call, method, "the player must be a Player");
			return player;
		}

		TeleportBaggage &Baggage(Store &store) {
			if (!store.HasResource<TeleportBaggage>()) store.SetResource(TeleportBaggage{});
			return *store.ResourceMutable<TeleportBaggage>();
		}

		// The client's half of the service. A server has no screen to carry a gui
		// on and no client to keep settings for.
		void RequireClient(ScriptCall &call, const char *method) {
			if (!call.Role().Client)
				Refuse(call, method, "only a client has one; call it from a LocalScript");
		}

		void RequireServer(ScriptCall &call, const char *method) {
			if (IsCopy(call.World()))
				Refuse(
					call, method, "only the server moves players; a client asks with TeleportService:Teleport"
				);
		}

		// `TeleportService:SetTeleportGui(gui)`'s write, shared with every
		// `customLoadingScreen` argument.
		void ChooseTeleportGui(ScriptCall &call, size_t index, const char *method) {
			RequireClient(call, method);
			if (call.IsNil(index)) {
				Baggage(call.World()).LeavingGui = ecs::NULL_ENTITY;
				return;
			}
			const ecs::Entity gui = call.AsInstance(index);
			if (!call.World().IsA(gui, ecs::Classes::Find(core::Name("ScreenGui"))))
				Refuse(call, method, "the loading gui must be a ScreenGui");
			Baggage(call.World()).LeavingGui = gui;
		}

		void ReadParty(ScriptCall &call, size_t index, std::vector<ecs::Entity> &players) {
			call.ReadInstances(index, players);
		}

		TeleportServer Send(
			ScriptCall &call,
			const char *method,
			const TeleportTarget &target,
			std::span<const ecs::Entity> players,
			const ScriptValue &data
		) {
			TeleportRefusal refusal;
			const auto server = TeleportPlayers(call.World(), target, players, &data, refusal);
			if (!server.has_value()) Refuse(call, method, refusal.Message);
			return *server;
		}

		// The three calls that move one player, on either side. On a client the
		// player defaults to the local one and nobody else may be named.
		void SendOne(
			ScriptCall &call,
			const char *method,
			const TeleportTarget &target,
			size_t playerIndex,
			size_t dataIndex,
			size_t guiIndex
		) {
			Store &store = call.World();
			const ScriptValue data = ReadData(call, dataIndex, method);
			if (!call.IsNil(guiIndex)) ChooseTeleportGui(call, guiIndex, method);

			const ecs::Entity local = LocalPlayerOf(store);
			if (call.IsNil(playerIndex) && local == ecs::NULL_ENTITY)
				Refuse(call, method, "the server must say which player");
			const ecs::Entity player = call.IsNil(playerIndex) ? local : AsPlayer(call, playerIndex, method);

			if (!IsCopy(store)) {
				Send(call, method, target, std::array{player}, data);
				return;
			}
			if (player != local)
				Refuse(call, method, "a client may only ask for its own player to be teleported");
			std::string failure;
			if (!QueueTeleportRequest(store, target, data, failure)) call.Raise(failure.c_str());
			TeleportNotice asked;
			asked.Player = player;
			asked.State = TeleportState::RequestedFromServer;
			asked.Place = target.Place;
			asked.Spawn = target.Spawn;
			LogTeleportNotice(store, std::move(asked));
		}

		// `TeleportService:Teleport(place, player?, data?, loadingGui?)`
		void Teleport(ScriptCall &call) {
			TeleportTarget target;
			target.Place = call.AsString(0);
			SendOne(call, "Teleport", target, 1, 2, 3);
		}

		// `TeleportService:TeleportToPlaceInstance(place, jobId, player?, spawn?, data?, loadingGui?)`
		void TeleportToPlaceInstance(ScriptCall &call) {
			TeleportTarget target;
			target.Place = call.AsString(0);
			target.Instance = call.AsString(1);
			target.Spawn = OptionalText(call, 3);
			SendOne(call, "TeleportToPlaceInstance", target, 2, 4, 5);
		}

		// `TeleportService:TeleportToSpawnByName(place, spawn, player?, data?, loadingGui?)`
		void TeleportToSpawnByName(ScriptCall &call) {
			TeleportTarget target;
			target.Place = call.AsString(0);
			target.Spawn = call.AsString(1);
			SendOne(call, "TeleportToSpawnByName", target, 2, 3, 4);
		}

		// `TeleportService:TeleportAsync(place, players, options?)`
		void TeleportAsync(ScriptCall &call) {
			constexpr const char *METHOD = "TeleportAsync";
			RequireServer(call, METHOD);
			TeleportTarget target;
			target.Place = call.AsString(0);
			std::vector<ecs::Entity> players;
			ReadParty(call, 1, players);

			ScriptValue data;
			if (!call.IsNil(2)) {
				target.Options = call.AsInstance(2);
				const auto *options = call.World().Get<TeleportOptions>(target.Options);
				if (options == nullptr)
					Refuse(call, METHOD, "the third argument must be Instance.new(\"TeleportOptions\")");
				target.Instance = options->ServerInstanceId;
				target.AccessCode = options->ReservedServerAccessCode;
				target.Reserve = options->ShouldReserveServer;
				if (!options->Data.empty()) (void)Decode(options->Data, data);
			}

			const TeleportServer server = Send(call, METHOD, target, players, data);
			ScriptValue result{ValueTag::Map};
			ScriptValue id{ValueTag::String};
			id.Text = server.PrivateServer;
			ScriptValue code{ValueTag::String};
			code.Text = server.AccessCode;
			result.Entries.emplace_back("PrivateServerId", std::move(id));
			result.Entries.emplace_back("ReservedServerAccessCode", std::move(code));
			call.ReturnValue(result);
		}

		// `TeleportService:TeleportPartyAsync(place, players, data?, loadingGui?) -> jobId`
		void TeleportPartyAsync(ScriptCall &call) {
			constexpr const char *METHOD = "TeleportPartyAsync";
			RequireServer(call, METHOD);
			TeleportTarget target;
			target.Place = call.AsString(0);
			std::vector<ecs::Entity> players;
			ReadParty(call, 1, players);
			const ScriptValue data = ReadData(call, 2, METHOD);
			if (!call.IsNil(3)) ChooseTeleportGui(call, 3, METHOD);
			call.ReturnString(Send(call, METHOD, target, players, data).Instance);
		}

		// `TeleportService:TeleportToPrivateServer(place, code, players, spawn?, data?, loadingGui?)`
		void TeleportToPrivateServer(ScriptCall &call) {
			constexpr const char *METHOD = "TeleportToPrivateServer";
			RequireServer(call, METHOD);
			TeleportTarget target;
			target.Place = call.AsString(0);
			target.AccessCode = call.AsString(1);
			if (target.AccessCode.empty()) Refuse(call, METHOD, "the access code is empty");
			std::vector<ecs::Entity> players;
			ReadParty(call, 2, players);
			target.Spawn = OptionalText(call, 3);
			const ScriptValue data = ReadData(call, 4, METHOD);
			if (!call.IsNil(5)) ChooseTeleportGui(call, 5, METHOD);
			Send(call, METHOD, target, players, data);
		}

		// `TeleportService:ReserveServerAsync(place) -> accessCode, privateServerId`
		//
		// Draws the code and starts nothing: the server starts when the first
		// group is sent to it, so a code nobody uses costs nothing.
		void ReserveServerAsync(ScriptCall &call) {
			constexpr const char *METHOD = "ReserveServerAsync";
			RequireServer(call, METHOD);
			if (call.AsString(0).empty()) Refuse(call, METHOD, "the place is empty");
			const auto *handoffs = call.World().Resource<TeleportHandoffs>();
			if (handoffs == nullptr || handoffs->Reservable.empty())
				Refuse(
					call,
					METHOD,
					"this host starts no reserved servers; run the server with --reserved-servers N"
				);
			const std::string code = DrawTeleportSecret();
			const std::string id = PrivateServerIdOf(code);
			call.ReturnTuple(std::array<std::string_view, 2>{code, id});
		}

		// `TeleportService:GetLocalPlayerTeleportData()`. Nil on a server, which
		// is the point of the name, and for a player who connected directly.
		void GetLocalPlayerTeleportData(ScriptCall &call) {
			const auto join = ReadTeleportJoin(call.World(), LocalPlayerOf(call.World()));
			if (!join.has_value()) {
				call.ReturnNil();
				return;
			}
			call.ReturnValue(join->Data);
		}

		// `TeleportService:GetArrivingTeleportGui()`
		void GetArrivingTeleportGui(ScriptCall &call) {
			const auto *baggage = call.World().Resource<TeleportBaggage>();
			const ecs::Entity gui = baggage == nullptr ? ecs::NULL_ENTITY : baggage->ArrivedGui;
			call.ReturnInstance(call.World().Alive(gui) ? gui : ecs::NULL_ENTITY);
		}

		// `TeleportService:SetTeleportGui(gui)`
		void SetTeleportGui(ScriptCall &call) {
			ChooseTeleportGui(call, 0, "SetTeleportGui");
		}

		// `TeleportService:SetTeleportSetting(name, value)`
		void SetTeleportSetting(ScriptCall &call) {
			constexpr const char *METHOD = "SetTeleportSetting";
			RequireClient(call, METHOD);
			const std::string name = call.AsString(0);
			ScriptValue value = ReadData(call, 1, METHOD);
			std::vector<std::byte> bytes;
			if (const CodecStatus status = Encode(value, bytes); status != CodecStatus::Ok)
				Refuse(call, METHOD, Describe(status));
			if (name.size() > MAXIMUM_TELEPORT_NAME_BYTES || bytes.size() > MAXIMUM_TELEPORT_SETTING_BYTES)
				Refuse(call, METHOD, "a setting is at most 256 bytes of name and 65536 bytes of value");
			auto &settings = Baggage(call.World()).Settings;
			if (value.Tag == ValueTag::Nil) {
				settings.erase(name);
				return;
			}
			if (!settings.contains(name) && settings.size() >= MAXIMUM_TELEPORT_SETTINGS)
				Refuse(call, METHOD, "a client keeps at most 128 teleport settings");
			settings[name] = std::move(value);
		}

		// `TeleportService:GetTeleportSetting(name)`
		void GetTeleportSetting(ScriptCall &call) {
			RequireClient(call, "GetTeleportSetting");
			const auto *baggage = call.World().Resource<TeleportBaggage>();
			if (baggage != nullptr)
				if (const auto found = baggage->Settings.find(call.AsString(0));
					found != baggage->Settings.end()) {
					call.ReturnValue(found->second);
					return;
				}
			call.ReturnNil();
		}

		// `TeleportService.TeleportRequested = function(request) -> result`
		//
		// The handler is write-only: only the authority invokes it, and handing a
		// script another script's closure would violate the VM boundary.
		void GetTeleportRequested(ScriptCall &call) {
			call.ReturnNil();
		}

		void SetTeleportRequested(ScriptCall &call) {
			Store &store = call.World();
			if (auto *previous = store.ResourceMutable<TeleportRequestHandler>();
				previous != nullptr && previous->Callback.Valid()) {
				call.ReleaseHostCallback(previous->Callback);
			}

			if (call.IsNil(0)) {
				store.RemoveResource<TeleportRequestHandler>();
				return;
			}
			store.SetResource(TeleportRequestHandler{call.RetainHostCallback(0)});
		}

		// `Player:GetJoinData()`, empty for a player who connected directly.
		void PlayerGetJoinData(ScriptCall &call) {
			if (!call.World().IsA(call.Subject(), scene::PlayerClass()))
				call.Raise("GetJoinData is a Player method");
			ScriptValue result{ValueTag::Map};
			if (const auto join = ReadTeleportJoin(call.World(), call.Subject()); join.has_value()) {
				ScriptValue place{ValueTag::String};
				place.Text = join->SourcePlace;
				ScriptValue instance{ValueTag::String};
				instance.Text = join->SourceInstance;
				ScriptValue members{ValueTag::Array};
				for (const int64_t member : join->Members) {
					ScriptValue id{ValueTag::Number};
					id.Number = static_cast<double>(member);
					members.Items.push_back(std::move(id));
				}
				result.Entries.emplace_back("SourcePlaceId", std::move(place));
				result.Entries.emplace_back("SourceJobId", std::move(instance));
				result.Entries.emplace_back("Members", std::move(members));
				if (join->Data.Tag != ValueTag::Nil) result.Entries.emplace_back("TeleportData", join->Data);
			}
			call.ReturnValue(result);
		}

		TeleportOptions ReadOptions(ScriptCall &call, const char *method) {
			const auto *options = call.World().Get<TeleportOptions>(call.Subject());
			if (options == nullptr)
				call.Raise((std::string(method) + " is a TeleportOptions method").c_str());
			return *options;
		}

		// `TeleportOptions:SetTeleportData(data)`
		void OptionsSetTeleportData(ScriptCall &call) {
			constexpr const char *METHOD = "SetTeleportData";
			TeleportOptions options = ReadOptions(call, METHOD);
			ScriptValue data = ReadData(call, 0, METHOD);
			options.Data.clear();
			if (data.Tag != ValueTag::Nil)
				if (const CodecStatus status = Encode(data, options.Data); status != CodecStatus::Ok)
					Refuse(call, METHOD, Describe(status));
			call.World().Set(call.Subject(), options);
		}

		// `TeleportOptions:GetTeleportData()`
		void OptionsGetTeleportData(ScriptCall &call) {
			const TeleportOptions options = ReadOptions(call, "GetTeleportData");
			ScriptValue data;
			if (!options.Data.empty()) (void)Decode(options.Data, data);
			call.ReturnValue(data);
		}

		constexpr std::array<ServiceMethod, 13> TELEPORT{{
			{"Teleport", Teleport},
			{"TeleportAsync", TeleportAsync},
			{"TeleportPartyAsync", TeleportPartyAsync},
			{"TeleportToPlaceInstance", TeleportToPlaceInstance},
			{"TeleportToPrivateServer", TeleportToPrivateServer},
			{"TeleportToSpawnByName", TeleportToSpawnByName},
			{"ReserveServerAsync", ReserveServerAsync},
			{"GetLocalPlayerTeleportData", GetLocalPlayerTeleportData},
			{"GetArrivingTeleportGui", GetArrivingTeleportGui},
			{"SetTeleportGui", SetTeleportGui},
			{"SetTeleportSetting", SetTeleportSetting},
			{"GetTeleportSetting", GetTeleportSetting},
			// The name ported games still call.
			{"ReserveServer", ReserveServerAsync},
		}};

		constexpr std::array<ServiceProperty, 1> TELEPORT_PROPERTIES{{
			{"TeleportRequested", GetTeleportRequested, SetTeleportRequested},
		}};

		constexpr std::array<ServiceSignal, 3> TELEPORT_SIGNALS{{
			{"TeleportResult", SignalKind::TeleportResult},
			{"TeleportInitFailed", SignalKind::TeleportInitFailed},
			{"LocalPlayerArrivedFromTeleport", SignalKind::LocalPlayerArrivedFromTeleport},
		}};

		constexpr std::array<InstanceMethod, 3> TELEPORT_INSTANCE_METHODS{{
			{"GetJoinData", PlayerGetJoinData},
			{"SetTeleportData", OptionsSetTeleportData},
			{"GetTeleportData", OptionsGetTeleportData},
		}};

		constexpr ecs::PropertyDoc OPTIONS_PROPERTY_DOCS[] = {
			{"ServerInstanceId",
			 "The game.JobId of the server to join. Empty joins the place's public server."},
			{"ReservedServerAccessCode",
			 "The code ReserveServerAsync returned. Empty joins a public server."},
			{"ShouldReserveServer", "Sends the group to a new private server."},
		};
	}

	void RegisterTeleportClasses() {
		const std::array state{ecs::Components::Of<TeleportOptions>()};
		const ecs::ClassId options =
			ecs::Classes::Register("TeleportOptions", ecs::Classes::Find(core::Name("Instance")), state);
		ecs::Classes::Property<&TeleportOptions::ServerInstanceId>(options, "ServerInstanceId");
		ecs::Classes::Property<&TeleportOptions::ReservedServerAccessCode>(
			options, "ReservedServerAccessCode"
		);
		ecs::Classes::Property<&TeleportOptions::ShouldReserveServer>(options, "ShouldReserveServer");
		ecs::Classes::Document(options, OPTIONS_PROPERTY_DOCS);
	}

	std::span<const InstanceMethod> TeleportInstanceMethods() {
		return TELEPORT_INSTANCE_METHODS;
	}

	const ServiceSurface &TeleportServiceSurface() {
		static const ServiceSurface SURFACE = [] {
			ServiceSurface surface;
			surface.Name = "TeleportService";
			surface.Methods = TELEPORT;
			surface.Properties = TELEPORT_PROPERTIES;
			surface.Signals = TELEPORT_SIGNALS;
			surface.Tag = TAG_TELEPORT_SERVICE;
			surface.MethodsKey = TELEPORT_METHODS_KEY;
			return surface;
		}();
		return SURFACE;
	}
}

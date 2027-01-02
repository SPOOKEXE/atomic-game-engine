// See `CharacterMethods.hpp`.

#include "CharacterMethods.hpp"

#include "ArgumentScratch.hpp"

#include <engine/core/Metrics.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/CharacterOutfits.hpp>
#include <engine/scene/characters/CharacterState.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Fidelity.hpp>
#include <engine/scene/characters/Intent.hpp>
#include <engine/scene/characters/LocalIntent.hpp>
#include <engine/script/Codec.hpp>
#include <engine/script/ScriptCall.hpp>
#include <engine/script/ShardCopies.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace engine::script {

	namespace {
		using ecs::Entity;

		// A write on a replica would be overwritten by the next delta, so it
		// is refused by name instead of half working.
		void RequireAuthority(ScriptCall &call, const char *method) {
			if ((call.Role().Client && !call.Role().Server) || call.World().AdoptOnly()) {
				call.Raise((std::string(method) + " is the server's; a client cannot change it").c_str());
			}
		}

		void RequireClass(ScriptCall &call, std::string_view klass, const char *method) {
			if (!call.World().IsA(call.Subject(), ecs::Classes::Find(core::Name(klass)))) {
				call.Raise((std::string(method) + " is a " + std::string(klass) + " method").c_str());
			}
		}

		core::Vector3 ReadVector3(ScriptCall &call, size_t index, const char *method) {
			ecs::AttributeValue &value = ArgumentScratch();
			call.ReadAttribute(index, value);
			if (value.Type != ecs::PropertyType::Vector3 || !std::isfinite(value.Vector3.X) ||
				!std::isfinite(value.Vector3.Y) || !std::isfinite(value.Vector3.Z)) {
				call.Raise((std::string(method) + " needs a finite Vector3").c_str());
			}
			return value.Vector3;
		}

		// An optional instance argument: null for absent or nil.
		Entity OptionalInstance(ScriptCall &call, size_t index) {
			return call.Arguments() <= index || call.IsNil(index) ? ecs::NULL_ENTITY : call.AsInstance(index);
		}

		// The humanoid of the character model an argument names. Raises for
		// anything that is not one.
		Entity CharacterHumanoid(ScriptCall &call, size_t index, const char *method) {
			const Entity model = call.AsInstance(index);
			const Entity humanoid = scene::HumanoidOfCharacter(call.World(), model);
			if (humanoid == ecs::NULL_ENTITY) {
				call.Raise((std::string(method) + " needs a character model with a Humanoid").c_str());
			}
			return humanoid;
		}

		// A lease token: a whole number in the generation's range.
		uint32_t ReadToken(ScriptCall &call, size_t index, const char *method) {
			const double token = call.AsNumber(index);
			if (!(token >= 0.0) || token > static_cast<double>(std::numeric_limits<uint32_t>::max()) ||
				std::floor(token) != token) {
				call.Raise((std::string(method) + " needs a token from AcquireDriver").c_str());
			}
			return static_cast<uint32_t>(token);
		}
	}

	namespace {
		// `humanoid:Move(direction, relativeToCamera?)`: through the implicit
		// script lease, on the authority only.
		void HumanoidMove(ScriptCall &call) {
			ecs::Store &store = call.World();
			RequireAuthority(call, "Humanoid:Move");
			core::Vector3 direction = ReadVector3(call, 0, "Humanoid:Move");
			// Roblox turns the direction by the camera's heading. A world with
			// no active camera (a dedicated server) leaves it as given.
			if (call.OptionalBoolean(1, false)) direction = scene::CameraRelative(store, direction);
			const uint32_t lease = scene::ImplicitScriptDriver(store, call.Subject(), call.Source());
			(void)scene::WriteIntent(store, call.Subject(), lease, direction, false);
		}

		// `player:Move(direction, relativeToCamera?)`: the local player's request
		// on a client. On the authority it steers the active character through
		// the player's own lease when the player possesses it (a move that, like
		// a client's, lapses unless repeated), otherwise as `Humanoid:Move`.
		void PlayerMove(ScriptCall &call) {
			ecs::Store &store = call.World();
			const auto *local = store.Resource<scene::LocalPlayer>();
			const bool relative = call.OptionalBoolean(1, false);
			if (local != nullptr && local->Instance == call.Subject()) {
				if (!scene::SetLocalMove(store, ReadVector3(call, 0, "Player:Move"), relative)) {
					call.Raise("Player:Move needs a finite Vector3");
				}
				return;
			}
			RequireAuthority(call, "Player:Move on another player");
			core::Vector3 direction = ReadVector3(call, 0, "Player:Move");
			const auto *rig = store.Get<scene::Character>(scene::CharacterOf(store, call.Subject()));
			if (rig == nullptr) return;
			if (relative) direction = scene::CameraRelative(store, direction);
			uint32_t lease = scene::PlayerDriverOf(store, rig->Humanoid, call.Subject());
			if (lease == 0) lease = scene::ImplicitScriptDriver(store, rig->Humanoid, call.Source());
			(void)scene::WriteIntent(store, rig->Humanoid, lease, direction, false);
		}
	}

	void Move(ScriptCall &call) {
		ecs::Store &store = call.World();
		if (store.Has<scene::Humanoid>(call.Subject())) {
			HumanoidMove(call);
			return;
		}
		if (store.IsA(call.Subject(), ecs::Classes::Find(core::Name("Player")))) {
			PlayerMove(call);
			return;
		}
		call.Raise("Move is a Humanoid or Player method");
	}

	void PlayerSetFacingDirection(ScriptCall &call) {
		RequireClass(call, "Player", "SetFacingDirection");
		const auto *local = call.World().Resource<scene::LocalPlayer>();
		if (local == nullptr || local->Instance != call.Subject()) {
			call.Raise("Player:SetFacingDirection is the local player's, on its own client");
		}
		(void)scene::SetLocalFacing(call.World(), ReadVector3(call, 0, "Player:SetFacingDirection"));
	}

	void PlayerGetCharacters(ScriptCall &call) {
		RequireClass(call, "Player", "GetCharacters");
		const std::vector<Entity> roster = scene::RosterOf(call.World(), call.Subject());
		call.ReturnInstances(roster);
	}

	void PlayerAddCharacter(ScriptCall &call) {
		RequireClass(call, "Player", "AddCharacter");
		RequireAuthority(call, "Player:AddCharacter");
		call.ReturnBoolean(scene::AddRosterCharacter(call.World(), call.Subject(), call.AsInstance(0)));
	}

	void PlayerRemoveCharacter(ScriptCall &call) {
		RequireClass(call, "Player", "RemoveCharacter");
		RequireAuthority(call, "Player:RemoveCharacter");
		call.ReturnBoolean(scene::RemoveRosterCharacter(call.World(), call.Subject(), call.AsInstance(0)));
	}

	void PlayerSetActiveCharacter(ScriptCall &call) {
		RequireClass(call, "Player", "SetActiveCharacter");
		RequireAuthority(call, "Player:SetActiveCharacter");
		call.ReturnBoolean(
			scene::SetActiveCharacter(call.World(), call.Subject(), OptionalInstance(call, 0))
		);
	}

	void CharacterServiceCreateCharacter(ScriptCall &call) {
		RequireClass(call, "CharacterService", "CreateCharacter");
		RequireAuthority(call, "CharacterService:CreateCharacter");
		ecs::Store &store = call.World();

		core::Name name("Character");
		core::Name outfit(scene::DEFAULT_OUTFIT);
		core::CFrame frame;
		Entity parent = ecs::NULL_ENTITY;
		if (call.Arguments() > 0 && !call.IsNil(0)) {
			std::vector<std::string> fields;
			call.ReadFieldNames(0, fields);
			for (const std::string &field : fields) {
				bool read = true;
				if (field == "Name") {
					read = call.ReadFieldProperty(0, field, ecs::PropertyType::Name, {}, &name);
				} else if (field == "Outfit") {
					read = call.ReadFieldProperty(0, field, ecs::PropertyType::Name, {}, &outfit);
				} else if (field == "CFrame") {
					read = call.ReadFieldProperty(0, field, ecs::PropertyType::CFrame, {}, &frame);
				} else if (field == "Parent") {
					read = call.ReadFieldProperty(0, field, ecs::PropertyType::Reference, {}, &parent);
				} else {
					call.Raise(("CreateCharacter: unknown option '" + field + "'").c_str());
				}
				if (!read) {
					call.Raise(("CreateCharacter: option '" + field + "' has the wrong type").c_str());
				}
			}
		}
		if (!outfit.IsValid() || scene::FindOutfit(outfit.Text()) == nullptr) {
			call.Raise("CreateCharacter: Outfit names no preset; see GetOutfits");
		}
		if (parent != ecs::NULL_ENTITY && !store.Alive(parent)) {
			call.Raise("CreateCharacter: Parent is not a live instance");
		}

		scene::CharacterDesc desc;
		desc.Frame = frame;
		const std::string label = name.IsValid() ? std::string(name.Text()) : std::string("Character");
		desc.Name = label;
		desc.Outfit = outfit.Text();
		const Entity model = scene::MakeCharacter(store, desc);
		if (model == ecs::NULL_ENTITY) {
			call.Raise("CreateCharacter: this world has no Workspace to build in");
		}
		if (parent != ecs::NULL_ENTITY) {
			(void)store.SetParent(model, parent);
		}
		call.ReturnInstance(model);
	}

	void CharacterServiceGetOutfits(ScriptCall &call) {
		RequireClass(call, "CharacterService", "GetOutfits");
		std::vector<std::string_view> names;
		for (const scene::OutfitPreset &preset : scene::OutfitPresets()) {
			names.push_back(preset.Name);
		}
		call.ReturnStrings(names);
	}

	void CharacterServiceAcquireDriver(ScriptCall &call) {
		RequireClass(call, "CharacterService", "AcquireDriver");
		RequireAuthority(call, "CharacterService:AcquireDriver");
		const Entity humanoid = CharacterHumanoid(call, 0, "AcquireDriver");
		const std::optional<scene::DriverKind> kind = scene::ParseDriverKind(call.AsString(1));
		if (!kind || *kind == scene::DriverKind::None || *kind == scene::DriverKind::Player) {
			call.Raise("AcquireDriver: kind must be \"Script\", \"Bot\" or \"Replay\"");
		}
		const uint32_t token = scene::AcquireDriver(call.World(), humanoid, *kind, call.Source());
		if (token == 0) {
			call.ReturnNil();
			return;
		}
		call.ReturnNumber(static_cast<double>(token));
	}

	void CharacterServiceSetIntent(ScriptCall &call) {
		RequireClass(call, "CharacterService", "SetIntent");
		RequireAuthority(call, "CharacterService:SetIntent");
		const Entity humanoid = CharacterHumanoid(call, 0, "SetIntent");
		const uint32_t token = ReadToken(call, 1, "SetIntent");
		const core::Vector3 move = ReadVector3(call, 2, "SetIntent");
		const bool jump = call.OptionalBoolean(3, false);
		const core::Vector3 facing =
			call.Arguments() > 4 && !call.IsNil(4) ? ReadVector3(call, 4, "SetIntent") : core::Vector3{};
		call.ReturnBoolean(scene::WriteIntent(call.World(), humanoid, token, move, jump, facing));
	}

	void CharacterServiceReleaseDriver(ScriptCall &call) {
		RequireClass(call, "CharacterService", "ReleaseDriver");
		RequireAuthority(call, "CharacterService:ReleaseDriver");
		const Entity humanoid = CharacterHumanoid(call, 0, "ReleaseDriver");
		(void)scene::ReleaseDriver(call.World(), humanoid, ReadToken(call, 1, "ReleaseDriver"));
	}

	namespace {
		// The longest state name a script may name, so a request cannot intern
		// an arbitrarily long string.
		constexpr size_t MAXIMUM_STATE_NAME = 64;

		// A state name argument: an `Enum.HumanoidStateType`, or a non-empty string.
		core::Name ReadState(ScriptCall &call, size_t index, const char *method) {
			core::Name member;
			if (call.ReadEnum(index, core::Name("HumanoidStateType"), member)) return member;
			const std::string name = call.AsString(index);
			if (name.empty() || name.size() > MAXIMUM_STATE_NAME)
				call.Raise((std::string(method) + " needs a state name of 1 to 64 characters").c_str());
			return core::Name(name);
		}
	}

	void HumanoidGetState(ScriptCall &call) {
		RequireClass(call, "Humanoid", "GetState");
		call.ReturnString(scene::CharacterStateOf(call.World(), call.Subject()).Text());
	}

	void HumanoidChangeState(ScriptCall &call) {
		RequireClass(call, "Humanoid", "ChangeState");
		const core::Name state = ReadState(call, 0, "Humanoid:ChangeState");
		// The one state a client decides for its own character, and leaving it.
		ecs::Store &store = call.World();
		if (store.AdoptOnly() && scene::CharacterStateEnabled(store, call.Subject(), state)) {
			const bool standing = state == core::Name(scene::PLATFORM_STATE);
			if ((standing || scene::PlatformStandOf(store, call.Subject())) &&
				scene::SetLocalPlatformStand(store, call.Subject(), standing)) {
				call.ReturnBoolean(true);
				return;
			}
		}
		RequireAuthority(call, "Humanoid:ChangeState");
		call.ReturnBoolean(scene::RequestCharacterState(call.World(), call.Subject(), state));
	}

	void HumanoidSetStateEnabled(ScriptCall &call) {
		RequireClass(call, "Humanoid", "SetStateEnabled");
		RequireAuthority(call, "Humanoid:SetStateEnabled");
		const core::Name state = ReadState(call, 0, "Humanoid:SetStateEnabled");
		const bool enabled = call.OptionalBoolean(1, true);
		if (!scene::SetCharacterStateEnabled(call.World(), call.Subject(), state, enabled))
			call.Raise("Humanoid:SetStateEnabled: too many states are disabled");
	}

	void HumanoidGetStateEnabled(ScriptCall &call) {
		RequireClass(call, "Humanoid", "GetStateEnabled");
		const core::Name state = ReadState(call, 0, "Humanoid:GetStateEnabled");
		call.ReturnBoolean(scene::CharacterStateEnabled(call.World(), call.Subject(), state));
	}

	void CharacterServiceGetDriver(ScriptCall &call) {
		RequireClass(call, "CharacterService", "GetDriver");
		const Entity humanoid = CharacterHumanoid(call, 0, "GetDriver");
		call.ReturnString(scene::DescribeDriverKind(scene::DriverOf(call.World(), humanoid)));
	}

	void CharacterServiceSetImportant(ScriptCall &call) {
		RequireClass(call, "CharacterService", "SetImportant");
		RequireAuthority(call, "CharacterService:SetImportant");
		const Entity humanoid = CharacterHumanoid(call, 0, "SetImportant");
		(void)scene::SetCharacterImportant(call.World(), humanoid, call.OptionalBoolean(1, true));
	}

	void CharacterServicePromote(ScriptCall &call) {
		RequireClass(call, "CharacterService", "Promote");
		RequireAuthority(call, "CharacterService:Promote");
		const Entity humanoid = CharacterHumanoid(call, 0, "Promote");
		const double seconds = call.AsNumber(1);
		// A day of ticks bounds the hold; past it a script wants SetImportant.
		if (!std::isfinite(seconds) || seconds < 0.0 || seconds > 86400.0)
			call.Raise("Promote needs seconds from 0 to 86400");
		(void)scene::PromoteCharacter(call.World(), humanoid, static_cast<float>(seconds));
	}

	namespace {
		ScriptValue FidelityText(std::string_view text) {
			ScriptValue value(ValueTag::String);
			value.Text = std::string(text);
			return value;
		}

		ScriptValue FidelityNumber(double number) {
			ScriptValue value(ValueTag::Number);
			value.Number = number;
			return value;
		}

		ScriptValue FidelityBoolean(bool on) {
			ScriptValue value(on ? ValueTag::True : ValueTag::False);
			value.Boolean = on;
			return value;
		}

		// The settings fields scripts name, in one table both methods read.
		struct FidelityField {
			std::string_view Name;
			float scene::CharacterFidelitySettings::*Field;
		};
		constexpr FidelityField FIDELITY_FIELDS[] = {
			{"ReducedDistance", &scene::CharacterFidelitySettings::ReducedDistance},
			{"CoarseDistance", &scene::CharacterFidelitySettings::CoarseDistance},
			{"DormantDistance", &scene::CharacterFidelitySettings::DormantDistance},
			{"Hysteresis", &scene::CharacterFidelitySettings::Hysteresis},
			{"PromotionSeconds", &scene::CharacterFidelitySettings::PromotionSeconds},
		};
	}

	void CharacterServiceGetFidelity(ScriptCall &call) {
		RequireClass(call, "CharacterService", "GetFidelity");
		const Entity humanoid = CharacterHumanoid(call, 0, "GetFidelity");
		const scene::CharacterFidelity *fidelity = scene::FidelityOf(call.World(), humanoid);
		const scene::CharacterFidelity shown = fidelity != nullptr ? *fidelity : scene::CharacterFidelity{};
		ScriptValue record(ValueTag::Map);
		record.Entries = {
			{"Tier", FidelityText(scene::DescribeTier(shown.Tier))},
			{"Reason", FidelityText(scene::DescribeReason(shown.Reason))},
			{"Interval", FidelityNumber(shown.Interval)},
		};
		call.ReturnValue(record);
	}

	void CharacterServiceSetFidelitySettings(ScriptCall &call) {
		RequireClass(call, "CharacterService", "SetFidelitySettings");
		RequireAuthority(call, "CharacterService:SetFidelitySettings");
		RaiseUnlessHome(call, "character fidelity settings are");
		ScriptValue given;
		CodecStatus why = CodecStatus::Ok;
		if (!call.ReadValue(0, given, why) || given.Tag != ValueTag::Map)
			call.Raise("SetFidelitySettings needs a table of settings");
		ecs::Store &store = call.World();
		const auto *current = store.Resource<scene::CharacterFidelitySettings>();
		scene::CharacterFidelitySettings settings =
			current != nullptr ? *current : scene::CharacterFidelitySettings{};
		for (const auto &[name, value] : given.Entries) {
			if (name == "Enabled") {
				if (value.Tag != ValueTag::True && value.Tag != ValueTag::False)
					call.Raise("SetFidelitySettings: Enabled must be a boolean");
				settings.Enabled = value.Tag == ValueTag::True;
				continue;
			}
			const auto field = std::ranges::find(FIDELITY_FIELDS, name, &FidelityField::Name);
			if (field == std::end(FIDELITY_FIELDS))
				call.Raise(("SetFidelitySettings: unknown setting '" + name + "'").c_str());
			if (value.Tag != ValueTag::Number || !std::isfinite(value.Number) || value.Number < 0.0 ||
				value.Number > 1.0e6)
				call.Raise(("SetFidelitySettings: " + name + " must be a number from 0 to 1e6").c_str());
			settings.*(field->Field) = static_cast<float>(value.Number);
		}
		if (!(settings.ReducedDistance <= settings.CoarseDistance &&
			  settings.CoarseDistance <= settings.DormantDistance))
			call.Raise("SetFidelitySettings: distances must ascend Reduced, Coarse, Dormant");
		store.SetResource(settings);
	}

	void CharacterServiceGetFidelitySettings(ScriptCall &call) {
		RequireClass(call, "CharacterService", "GetFidelitySettings");
		const auto *current = call.World().Resource<scene::CharacterFidelitySettings>();
		const scene::CharacterFidelitySettings settings =
			current != nullptr ? *current : scene::CharacterFidelitySettings{};
		ScriptValue record(ValueTag::Map);
		for (const FidelityField &field : FIDELITY_FIELDS)
			record.Entries.emplace_back(std::string(field.Name), FidelityNumber(settings.*(field.Field)));
		record.Entries.emplace_back("Enabled", FidelityBoolean(settings.Enabled));
		call.ReturnValue(record);
	}
}

namespace engine::script {
	void CharacterServiceGetStatistics(ScriptCall &call) {
		RequireClass(call, "CharacterService", "GetStatistics");
		constexpr std::pair<std::string_view, std::string_view> GAUGES[] = {
			{"Stepped", "character.step.stepped"},
			{"StepMicroseconds", "character.step.microseconds"},
			{"Full", "character.tier.full"},
			{"Reduced", "character.tier.reduced"},
			{"Coarse", "character.tier.coarse"},
			{"Dormant", "character.tier.dormant"},
		};
		ScriptValue record(ValueTag::Map);
		for (const auto &[field, gauge] : GAUGES) {
			const auto read = core::Metrics::GetGauge(gauge);
			record.Entries.emplace_back(std::string(field), FidelityNumber(read ? read->Value : 0.0));
		}
		call.ReturnValue(record);
	}
}

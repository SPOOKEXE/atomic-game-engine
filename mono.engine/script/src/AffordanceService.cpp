#include <engine/ecs/Store.hpp>
#include <engine/scene/AuthoredAffordance.hpp>
#include <engine/script/AffordanceService.hpp>
#include <engine/script/ServiceSurface.hpp>

#include <array>
#include <string>

namespace engine::script {
	namespace {
		// Longest affordance id a script may pass.
		constexpr size_t MAXIMUM_AFFORDANCE_ID_BYTES = 256;

		ScriptValue AffordanceText(std::string_view text) {
			ScriptValue out(ValueTag::String);
			out.Text = std::string(text);
			return out;
		}

		ScriptValue AffordanceNumber(double value) {
			ScriptValue out(ValueTag::Number);
			out.Number = value;
			return out;
		}

		ScriptValue AffordanceVector(const core::Vector3 &value) {
			ScriptValue out(ValueTag::Vector3);
			out.Vector = value;
			return out;
		}

		const char *InteractionResultName(scene::InteractionResult result) {
			switch (result) {
			case scene::InteractionResult::Interacted:
				return "interacted";
			case scene::InteractionResult::UnknownAffordance:
				return "unknown_affordance";
			case scene::InteractionResult::NoCharacter:
				return "no_character";
			case scene::InteractionResult::OutOfRange:
				return "out_of_range";
			}
			return "unknown_affordance";
		}

		core::Name AffordanceId(ScriptCall &call, size_t index) {
			const std::string text = call.AsBoundedString(index, MAXIMUM_AFFORDANCE_ID_BYTES);
			if (text.empty()) call.Raise("affordance id must not be empty");
			return core::Name(text);
		}

		// `FindAffordance(id): Instance?`
		void FindAffordanceService(ScriptCall &call) {
			const ecs::Entity part = scene::FindAffordance(call.World(), AffordanceId(call, 0));
			if (part == ecs::NULL_ENTITY)
				call.ReturnNil();
			else
				call.ReturnInstance(part);
		}

		// `GetNearestInteractable(character): { id, position, distance }?`
		void NearestInteractableService(ScriptCall &call) {
			const scene::AffordancePoint point = scene::NearestInteractable(call.World(), call.AsInstance(0));
			if (point.Part == ecs::NULL_ENTITY) {
				call.ReturnNil();
				return;
			}
			ScriptValue result(ValueTag::Map);
			result.Entries = {
				{"id", AffordanceText(point.Id.Text())},
				{"position", AffordanceVector(point.Position)},
				{"distance", AffordanceNumber(point.DistanceStuds)},
			};
			call.ReturnValue(result);
		}

		// `Interact(character, id): string`, the `InteractionResult` in snake case.
		void InteractService(ScriptCall &call) {
			const ecs::Entity character = call.AsInstance(0);
			const core::Name id = AffordanceId(call, 1);
			call.ReturnString(InteractionResultName(scene::Interact(call.World(), character, id)));
		}

		// `GetClimbing(character): string?`, the id of the Climbable it is on.
		void ClimbingService(ScriptCall &call) {
			const ecs::Store &store = call.World();
			const ecs::Entity body = scene::CharacterBody(store, call.AsInstance(0));
			const auto *climbing =
				body == ecs::NULL_ENTITY ? nullptr : store.Get<scene::ClimbingAffordance>(body);
			if (climbing == nullptr)
				call.ReturnNil();
			else
				call.ReturnString(climbing->Id.Text());
		}

		constexpr std::array<ServiceMethod, 4> AFFORDANCE_METHODS{{
			{"FindAffordance", FindAffordanceService},
			{"GetNearestInteractable", NearestInteractableService},
			{"Interact", InteractService},
			{"GetClimbing", ClimbingService},
		}};
	}

	uint64_t FirstAffordanceInteraction(const ecs::Store &store) {
		const auto *log = store.Resource<scene::AffordanceInteractionLog>();
		return log == nullptr ? 1 : log->NextSequence;
	}

	std::vector<scene::AffordanceInteraction>
	TakeAffordanceInteractions(const ecs::Store &store, uint64_t &cursor) {
		std::vector<scene::AffordanceInteraction> out;
		const auto *log = store.Resource<scene::AffordanceInteractionLog>();
		if (log == nullptr) return out;
		for (const scene::AffordanceInteraction &interaction : log->Records) {
			if (interaction.Sequence < cursor || !store.Alive(interaction.Part)) continue;
			out.push_back(interaction);
		}
		cursor = log->NextSequence;
		return out;
	}

	ScriptValue AffordanceInteractionPayload(const scene::AffordanceInteraction &interaction) {
		ScriptValue result(ValueTag::Map);
		result.Entries = {{"Id", AffordanceText(interaction.Id.Text())}};
		return result;
	}

	const ServiceSurface &AffordanceServiceSurface() {
		static const ServiceSurface SURFACE = [] {
			ServiceSurface surface;
			surface.Name = "AffordanceService";
			surface.Methods = AFFORDANCE_METHODS;
			return surface;
		}();
		return SURFACE;
	}
}

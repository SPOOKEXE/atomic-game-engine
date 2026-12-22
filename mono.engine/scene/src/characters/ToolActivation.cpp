#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/ToolActivation.hpp>
#include <engine/scene/characters/Tools.hpp>

#include <algorithm>
#include <utility>

namespace engine::scene {

	namespace {
		ToolActivationState &ReachToolActivations(ecs::Store &store) {
			if (!store.HasResource<ToolActivationState>()) store.SetResource(ToolActivationState{});
			return *store.ResourceMutable<ToolActivationState>();
		}

		void LogToolActivation(ToolActivationState &state, ecs::Entity tool, bool active) {
			state.Log.push_back({state.NextSequence++, tool, active});
			while (state.Log.size() > ToolActivationState::LOG_CAPACITY)
				state.Log.pop_front();
		}

		// A press that would overflow the outbox is dropped; a release never is,
		// because it answers a press that was already counted.
		bool QueueToolActivation(ToolActivationState &state, ecs::Entity tool, bool active) {
			if (active && state.Outbox.size() >= ToolActivationState::OUTBOX_CAPACITY) return false;
			if (!active && state.Outbox.size() >= ToolActivationState::OUTBOX_CAPACITY * 2) return false;
			state.Outbox.push_back({tool, active});
			return true;
		}

		ToolActivationState::Client &
		ClientOf(const ecs::Store &store, ToolActivationState &state, ecs::Entity player) {
			const auto found = state.Clients.find(player.Id);
			if (found != state.Clients.end()) return found->second;

			// Swept on an arrival, so the table stays as long as the player list.
			std::erase_if(state.Clients, [&](const auto &entry) {
				return !store.Alive(entry.second.Player);
			});
			ToolActivationState::Client client;
			client.Player = player;
			client.CountedAt = store.Time().Elapsed;
			return state.Clients.emplace(player.Id, client).first->second;
		}

		bool SpendAllowance(ToolActivationState::Client &client, double now) {
			const double earned = std::max(0.0, now - client.CountedAt) * TOOL_ACTIVATIONS_PER_SECOND;
			client.Allowance = std::min(TOOL_ACTIVATION_BURST, client.Allowance + earned);
			client.CountedAt = now;
			if (client.Allowance < 1.0) return false;
			client.Allowance -= 1.0;
			return true;
		}
	}

	ecs::Entity LocalHeldTool(const ecs::Store &store) {
		const auto *local = store.Resource<LocalPlayer>();
		if (local == nullptr || !store.Alive(local->Instance)) return ecs::NULL_ENTITY;
		const ecs::Entity character = CharacterOf(store, local->Instance);
		return character == ecs::NULL_ENTITY ? ecs::NULL_ENTITY : EquippedTool(store, character);
	}

	ecs::Entity ClickedTool(const ecs::Store &store) {
		const ecs::Entity tool = LocalHeldTool(store);
		const Tool *held = store.Get<Tool>(tool);
		return held == nullptr || held->ManualActivationOnly ? ecs::NULL_ENTITY : tool;
	}

	bool CanUseTool(const ecs::Store &store, ecs::Entity tool) {
		const Tool *held = store.Alive(tool) ? store.Get<Tool>(tool) : nullptr;
		if (held == nullptr || !held->Enabled) return false;
		const Character *character = store.Get<Character>(store.ParentOf(tool));
		if (character == nullptr) return false;
		const Humanoid *humanoid = store.Get<Humanoid>(character->Humanoid);
		return humanoid == nullptr || !IsDead(*humanoid);
	}

	bool ActivateTool(ecs::Store &store, ecs::Entity tool) {
		if (!CanUseTool(store, tool)) return false;
		if (store.AdoptOnly()) {
			if (tool != LocalHeldTool(store)) return false;
			if (!QueueToolActivation(ReachToolActivations(store), tool, true)) return false;
		}
		LogToolActivation(ReachToolActivations(store), tool, true);
		return true;
	}

	bool DeactivateTool(ecs::Store &store, ecs::Entity tool) {
		if (store.AdoptOnly()) {
			if (tool == ecs::NULL_ENTITY || tool != LocalHeldTool(store)) return false;
			if (!QueueToolActivation(ReachToolActivations(store), tool, false)) return false;
		}
		if (!CanUseTool(store, tool)) return false;
		LogToolActivation(ReachToolActivations(store), tool, false);
		return true;
	}

	void PressTool(ecs::Store &store) {
		// A press whose release never came, because the viewport that saw it closed.
		ReleaseTool(store);
		const ecs::Entity tool = ClickedTool(store);
		if (tool == ecs::NULL_ENTITY || !ActivateTool(store, tool)) return;
		ReachToolActivations(store).Pressed = tool;
	}

	void ReleaseTool(ecs::Store &store) {
		const auto *state = store.Resource<ToolActivationState>();
		if (state == nullptr || state->Pressed == ecs::NULL_ENTITY) return;
		const ecs::Entity tool =
			std::exchange(store.ResourceMutable<ToolActivationState>()->Pressed, ecs::NULL_ENTITY);
		(void)DeactivateTool(store, tool);
	}

	bool AcceptToolActivation(ecs::Store &store, ecs::Entity player, const ToolActivationRequest &request) {
		if (store.AdoptOnly() || player == ecs::NULL_ENTITY || !store.Alive(player) ||
			!store.IsA(player, PlayerClass()))
			return false;

		const ecs::Entity character = CharacterOf(store, player);
		const bool holds = request.Tool != ecs::NULL_ENTITY && character != ecs::NULL_ENTITY &&
						   EquippedTool(store, character) == request.Tool;
		ToolActivationState &state = ReachToolActivations(store);
		ToolActivationState::Client &client = ClientOf(store, state, player);

		if (!request.Active) {
			if (client.Active == ecs::NULL_ENTITY || client.Active != request.Tool) return false;
			client.Active = ecs::NULL_ENTITY;
			return holds && DeactivateTool(store, request.Tool);
		}

		if (!holds || !CanUseTool(store, request.Tool)) return false;
		if (!SpendAllowance(client, store.Time().Elapsed)) return false;
		client.Active = request.Tool;
		return ActivateTool(store, request.Tool);
	}

	std::vector<ToolActivationRequest> TakeToolActivationOutbox(ecs::Store &store) {
		const auto *state = store.Resource<ToolActivationState>();
		if (state == nullptr || state->Outbox.empty()) return {};
		return std::exchange(store.ResourceMutable<ToolActivationState>()->Outbox, {});
	}

	uint64_t FirstToolActivation(const ecs::Store &store) {
		const auto *state = store.Resource<ToolActivationState>();
		return state == nullptr ? 1 : state->NextSequence;
	}

	std::vector<ToolActivation> TakeToolActivations(const ecs::Store &store, uint64_t &cursor) {
		std::vector<ToolActivation> out;
		const auto *state = store.Resource<ToolActivationState>();
		if (state == nullptr) return out;
		// Newest first until the cursor, so a settled log costs one compare.
		for (auto entry = state->Log.rbegin(); entry != state->Log.rend() && entry->Sequence >= cursor;
			 ++entry) {
			if (store.Alive(entry->Tool)) out.push_back(*entry);
		}
		std::ranges::reverse(out);
		cursor = state->NextSequence;
		return out;
	}

	void RegisterToolActivationComponents() {
		ecs::Components::Register<ToolActivationState>("scene.ToolActivationState", nullptr, nullptr);
	}
}

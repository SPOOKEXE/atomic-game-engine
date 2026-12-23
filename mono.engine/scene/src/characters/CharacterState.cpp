#include <engine/ecs/Store.hpp>
#include <engine/scene/characters/CharacterHold.hpp>
#include <engine/scene/characters/CharacterState.hpp>
#include <engine/scene/characters/Controls.hpp>

#include <algorithm>
#include <cmath>

namespace engine::scene {

	namespace {
		// The humanoid's row, added on first use. Null for anything that is not
		// a humanoid.
		CharacterState *StateRow(ecs::Store &store, ecs::Entity humanoid) {
			if (!store.Has<Humanoid>(humanoid)) return nullptr;
			if (!store.Has<CharacterState>(humanoid)) store.Set(humanoid, CharacterState{});
			return store.GetMutable<CharacterState>(humanoid);
		}
	}

	core::Name CharacterStateOf(const ecs::Store &store, ecs::Entity humanoid) {
		const CharacterState *row = store.Get<CharacterState>(humanoid);
		return row != nullptr ? row->Name : core::Name(INITIAL_CHARACTER_STATE);
	}

	bool RequestCharacterState(ecs::Store &store, ecs::Entity humanoid, core::Name state) {
		if (!state.IsValid()) return false;
		CharacterState *row = StateRow(store, humanoid);
		// `PlatformStand` is this state's switch, so a request turns it: on for
		// the state itself, off for any other it could enter.
		if (row != nullptr && CharacterStateEnabled(store, humanoid, state)) {
			if (state == core::Name(PLATFORM_STATE)) return SetPlatformStand(store, humanoid, true);
			if (store.Get<Humanoid>(humanoid)->PlatformStand) {
				(void)SetPlatformStand(store, humanoid, false);
				row = StateRow(store, humanoid);
			}
		}
		if (row == nullptr || row->RequestCount >= MAXIMUM_STATE_REQUESTS) return false;
		const auto end = row->Requests + row->RequestCount;
		if (std::find(row->Requests, end, state) != end) return false;
		CharacterState next = *row;
		next.Requests[next.RequestCount++] = state;
		store.Set(humanoid, next);
		return true;
	}

	bool SetCharacterStateEnabled(ecs::Store &store, ecs::Entity humanoid, core::Name state, bool enabled) {
		if (!state.IsValid()) return false;
		CharacterState *row = StateRow(store, humanoid);
		if (row == nullptr) return false;
		CharacterState next = *row;
		core::Name *end = next.Disabled + next.DisabledCount;
		core::Name *found = std::find(next.Disabled, end, state);
		if (enabled) {
			if (found == end) return true;
			std::move(found + 1, end, found);
			next.Disabled[--next.DisabledCount] = core::Name{};
		} else {
			if (found != end) return true;
			if (next.DisabledCount >= MAXIMUM_DISABLED_STATES) return false;
			next.Disabled[next.DisabledCount++] = state;
		}
		store.Set(humanoid, next);
		return true;
	}

	bool CharacterStateEnabled(const ecs::Store &store, ecs::Entity humanoid, core::Name state) {
		const CharacterState *row = store.Get<CharacterState>(humanoid);
		if (row == nullptr) return true;
		const auto end = row->Disabled + row->DisabledCount;
		return std::find(row->Disabled, end, state) == end;
	}

	void NoteCharacterState(ecs::Store &store, ecs::Entity humanoid, core::Name from, float speed) {
		const core::Name to = CharacterStateOf(store, humanoid);
		if (to == from) return;
		if (!store.HasResource<CharacterStateEvents>()) store.SetResource(CharacterStateEvents{});
		CharacterStateEvents &events = *store.ResourceMutable<CharacterStateEvents>();
		if (events.NextSequence - events.StepSequence < CharacterStateEvents::MAXIMUM_PER_TICK)
			events.Log.push_back({events.NextSequence++, humanoid, from, to, speed});
		else
			events.Dropped++;
	}

	void CommitCharacterState(
		ecs::Store &store,
		ecs::Entity humanoid,
		core::Name next,
		float seconds,
		size_t consumedRequests,
		float speed
	) {
		CharacterState *row = StateRow(store, humanoid);
		if (row == nullptr) return;
		CharacterState committed = *row;
		const size_t consumed = std::min<size_t>(consumedRequests, committed.RequestCount);
		if (consumed > 0) {
			std::move(
				committed.Requests + consumed, committed.Requests + committed.RequestCount, committed.Requests
			);
			committed.RequestCount = static_cast<uint8_t>(committed.RequestCount - consumed);
			std::fill(
				committed.Requests + committed.RequestCount,
				committed.Requests + MAXIMUM_STATE_REQUESTS,
				core::Name{}
			);
		}
		const float elapsed = std::isfinite(seconds) && seconds > 0.0f ? seconds : 0.0f;
		const bool changed = next.IsValid() && next != committed.Name;
		if (changed) {
			committed.Previous = committed.Name;
			committed.Name = next;
			committed.Elapsed = 0.0f;
			committed.Revision++;
		} else {
			committed.Elapsed += elapsed;
		}
		// Through `Set` every tick, because `Elapsed` moves every tick and a
		// predicting client replays the policy from the replicated row.
		store.Set(humanoid, committed);
		if (changed) NoteCharacterState(store, humanoid, committed.Previous, speed);
	}

	void BeginCharacterStateTick(ecs::Store &store) {
		CharacterStateEvents *events = store.ResourceMutable<CharacterStateEvents>();
		if (events == nullptr) return;
		std::erase_if(events->Log, [&](const CharacterStateEvent &event) {
			return event.Sequence < events->StepSequence;
		});
		events->StepSequence = events->NextSequence;
	}

	std::vector<CharacterStateEvent>
	TakeCharacterStateEvents(ecs::Store &store, CharacterStateCursor &cursor) {
		std::vector<CharacterStateEvent> out;
		if (store.AdoptOnly()) {
			store.Each<const Humanoid>([&](ecs::Entity entity, const Humanoid &humanoid) {
				const core::Name state = CharacterStateOf(store, entity);
				const auto [seen, first] = cursor.Seen.try_emplace(entity, state);
				if (first || seen->second == state) return;
				out.push_back({0, entity, seen->second, state, humanoid.WalkSpeed});
				seen->second = state;
			});
			std::erase_if(cursor.Seen, [&](const auto &entry) { return !store.Alive(entry.first); });
			return out;
		}
		const CharacterStateEvents *events = store.Resource<CharacterStateEvents>();
		if (events == nullptr) return out;
		for (const CharacterStateEvent &event : events->Log)
			if (event.Sequence >= cursor.Sequence) out.push_back(event);
		cursor.Sequence = events->NextSequence;
		return out;
	}
}

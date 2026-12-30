#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Adornments.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Highlights.hpp>

#include <algorithm>
#include <tuple>

namespace engine::gui {

	namespace {
		using ecs::Entity;
		using ecs::Store;

		bool SourceBefore(const HighlightSource &left, const HighlightSource &right) {
			return std::tuple(left.World.Id(), left.Source) < std::tuple(right.World.Id(), right.Source);
		}

		bool SameSource(const HighlightSource &left, const HighlightSource &right) {
			return left.World == right.World && left.Source == right.Source;
		}

		// Sorts by instance and keeps one entry per instance: the one with the
		// highest style index, which is the highlight drawn last.
		void SortSources(std::vector<HighlightSource> &sources) {
			std::stable_sort(sources.begin(), sources.end(), [](const auto &left, const auto &right) {
				if (SameSource(left, right)) return left.Highlight > right.Highlight;
				return SourceBefore(left, right);
			});
			sources.erase(std::unique(sources.begin(), sources.end(), SameSource), sources.end());
		}
	}

	Entity HighlightAdornee(const Store &store, Entity highlight) {
		const Highlight *state = store.Get<Highlight>(highlight);
		if (state == nullptr) {
			return ecs::NULL_ENTITY;
		}
		if (state->Adornee != ecs::NULL_ENTITY) {
			return store.Alive(state->Adornee) ? state->Adornee : ecs::NULL_ENTITY;
		}
		return store.ParentOf(highlight);
	}

	bool HighlightDrawn(const Store &store, Entity highlight) {
		const Highlight *state = store.Get<Highlight>(highlight);
		if (state == nullptr || !state->Enabled) {
			return false;
		}
		if (HighlightAdornee(store, highlight) == ecs::NULL_ENTITY) {
			return false;
		}
		return InsideAdornmentContainer(store, highlight);
	}

	void CollectHighlights(Store &store, core::Name world, HighlightFrame &frame) {
		ENGINE_PROFILE_CAT("collect highlights", core::ProfileCategory::Interface);
		frame.Clear();

		// Collected and sorted before the tree is walked, so the order does
		// not depend on how archetypes happen to hold the rows.
		std::vector<Entity> drawn;
		store.Each<const Highlight>([&](Entity entity, const Highlight &) {
			if (HighlightDrawn(store, entity)) drawn.push_back(entity);
		});
		if (drawn.empty()) return;
		ENGINE_DELTA("gui.highlights.collect");
		std::sort(drawn.begin(), drawn.end(), [](Entity left, Entity right) { return left.Id < right.Id; });
		if (drawn.size() > MAX_HIGHLIGHTS) drawn.resize(MAX_HIGHLIGHTS);

		for (const Entity entity : drawn) {
			const Highlight &state = *store.Get<Highlight>(entity);
			const auto index = static_cast<uint32_t>(frame.Styles.size());
			HighlightStyle style;
			style.FillColor = state.FillColor;
			style.FillOpacity = std::clamp(1.0f - state.FillTransparency, 0.0f, 1.0f);
			style.OutlineColor = state.OutlineColor;
			style.OutlineOpacity = std::clamp(1.0f - state.OutlineTransparency, 0.0f, 1.0f);
			style.DepthMode = state.DepthMode;
			frame.Styles.push_back(style);

			const Entity adornee = HighlightAdornee(store, entity);
			frame.Sources.push_back(HighlightSource{world, adornee.Id, index});
			store.EachDescendant(adornee, [&](Entity descendant) {
				frame.Sources.push_back(HighlightSource{world, descendant.Id, index});
			});
		}
		SortSources(frame.Sources);
	}

	void AppendHighlights(HighlightFrame &frame, const HighlightFrame &other) {
		const auto offset = static_cast<uint32_t>(frame.Styles.size());
		const size_t room = MAX_HIGHLIGHTS - std::min(frame.Styles.size(), MAX_HIGHLIGHTS);
		const size_t taken = std::min(room, other.Styles.size());
		if (taken == 0) return;
		frame.Styles.insert(frame.Styles.end(), other.Styles.begin(), other.Styles.begin() + taken);
		for (HighlightSource source : other.Sources) {
			if (source.Highlight >= taken) continue;
			source.Highlight += offset;
			frame.Sources.push_back(source);
		}
		SortSources(frame.Sources);
	}
}

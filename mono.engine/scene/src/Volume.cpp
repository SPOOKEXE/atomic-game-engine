#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Volume.hpp>
#include <engine/scene/WorldMembership.hpp>

#include <algorithm>
#include <cmath>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace engine::scene {
	namespace {
		// A field-sourced volume's density is scaled by its latest sample.
		float FieldFactor(const ecs::Store &store, ecs::Entity entity) {
			const VolumeFieldSample *sample = store.Get<VolumeFieldSample>(entity);
			return sample != nullptr ? std::max(sample->Factor, 0.0f) : 1.0f;
		}

		// Nothing when the volume takes the shape of a vortex that is not there.
		std::optional<VolumeState> Resolved(
			const ecs::Store &store, ecs::Entity entity, const Volume &volume, const Transform &transform
		) {
			VolumeState state{
				.Frame = transform.Frame,
				.Colour = volume.Colour,
				.HalfExtent = volume.HalfExtent,
				.Density = std::max(volume.Density, 0.0f) * FieldFactor(store, entity),
				.Extinction = std::max(volume.Extinction, 0.0f),
				.Falloff = std::clamp(volume.Falloff, 0.0f, 1.0f),
				.NoiseScale = std::max(volume.NoiseScale, 0.001f),
				.NoiseStrength = std::clamp(volume.NoiseStrength, 0.0f, 1.0f),
				.Steps = std::clamp(volume.Steps, 1u, 64u),
				.ShadowSteps = std::clamp(volume.ShadowSteps, 1u, 32u),
				.Seed = volume.Seed,
				.Shape = volume.Shape,
				.Scattering = std::clamp(volume.Scattering, 0.0f, 1.0f),
				.Vortex = std::nullopt,
				.Enabled = true,
			};
			const VolumeSource *link = store.Get<VolumeSource>(entity);
			if (link == nullptr || !store.Alive(link->Source) || !store.Has<WeatherVortex>(link->Source))
				return state;
			state.Vortex = VortexFieldOf(store, link->Source);
			if (!state.Vortex) return std::nullopt;
			state.VortexDebris = link->Channel == VolumeChannel::Debris;
			state.Frame.Position = state.Frame.Position + state.Vortex->CentreMetres;
			state.Density *= std::max(link->Scale, 0.0f);
			return state;
		}

		bool Valid(const Volume &volume) {
			return volume.Enabled && volume.HalfExtent.X > 0.0f && volume.HalfExtent.Y > 0.0f &&
				   volume.HalfExtent.Z > 0.0f;
		}

		// The lead over the first refused volume, as a share of its presence, at which one is
		// drawn at full density.
		constexpr float FADING_LEAD = 0.3f;

		// How much of a picture a volume can fill: the share of all directions it covers from the
		// eye, times how much a ray through it is changed. All of it for an eye inside. An
		// estimate for ranking, smooth in the eye's place and in its direction.
		float Presence(const VolumeState &state, const VolumeSight &sight) {
			const core::Vector3 &half = state.HalfExtent;
			const float faces = half.X * half.Y + half.Y * half.Z + half.Z * half.X;
			const core::Vector3 eye = state.Frame.PointToObjectSpace(sight.Eye);
			const core::Vector3 away{
				std::max(std::abs(eye.X) - half.X, 0.0f),
				std::max(std::abs(eye.Y) - half.Y, 0.0f),
				std::max(std::abs(eye.Z) - half.Z, 0.0f),
			};
			const float covered = faces / (faces + 3.0f * away.MagnitudeSquared());
			// The mean way through a box is four times its volume over its surface.
			const float through = 4.0f * half.X * half.Y * half.Z / faces;
			const float strength =
				std::max({state.Extinction, state.Colour.R, state.Colour.G, state.Colour.B});
			const float presence = covered * (1.0f - std::exp(-state.Density * strength * through));
			if (sight.SideCount == 0 || away.MagnitudeSquared() == 0.0f) return presence;

			const core::Vector3 right = state.Frame.RightVector();
			const core::Vector3 up = state.Frame.UpVector();
			const core::Vector3 back = state.Frame.ZVector();
			float outside = 0.0f;
			for (const VolumeSight::Side &side : std::span(sight.Sides).first(sight.SideCount)) {
				const float reach = std::abs(side.Normal.Dot(right)) * half.X +
									std::abs(side.Normal.Dot(up)) * half.Y +
									std::abs(side.Normal.Dot(back)) * half.Z;
				outside = std::max(outside, -(side.Normal.Dot(state.Frame.Position) + side.Distance) - reach);
			}
			if (outside == 0.0f) return presence;
			// Over its distance this is the sine of the angle the eye has to turn to see it. All
			// that angle is used, or one half turn of the eye would change the places in a jump.
			const float turned = outside / (state.Frame.Position - sight.Eye).Magnitude();
			const float share = std::max(1.0f - turned, 0.0f);
			return presence * share * share;
		}
	}

	size_t ResolveVolumes(const ecs::Store &store, std::span<VolumeState> out) {
		size_t count = 0;
		auto &mutableStore = const_cast<ecs::Store &>(store);
		mutableStore.Query<const Volume, const Transform>().Without<OutsideWorld>().Each(
			[&](ecs::Entity entity, const Volume &volume, const Transform &transform) {
				if (count == out.size() || !Valid(volume)) {
					return;
				}
				if (auto state = Resolved(store, entity, volume, transform)) out[count++] = std::move(*state);
			}
		);
		return count;
	}

	size_t ResolveVolumes(const ecs::Store &store, const VolumeSight &sight, std::span<VolumeState> out) {
		if (out.empty()) return 0;
		struct Candidate {
			VolumeState State;
			ecs::Entity Source;
			float Presence = 0.0f;
		};
		// The one that just does not fit is kept too: it says when the others must fade.
		const size_t kept = out.size() + 1;
		static thread_local std::vector<Candidate> selected;
		selected.clear();
		selected.reserve(kept + 1);
		auto &mutableStore = const_cast<ecs::Store &>(store);
		mutableStore.Query<const Volume, const Transform>().Without<OutsideWorld>().Each(
			[&](ecs::Entity entity, const Volume &volume, const Transform &transform) {
				if (!Valid(volume)) return;
				auto state = Resolved(store, entity, volume, transform);
				if (!state) return;
				const float presence = Presence(*state, sight);
				// Also false for a volume with a place or a size that is no number.
				if (!(presence > 0.0f)) return;
				const auto position =
					std::find_if(selected.begin(), selected.end(), [&](const Candidate &current) {
						if (presence != current.Presence) return presence > current.Presence;
						return entity.Id < current.Source.Id;
					});
				if (position == selected.end() && selected.size() == kept) return;
				selected.insert(position, Candidate{std::move(*state), entity, presence});
				if (selected.size() > kept) selected.pop_back();
			}
		);
		if (selected.size() == kept) {
			const float refused = selected.back().Presence;
			selected.pop_back();
			// Never wider than the lead of the middle one, so that many alike do not all fade.
			const float band =
				std::min(refused * FADING_LEAD, selected[selected.size() / 2].Presence - refused);
			if (band > 0.0f)
				for (Candidate &candidate : selected)
					candidate.State.Density *= std::clamp((candidate.Presence - refused) / band, 0.0f, 1.0f);
		}
		// Two that change places in the ranking leave the picture and its signature alone.
		std::sort(selected.begin(), selected.end(), [](const Candidate &left, const Candidate &right) {
			return left.Source.Id < right.Source.Id;
		});
		for (size_t index = 0; index < selected.size(); index++)
			out[index] = std::move(selected[index].State);
		return selected.size();
	}
}

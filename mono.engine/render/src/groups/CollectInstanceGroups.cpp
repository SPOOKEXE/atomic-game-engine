// Reads a world's `InstanceGroup`s for a frame. See `InstanceGroupView.hpp`.

#include "presentation/PresentationSource.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/groups/InstanceGroupView.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <span>

namespace engine::render {
	void InstanceGroupView::Finish(std::span<const float> weights) {
		std::vector<scene::InstanceChoice> choices;
		choices.reserve(Meshes.size());
		for (const InstanceMeshView &mesh : Meshes)
			choices.push_back(mesh.Choice);
		scene::ShareInstanceMeshes(weights, choices);
		uint64_t points = 1;
		LargestScale = 0.0f;
		for (size_t at = 0; at < Blocks.size(); ++at) {
			const scene::InstanceBlock &block = Blocks[at];
			const core::AABB box(block.Minimum, block.Maximum);
			if (at == 0) Bounds = box;
			Bounds.Minimum = {
				std::min(Bounds.Minimum.X, box.Minimum.X),
				std::min(Bounds.Minimum.Y, box.Minimum.Y),
				std::min(Bounds.Minimum.Z, box.Minimum.Z)
			};
			Bounds.Maximum = {
				std::max(Bounds.Maximum.X, box.Maximum.X),
				std::max(Bounds.Maximum.Y, box.Maximum.Y),
				std::max(Bounds.Maximum.Z, box.Maximum.Z)
			};
			LargestScale = std::max(LargestScale, block.LargestScale);
			points = scene::MixSignature(points, block.Key);
		}
		PointsKey = scene::NonzeroSignature(points);
		if (NamedOf != PointsKey) {
			NamedOf = PointsKey;
			Named = 0;
			NamedScale = {};
			for (const scene::InstanceBlock &block : Blocks)
				if (block.Points != nullptr)
					for (const scene::InstancePoint &point : *block.Points)
						if (point.Mesh != scene::HIDDEN_INSTANCE_POINT) {
							const uint32_t name = std::min(point.Mesh, 63u);
							Named |= uint64_t(1) << name;
							// A scale of nought is one.
							const core::Vector3 size = point.Scale.Abs();
							const float most = std::max({size.X, size.Y, size.Z});
							NamedScale[name] = std::max(NamedScale[name], most == 0.0f ? 1.0f : most);
						}
		}
		uint64_t whole = scene::MixSignature(PointsKey, Seed);
		whole = scene::MixSignature(whole, std::bit_cast<uint32_t>(CullDistance));
		for (size_t index = 0; index < Meshes.size(); ++index) {
			InstanceMeshView &mesh = Meshes[index];
			mesh.Choice = choices[index];
			whole = scene::MixSignature(whole, scene::SignatureOf(std::span(&mesh.Look, 1)));
			whole = scene::MixSignature(whole, mesh.Choice.Index);
			for (const float value : {mesh.Choice.Ends, mesh.MinimumScale, mesh.MaximumScale, mesh.Shade})
				whole = scene::MixSignature(whole, std::bit_cast<uint32_t>(value));
		}
		Revision = scene::NonzeroSignature(whole);
	}

	void CollectInstanceGroups(ecs::Store &store, std::vector<InstanceGroupView> &groups) {
		ENGINE_PROFILE_CAT("collect instance groups", core::ProfileCategory::Render);
		store.Observe<scene::InstanceGroup>();
		// Two stores count their writes alike.
		const uint64_t copied = scene::NonzeroSignature(
			scene::MixSignature(store.Identity(), store.ComponentChangeVersion<scene::InstanceGroup>())
		);
		size_t count = 0, changed = 0;
		std::vector<float> weights;
		store.Query<const scene::InstanceGroup, const scene::Transform>().Without<scene::OutsideWorld>().Each(
			[&](ecs::Entity instance, const scene::InstanceGroup &group, const scene::Transform &transform) {
				if (!group.Enabled || group.Blocks.empty()) return;
				if (count >= MAXIMUM_INSTANCE_GROUPS) {
					static std::atomic<bool> warned{false};
					if (!warned.exchange(true))
						ENGINE_WARN(
							"instance groups: a world has more than {}; the rest are not drawn",
							MAXIMUM_INSTANCE_GROUPS
						);
					return;
				}
				if (count == groups.size()) groups.emplace_back();
				InstanceGroupView &view = groups[count];
				if (view.Source != instance || view.Copied != copied) view.Blocks = group.Blocks;
				view.Source = instance;
				view.Copied = copied;
				view.Frame = transform.Frame;
				view.Seed = group.Seed;
				view.CullDistance = group.CullDistance;
				view.Meshes.clear();
				weights.clear();
				for (const scene::InstanceMesh &mesh : scene::InstanceMeshesOf(store, instance)) {
					if (!PresentationSource::IsViewportDrawable(store, mesh.Template)) continue;
					InstanceMeshView &one = view.Meshes.emplace_back();
					one.Look = PresentationSource::MakeDrawInstance(
						store, mesh.Template, {}, PresentationSource::LocalTransparencyMode::Ignore
					);
					one.Choice.Index = static_cast<uint32_t>(mesh.Index);
					one.MinimumScale = mesh.MinimumScale;
					one.MaximumScale = std::max(mesh.MaximumScale, mesh.MinimumScale);
					one.Shade = mesh.ColourVariation;
					weights.push_back(mesh.Weight);
				}
				if (view.Meshes.empty()) return;
				const uint64_t before = view.Revision;
				view.Finish(weights);
				changed += view.Revision != before ? 1 : 0;
				++count;
			}
		);
		ENGINE_DELTA_ROWS("render.groups.looks.collect", count, changed);
		groups.resize(count);
	}

	bool InstancePointRow(const InstanceGroupView &group, size_t at, scene::DrawInstance &row) {
		const size_t block = at / scene::INSTANCE_BLOCK_POINTS, within = at % scene::INSTANCE_BLOCK_POINTS;
		if (block >= group.Blocks.size() || within >= group.Blocks[block].Count()) return false;
		const scene::InstancePoint &point = (*group.Blocks[block].Points)[within];
		std::array<scene::InstanceChoice, scene::MAX_INSTANCE_MESHES> choices;
		const size_t meshes = std::min(group.Meshes.size(), choices.size());
		for (size_t index = 0; index < meshes; ++index)
			choices[index] = group.Meshes[index].Choice;
		const auto word = uint32_t(at);
		const size_t picked =
			scene::PickInstanceMesh(point, word, group.Seed, std::span(choices).first(meshes));
		if (picked >= meshes) return false;
		const InstanceMeshView &mesh = group.Meshes[picked];
		const auto share = [&](scene::InstanceChance what) {
			return scene::InstanceShare(scene::InstanceRandom(word, group.Seed, what));
		};
		const float size =
			mesh.MinimumScale + (mesh.MaximumScale - mesh.MinimumScale) * share(scene::InstanceChance::Scale);
		const bool plain = point.Scale == core::Vector3{};
		const float shade = 1.0f - mesh.Shade * share(scene::InstanceChance::Shade);
		const auto channel = [&](float own, uint32_t shift) {
			const float tint = point.Colour == 0 ? 1.0f : float(point.Colour >> shift & 0xFFu) / 255.0f;
			return own * tint * shade;
		};
		row = mesh.Look;
		row.Frame = group.Frame * scene::InstancePointFrame(point);
		row.HalfExtent = {
			row.HalfExtent.X * (plain ? 1.0f : point.Scale.X) * size,
			row.HalfExtent.Y * (plain ? 1.0f : point.Scale.Y) * size,
			row.HalfExtent.Z * (plain ? 1.0f : point.Scale.Z) * size
		};
		row.Tint = {channel(row.Tint.R, 0), channel(row.Tint.G, 8), channel(row.Tint.B, 16)};
		row.Source = group.Source.Id;
		row.Variant = 0x9017ull << 32 | (at + 1);
		return true;
	}
}

#pragma once

// What a frame knows of a world's `InstanceGroup`s.
//
//     std::vector<InstanceGroupView> groups;
//     CollectInstanceGroups(store, groups);
//     view.Groups = groups;
//
// The points stay in the immutable blocks the component holds, so a view of a
// million of them is some handles. The renderer keeps them on the device and draws
// them with the pipelines, materials, lights and shadows of ordinary parts.
//
// @tier L12 · client

#include <engine/core/types/AABB.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/meshes/InstanceGroup.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::render {
	class Renderer;

	// The most groups one view draws.
	inline constexpr size_t MAXIMUM_INSTANCE_GROUPS = 1024;

	// One of a group's meshes.
	struct InstanceMeshView {
		// The template's own row, at no place and with no turn.
		scene::DrawInstance Look;
		scene::InstanceChoice Choice;
		// The range of a point's size, and how far its colour strays.
		//@{
		float MinimumScale = 1.0f;
		float MaximumScale = 1.0f;
		float Shade = 0.0f;
		//@}
	};

	// One group as a frame sees it.
	struct InstanceGroupView {
		ecs::Entity Source = ecs::NULL_ENTITY;
		core::CFrame Frame;
		uint32_t Seed = 0;
		float CullDistance = 0.0f;
		std::vector<scene::InstanceBlock> Blocks;
		std::vector<InstanceMeshView> Meshes;
		// The box round the points in the group's frame, not round what stands there,
		// and their largest scale.
		//@{
		core::AABB Bounds;
		float LargestScale = 0.0f;
		//@}
		// Of the points alone, and of everything but `Frame`. Never zero.
		//@{
		uint64_t PointsKey = 0;
		uint64_t Revision = 0;
		//@}
		// The world and the write the points were copied at.
		uint64_t Copied = 0;
		// Which names the points call their meshes by: a bit for each up to 62, the last one
		// for all above, and the first for points of any mesh. `Finish` finds them anew when
		// the points are others.
		//@{
		uint64_t Named = 0;
		uint64_t NamedOf = 0;
		//@}
		// The largest scale of the points of each name, found along with those.
		std::array<float, 64> NamedScale{};

		size_t Count() const {
			return Blocks.empty()
					   ? 0
					   : (Blocks.size() - 1) * scene::INSTANCE_BLOCK_POINTS + Blocks.back().Count();
		}

		// The largest scale of the points that can be this one of the meshes.
		float ScaleOf(size_t index) const {
			const uint32_t name = std::min(Meshes[index].Choice.Index, 63u);
			return std::max(NamedScale[0], NamedScale[name]);
		}

		// Whether any point can be this one of the meshes. One that none can be costs no draw.
		bool Draws(size_t index) const {
			const scene::InstanceChoice &mesh = Meshes[index].Choice;
			const float before = index == 0 ? 0.0f : Meshes[index - 1].Choice.Ends;
			const uint32_t name = mesh.Index < 63 ? mesh.Index : 63;
			return ((Named & 1) != 0 && mesh.Ends > before) || (name != 0 && (Named >> name & 1) != 0);
		}

		// Works out `Bounds`, `LargestScale`, `Named`, the ends of the meshes' shares and the
		// keys, from the rest. `weights` are the meshes' own.
		void Finish(std::span<const float> weights);
	};

	// Every group of a world that is drawn: enabled, in the world, with points and with
	// a template to draw. `groups` keeps its copies of what has not changed.
	void CollectInstanceGroups(ecs::Store &store, std::vector<InstanceGroupView> &groups);

	// The row an ordinary part would have where point `at` of `group` stands, looking as
	// the device draws it. False for a point that is not drawn.
	bool InstancePointRow(const InstanceGroupView &group, size_t at, scene::DrawInstance &row);

	// The words of the instance rows the device wrote for a group last drawn, twenty a
	// point, waiting for them. For tests. Empty when it is not there.
	std::vector<uint32_t> ReadInstanceGroupRows(Renderer &renderer, ecs::Entity group);
}

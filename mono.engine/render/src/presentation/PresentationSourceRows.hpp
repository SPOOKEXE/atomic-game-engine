#pragma once

#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>

#include <cstddef>
#include <span>

namespace engine::ecs {
	class Store;
}

namespace engine::render {

	// True when two poses are equal component by component. Rows whose pose did
	// not change between ticks skip interpolation.
	inline bool SamePresentedFrame(const core::CFrame &left, const core::CFrame &right) {
		return left.Position == right.Position && left.QuaternionX == right.QuaternionX &&
			   left.QuaternionY == right.QuaternionY && left.QuaternionZ == right.QuaternionZ &&
			   left.QuaternionW == right.QuaternionW;
	}

	// Where a source stands `alpha` of the way between its last two ticks.
	inline core::CFrame
	PresentedFrame(const core::CFrame &previous, const core::CFrame &current, float alpha) {
		return SamePresentedFrame(previous, current) ? current : previous.NLerp(current, alpha);
	}

	// Places the rows again without building their static data.
	//
	// @param moved   Whether a pose was written since the last call. Without that
	//                only the rows drawn between two ticks are looked at.
	// @param changed Set when a row stands somewhere else than before.
	// @param written Takes the rows that do.
	// @return False when the rows are not the ones the list was built from.
	bool RefreshPresentationSourceRows(
		ecs::Store &store,
		DrawList &drawList,
		float alpha,
		size_t grain,
		bool moved,
		bool &changed,
		WrittenRows &written
	);

	// Builds the rows of `sources` again and leaves every other one.
	//
	// @param sources Drawables whose look was written, in any order.
	// @param changed Set when a row was built again.
	// @param written Takes the rows that were.
	// @return False when the whole list has to be built: a row appeared or went,
	//         or there are so many that it is cheaper.
	bool PatchPresentationSourceRows(
		const ecs::Store &store,
		DrawList &drawList,
		std::span<const ecs::Entity> sources,
		float alpha,
		bool &changed,
		WrittenRows &written
	);
}

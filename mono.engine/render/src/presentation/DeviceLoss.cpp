#include "RendererAccess.hpp"
#include "RendererState.hpp"

#include <engine/render/presentation/DeviceLoss.hpp>

namespace engine::render {
	std::string_view DeviceLossOf(const Renderer &renderer) {
		const auto &State = RendererAccess::State(renderer);
		return State == nullptr ? std::string_view{} : State->DeviceLoss;
	}
}

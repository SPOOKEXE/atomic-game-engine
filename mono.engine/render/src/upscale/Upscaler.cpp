#include "RendererAccess.hpp"
#include "RendererState.hpp"

#include <engine/render/upscale/Upscaler.hpp>

#include <array>
#include <utility>

namespace engine::render {
	namespace {
		constexpr std::array METHODS{
			UpscaleMethod::None,
			UpscaleMethod::Temporal,
			UpscaleMethod::Fsr1,
			UpscaleMethod::Fsr2,
			UpscaleMethod::Dlss,
			UpscaleMethod::Xess,
			UpscaleMethod::Neural,
		};
	}

	std::span<const UpscaleMethod> UpscaleMethods() {
		return METHODS;
	}

	const char *Describe(UpscaleMethod method) {
		switch (method) {
		case UpscaleMethod::None:
			return "none";
		case UpscaleMethod::Temporal:
			return "temporal";
		case UpscaleMethod::Fsr1:
			return "fsr1";
		case UpscaleMethod::Fsr2:
			return "fsr2";
		case UpscaleMethod::Dlss:
			return "dlss";
		case UpscaleMethod::Xess:
			return "xess";
		case UpscaleMethod::Neural:
			return "neural";
		}
		return "temporal";
	}

	bool ParseUpscaleMethod(std::string_view text, UpscaleMethod &method) {
		for (const UpscaleMethod known : METHODS)
			if (text == Describe(known)) {
				method = known;
				return true;
			}
		return false;
	}

	bool IsTemporal(UpscaleMethod method) {
		return method != UpscaleMethod::None && method != UpscaleMethod::Fsr1;
	}

	// Both closed upscalers fail for the same two reasons, read from their own
	// repositories in December 2026 (NVIDIA/DLSS 310.9, intel/xess 3): the licence
	// covers binaries only, and the entry points take the Vulkan or D3D12 device
	// itself with extensions that must be on when it is made. SDL_GPU makes the
	// device and hands out neither.
	std::string WhyUpscalerUnavailable(UpscaleMethod method) {
		switch (method) {
		case UpscaleMethod::None:
		case UpscaleMethod::Temporal:
		case UpscaleMethod::Fsr1:
		case UpscaleMethod::Fsr2:
			return {};
		case UpscaleMethod::Dlss:
			return "DLSS ships as closed NVIDIA libraries that need the graphics device itself, made "
				   "with their extensions on, and SDL_GPU gives out neither the device nor a say in its "
				   "extensions; the licence also rules out handing the libraries on by themselves or under "
				   "an "
				   "open source licence";
		case UpscaleMethod::Xess:
			return "XeSS ships as closed Intel libraries for Windows that need the graphics device "
				   "itself, made with their extensions on, and SDL_GPU gives out neither the device nor a "
				   "say in its extensions";
		case UpscaleMethod::Neural:
			return "this build has no trained network";
		}
		return "unknown upscaling method";
	}

	UpscalerCapability UpscalerCapabilityOf(const Renderer &renderer, UpscaleMethod method) {
		if (std::string reason = WhyUpscalerUnavailable(method); !reason.empty())
			return {false, std::move(reason)};
		const auto &State = RendererAccess::State(renderer);
		if (State == nullptr || State->Device == nullptr) return {false, "the renderer has no device"};
		if (!State->Caps.HasCompute) return {false, "the device has no compute"};
		return {true, {}};
	}
}

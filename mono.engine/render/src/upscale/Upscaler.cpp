#include "Dlss.hpp"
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

	std::string WhyUpscalerUnavailable(UpscaleMethod method) {
		switch (method) {
		case UpscaleMethod::None:
		case UpscaleMethod::Temporal:
		case UpscaleMethod::Fsr1:
		case UpscaleMethod::Fsr2:
		case UpscaleMethod::Neural:
			return {};
		case UpscaleMethod::Dlss:
			// `WhyNoDlss` says the same with no device.
			return DlssBuilt() ? std::string() : WhyNoDlss(nullptr);
		case UpscaleMethod::Xess:
			// intel/xess 3, read in December 2026.
			return "XeSS ships as closed Intel libraries for Windows, which this engine does not load";
		}
		return "unknown upscaling method";
	}

	UpscalerCapability UpscalerCapabilityOf(const Renderer &renderer, UpscaleMethod method) {
		if (std::string reason = WhyUpscalerUnavailable(method); !reason.empty())
			return {false, std::move(reason)};
		const auto &State = RendererAccess::State(renderer);
		if (State == nullptr || State->Device == nullptr) return {false, "the renderer has no device"};
		if (!State->Caps.HasCompute) return {false, "the device has no compute"};
		// WebGPU promises four images written by a pass, and the network writes more.
		if (method == UpscaleMethod::Neural && State->Backend == "webgpu")
			return {false, "a pass of the network writes more images than a browser allows"};
		if (method == UpscaleMethod::Dlss)
			if (std::string reason = WhyNoDlss(State->Device); !reason.empty())
				return {false, std::move(reason)};
		return {true, {}};
	}
}

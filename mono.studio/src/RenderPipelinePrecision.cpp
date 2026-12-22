#include "RenderPipelinePrecision.hpp"

#include <engine/graph/Precision.hpp>

#include <algorithm>
#include <span>
#include <utility>

namespace studio {

	namespace {
		using namespace engine::graph;

		bool DeclaresSetting(const NodeKindSpec &pass, const std::string &setting) {
			return std::any_of(pass.Params.begin(), pass.Params.end(), [&](const ParameterSpec &parameter) {
				return parameter.Name.Text() == setting;
			});
		}

		// The words some output here has a format for. An output that refuses one
		// keeps its own format, so a word is refused when no output takes it or when
		// the device cannot draw into what one of them would become.
		std::vector<RenderPrecisionChoice>
		Choices(std::span<const PortSpec> outputs, const RenderFormatCheck &device) {
			std::vector<RenderPrecisionChoice> choices;
			for (uint8_t value = 0; value <= static_cast<uint8_t>(LAST_PRECISION); value++) {
				const Precision precision = static_cast<Precision>(value);
				RenderPrecisionChoice choice{.Word = Describe(precision), .Refusal = {}};
				std::string refused;
				bool offered = false;
				bool fits = false;
				for (const PortSpec &output : outputs) {
					// One legal word is the format the port already has.
					if (NumericClassOf(precision) != NumericClassOf(output.Format) ||
						LegalPrecisions(output).size() < 2)
						continue;
					offered = true;
					ResourceFormat format{};
					std::string reason;
					if (!CheckPrecision(output, precision, format, reason)) {
						if (refused.empty()) refused = std::move(reason);
						continue;
					}
					if (!std::exchange(fits, true)) choice.Format = format;
					if (choice.Refusal.empty()) choice.Refusal = device(format);
				}
				if (!offered) continue;
				if (!fits) choice.Refusal = std::move(refused);
				choices.push_back(std::move(choice));
			}
			return choices;
		}
	}

	std::vector<RenderPrecisionChoice>
	RenderPrecisionChoices(const PortSpec &output, const RenderFormatCheck &device) {
		return Choices(std::span(&output, 1), device);
	}

	std::vector<RenderPrecisionChoice>
	RenderPrecisionChoices(const NodeKindSpec &pass, const RenderFormatCheck &device) {
		return Choices(pass.Outputs, device);
	}

	std::string RenderPrecisionSetting(const NodeKindSpec &pass, const PortSpec &output) {
		const std::string own = std::string(PRECISION_PORT_SETTING) + std::string(output.Name.Text());
		if (DeclaresSetting(pass, own)) return own;
		const std::string whole(PRECISION_SETTING);
		return LegalPrecisions(output).size() >= 2 && DeclaresSetting(pass, whole) ? whole : std::string();
	}
}

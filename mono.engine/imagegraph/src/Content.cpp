#include "Execution.hpp"

#include <engine/core/ImageLimits.hpp>
#include <engine/imagegraph/Content.hpp>
#include <engine/imagegraph/Reference.hpp>

#include <algorithm>

namespace engine::imagegraph {
	bool IsInstanceSource(std::string_view path) {
		Reference reference;
		return ParseReference(path, reference) && reference.Kind == ReferenceKind::Instance &&
			   !reference.Output.empty();
	}
	bool FitsRuntime(const Document &document, const Plan &plan, Diagnostic &diagnostic) {
		const size_t bytesPerPixel = detail::StorageBytes(document.Storage);
		std::vector<ImageExtent> extents(document.Nodes.size());
		for (const size_t index : plan.Order) {
			const auto &node = document.Nodes[index];
			const size_t from = detail::ExtentInput(node.Value);
			const ImageExtent input =
				plan.Inputs[index].size() > from ? extents[plan.Inputs[index][from]] : ImageExtent{};
			extents[index] = detail::Extent(node.Value, input, bytesPerPixel);
			if (std::max(extents[index].Width, extents[index].Height) > core::MAXIMUM_GAME_IMAGE_SIDE) {
				diagnostic = {node.Id, "a graph a game runs may be at most 4096 pixels a side"};
				return false;
			}
		}
		for (const size_t target : plan.Outputs) {
			const auto order = detail::LiveOrder(plan, {&target, 1}, extents);
			if (detail::LiveBytes(plan, order, extents) > Limits::MaximumRuntimeLiveBytes) {
				diagnostic = {document.Nodes[target].Id, "live image budget of a running game exceeded"};
				return false;
			}
		}
		return true;
	}
	bool RuntimeSources(
		const Document &document,
		std::vector<std::string> &out,
		Diagnostic &diagnostic,
		std::span<const std::string_view> outputs
	) {
		Plan plan;
		if (!Compile(document, plan, diagnostic)) return false;
		return RuntimeSources(document, plan, out, diagnostic, outputs);
	}
	bool RuntimeSources(
		const Document &document,
		const Plan &plan,
		std::vector<std::string> &out,
		Diagnostic &diagnostic,
		std::span<const std::string_view> outputs
	) {
		if (!FitsRuntime(document, plan, diagnostic)) return false;
		std::vector<bool> needed(document.Nodes.size(), outputs.empty());
		std::vector<size_t> pending;
		for (const auto name : outputs) {
			const auto output =
				std::find_if(document.Outputs.begin(), document.Outputs.end(), [&](const Output &output) {
					return output.Name == name;
				});
			if (output == document.Outputs.end()) {
				diagnostic = {{}, "demand names an unknown graph output"};
				return false;
			}
			const size_t target = plan.Outputs[static_cast<size_t>(output - document.Outputs.begin())];
			if (!needed[target]) {
				needed[target] = true;
				pending.push_back(target);
			}
		}
		while (!pending.empty()) {
			const size_t index = pending.back();
			pending.pop_back();
			for (const auto input : plan.Inputs[index])
				if (!needed[input]) {
					needed[input] = true;
					pending.push_back(input);
				}
		}
		std::vector<std::string> candidate;
		for (size_t index = 0; index < document.Nodes.size(); ++index) {
			if (!needed[index]) continue;
			const auto &node = document.Nodes[index];
			if (const auto *mesh = MeshReference(node.Value)) {
				if (!IsEditableMeshReference(*mesh)) {
					diagnostic = {node.Id, "runtime mesh attribute must name a local editable mesh"};
					return false;
				}
				continue;
			}
			const auto *source = std::get_if<Source>(&node.Value);
			if (!source) continue;
			if (!IsRuntimeTexture(source->Path) && !IsEditableImageReference(source->Path) &&
				!IsInstanceSource(source->Path)) {
				diagnostic = {
					node.Id,
					"runtime source must name an exact .atex asset, a local editable image or a graph "
					"instance output"
				};
				return false;
			}
			if (std::find(candidate.begin(), candidate.end(), source->Path) == candidate.end())
				candidate.push_back(source->Path);
		}
		out = std::move(candidate);
		return true;
	}
	bool Content::Admit(
		std::string_view asset, std::string_view root, std::string_view encoded, Diagnostic &diagnostic
	) {
		if (!IsRuntimeAsset(asset) || root.empty()) {
			diagnostic = {{}, "runtime graph requires a portable asset name and verified root"};
			return false;
		}
		diagnostic = {};
		const auto prior = Records.find(std::string(asset));
		if (prior != Records.end() && prior->second.Root == root) return false;
		if (prior == Records.end() && Records.size() >= MaximumRecords) {
			diagnostic = {{}, "admitted graph content exceeds record budget"};
			return false;
		}
		const size_t previousBytes = prior == Records.end() ? 0 : prior->second.EncodedBytes;
		if (encoded.size() > Limits::MaximumDocumentBytes ||
			encoded.size() > Limits::MaximumRetainedBytes - (RetainedBytes - previousBytes)) {
			diagnostic = {{}, "admitted graph content exceeds retention budget"};
			return false;
		}
		Document authored, resolved;
		std::vector<std::string> sources;
		if (!Read(encoded, authored, diagnostic) || !ResolveInputs(authored, {}, resolved, diagnostic) ||
			!RuntimeSources(resolved, sources, diagnostic))
			return false;
		for (const auto &node : authored.Nodes) {
			const auto *source = std::get_if<Source>(&node.Value);
			if (source && (IsEditableImageReference(source->Path) || IsInstanceSource(source->Path))) {
				diagnostic = {
					node.Id, "published graph sources cannot reference world-local images or graph instances"
				};
				return false;
			}
		}
		for (const auto &node : authored.Nodes) {
			if (MeshReference(node.Value) == nullptr) continue;
			if (std::none_of(authored.Bindings.begin(), authored.Bindings.end(), [&](const Binding &binding) {
					return binding.Node == node.Id && binding.Property == "mesh";
				})) {
				diagnostic = {node.Id, "published mesh attributes must bind their mesh to an input"};
				return false;
			}
		}
		for (const auto &source : sources) {
			if (IsEditableImageReference(source) || IsInstanceSource(source)) {
				diagnostic = {
					{}, "published graph defaults cannot reference world-local images or graph instances"
				};
				return false;
			}
		}
		for (const auto &output : authored.Outputs) {
			if (!IsReferenceToken(output.Name)) {
				diagnostic = {{}, "runtime output must use a portable reference token"};
				return false;
			}
		}
		Records.insert_or_assign(
			std::string(asset),
			ContentRecord{std::move(authored), std::string(root), ++Revision, encoded.size()}
		);
		RetainedBytes = RetainedBytes - previousBytes + encoded.size();
		return true;
	}
	bool AdmitRuntimeDocument(std::string_view encoded, Document &out, Diagnostic &diagnostic) {
		if (encoded.size() > Limits::MaximumDocumentBytes) {
			diagnostic = {{}, "runtime graph exceeds the document byte limit"};
			return false;
		}
		Document authored, resolved;
		std::vector<std::string> sources;
		if (!Read(encoded, authored, diagnostic) || !ResolveInputs(authored, {}, resolved, diagnostic) ||
			!RuntimeSources(resolved, sources, diagnostic))
			return false;
		for (const auto &output : authored.Outputs) {
			if (!IsReferenceToken(output.Name)) {
				diagnostic = {{}, "runtime output must use a portable reference token"};
				return false;
			}
		}
		out = std::move(authored);
		diagnostic = {};
		return true;
	}
	const ContentRecord *Content::Find(std::string_view asset) const {
		const auto found = Records.find(std::string(asset));
		return found == Records.end() ? nullptr : &found->second;
	}
}

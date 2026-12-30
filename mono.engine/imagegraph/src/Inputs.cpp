#include "Inputs.hpp"

#include "Execution.hpp"
#include "Properties.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/imagegraph/Reference.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace engine::imagegraph {
	namespace {
		bool InputResolutionFailure(Diagnostic &diagnostic, std::string_view node, std::string_view message) {
			diagnostic = {std::string(node.substr(0, 128)), std::string(message.substr(0, 4096))};
			return false;
		}
		bool NodeIdentityValid(std::string_view name) {
			return !name.empty() && name.size() <= 128 &&
				   std::none_of(name.begin(), name.end(), [](unsigned char ch) { return ch < 32; });
		}
		bool InputValueValid(const InputValue &value) {
			if (value.valueless_by_exception()) return false;
			if (const auto *number = std::get_if<double>(&value)) return std::isfinite(*number);
			if (const auto *text = std::get_if<std::string>(&value))
				return text->size() <= 4096 &&
					   std::none_of(text->begin(), text->end(), [](unsigned char ch) { return ch < 32; });
			return true;
		}
		// Integral, enum and text guards run inside SetProperty. Resolved ranges (opacity,
		// scale, relative source path) are checked by CompileResolved.
		bool Apply(Operation &operation, std::string_view property, const InputValue &input) {
			if (PropertyType(operation, property) != static_cast<int>(input.index())) return false;
			return SetProperty(operation, property, input);
		}
		// Entries of a list whose size counts against the document's byte limit.
		size_t ListSize(const Operation &operation) {
			if (const auto *ramp = std::get_if<Ramp>(&operation)) return ramp->Stops.size();
			if (const auto *curves = std::get_if<Curves>(&operation)) return curves->Points.size();
			return 0;
		}
		// Whether an operation in the place of another leaves the plan, the extents and the budgets as
		// they are. Sources and mesh nodes name content, which is admitted elsewhere.
		bool SameShape(const Operation &before, const Operation &after) {
			if (before.index() != after.index() || std::holds_alternative<Source>(after) ||
				MeshReference(after) != nullptr || std::holds_alternative<MeshCapsules>(after))
				return false;
			// Any input extent tells whether the operation gives its own, and which.
			const ImageExtent input{64, 32, 64 * 32};
			return detail::Extent(before, input, 1) == detail::Extent(after, input, 1) &&
				   detail::WorkPerPixel(before) == detail::WorkPerPixel(after) &&
				   ListSize(before) == ListSize(after);
		}
	}
	bool ResolveInputs(
		const Document &document,
		std::span<const InputOverride> overrides,
		Document &out,
		Diagnostic &diagnostic
	) {
		Plan plan;
		return ResolveInputs(document, overrides, out, plan, diagnostic);
	}
	bool ResolveInputs(
		const Document &document,
		std::span<const InputOverride> overrides,
		Document &out,
		Plan &plan,
		Diagnostic &diagnostic
	) {
		ENGINE_PROFILE_CAT("imagegraph input resolution", core::ProfileCategory::Images);
		ENGINE_DELTA("imagegraph.inputs.resolve");
		if (document.Nodes.size() > Limits::MaximumNodes ||
			document.Outputs.size() > Limits::MaximumOutputs ||
			document.Parameters.size() > Limits::MaximumParameters ||
			document.Bindings.size() > Limits::MaximumBindings ||
			overrides.size() > Limits::MaximumParameters)
			return InputResolutionFailure(diagnostic, {}, "graph input or document count exceeds limits");
		try {
			std::unordered_map<std::string_view, const InputValue *> values;
			size_t bytes = 0;
			for (const auto &parameter : document.Parameters) {
				if (!IsReferenceToken(parameter.Name) || !InputValueValid(parameter.Default) ||
					!values.emplace(parameter.Name, &parameter.Default).second)
					return InputResolutionFailure(
						diagnostic, {}, "input name/default is invalid or duplicated"
					);
				bytes += parameter.Name.size();
				if (const auto *text = std::get_if<std::string>(&parameter.Default)) bytes += text->size();
			}
			std::unordered_set<std::string_view> overridden;
			for (const auto &override : overrides) {
				const auto found = values.find(override.Name);
				if (found == values.end() || !overridden.insert(override.Name).second ||
					!InputValueValid(override.Value) || found->second->index() != override.Value.index())
					return InputResolutionFailure(
						diagnostic, {}, "input override is unknown, duplicated or has incompatible type/value"
					);
				found->second = &override.Value;
			}
			std::unordered_map<std::string_view, size_t> nodes;
			for (size_t index = 0; index < document.Nodes.size(); ++index) {
				const auto &node = document.Nodes[index];
				if (!NodeIdentityValid(node.Id) || !nodes.emplace(node.Id, index).second)
					return InputResolutionFailure(
						diagnostic, node.Id, "node identity is invalid or duplicated"
					);
				bytes += node.Id.size();
				for (const auto &input : node.Inputs) {
					if (!NodeIdentityValid(input))
						return InputResolutionFailure(diagnostic, node.Id, "input node identity is invalid");
					bytes += input.size();
				}
				if (node.Inputs.size() > Limits::MaximumInputs)
					return InputResolutionFailure(diagnostic, node.Id, "input count exceeds node limits");
				if (const auto *source = std::get_if<Source>(&node.Value)) {
					if (source->Path.size() > 4096)
						return InputResolutionFailure(diagnostic, node.Id, "source path exceeds limits");
					bytes += source->Path.size();
				}
				if (const auto *mesh = MeshReference(node.Value)) {
					if (mesh->size() > 4096)
						return InputResolutionFailure(diagnostic, node.Id, "mesh reference exceeds limits");
					bytes += mesh->size();
				}
				if (const auto *capsules = std::get_if<MeshCapsules>(&node.Value))
					bytes += (capsules->Capsules.size() * 9 + capsules->Kinds.size() * 3) * sizeof(double);
			}
			for (const auto &output : document.Outputs) {
				if (!NodeIdentityValid(output.Name) || !NodeIdentityValid(output.Node))
					return InputResolutionFailure(diagnostic, {}, "output identity is invalid");
				bytes += output.Name.size() + output.Node.size();
			}
			for (const auto &binding : document.Bindings) {
				if (!NodeIdentityValid(binding.Node) || !NodeIdentityValid(binding.Property) ||
					!IsReferenceToken(binding.Input))
					return InputResolutionFailure(diagnostic, binding.Node, "binding identity is invalid");
				bytes += binding.Node.size() + binding.Property.size() + binding.Input.size();
			}
			if (bytes > Limits::MaximumDocumentBytes)
				return InputResolutionFailure(diagnostic, {}, "authored data exceeds document byte limit");
			Document resolved = document;
			std::unordered_set<std::string> bound;
			for (const auto &binding : document.Bindings) {
				const auto node = nodes.find(binding.Node);
				const auto input = values.find(binding.Input);
				if (node == nodes.end() || input == values.end() ||
					!bound.insert(binding.Node + '\0' + binding.Property).second)
					return InputResolutionFailure(
						diagnostic, binding.Node, "binding names missing input/node or duplicates a control"
					);
				if (!Apply(resolved.Nodes[node->second].Value, binding.Property, *input->second))
					return InputResolutionFailure(
						diagnostic, binding.Node, "binding control type, name or value is incompatible"
					);
			}
			resolved.Parameters.clear();
			resolved.Bindings.clear();
			Plan checked;
			if (!detail::CompileResolved(resolved, checked, diagnostic)) return false;
			out = std::move(resolved);
			plan = std::move(checked);
			diagnostic = {};
			return true;
		} catch (const std::exception &error) {
			return InputResolutionFailure(diagnostic, {}, error.what());
		}
	}
	bool UpdateInputs(
		const Document &authored,
		std::span<const InputOverride> overrides,
		Document &resolved,
		std::vector<size_t> &changed
	) {
		ENGINE_PROFILE_CAT("imagegraph input update", core::ProfileCategory::Images);
		ENGINE_DELTA("imagegraph.inputs.update");
		if (resolved.Nodes.size() != authored.Nodes.size() || !resolved.Bindings.empty()) return false;
		try {
			std::unordered_map<std::string_view, const InputValue *> values;
			for (const auto &parameter : authored.Parameters)
				values.emplace(parameter.Name, &parameter.Default);
			std::unordered_set<std::string_view> overridden;
			for (const auto &override : overrides) {
				const auto found = values.find(override.Name);
				if (found == values.end() || !overridden.insert(override.Name).second ||
					!InputValueValid(override.Value) || found->second->index() != override.Value.index())
					return false;
				found->second = &override.Value;
			}
			std::unordered_map<std::string_view, size_t> nodes;
			for (size_t index = 0; index < authored.Nodes.size(); ++index)
				nodes.emplace(authored.Nodes[index].Id, index);
			// Every bound control is written again over the authored operation, as ResolveInputs does.
			std::unordered_map<size_t, Operation> edited;
			for (const auto &binding : authored.Bindings) {
				const auto node = nodes.find(binding.Node);
				const auto input = values.find(binding.Input);
				if (node == nodes.end() || input == values.end()) return false;
				const auto entry = edited.try_emplace(node->second, authored.Nodes[node->second].Value).first;
				if (!Apply(entry->second, binding.Property, *input->second)) return false;
			}
			std::vector<size_t> moved;
			for (const auto &[index, operation] : edited) {
				const Node &before = resolved.Nodes[index];
				if (Fingerprint(before.Value) == Fingerprint(operation)) continue;
				if (!SameShape(before.Value, operation) || !detail::Validate(operation).empty() ||
					!detail::InputRules({before.Id, operation, before.Inputs, before.Position}).empty())
					return false;
				moved.push_back(index);
			}
			std::sort(moved.begin(), moved.end());
			for (const size_t index : moved)
				resolved.Nodes[index].Value = std::move(edited.at(index));
			changed = std::move(moved);
			return true;
		} catch (const std::exception &) {
			return false;
		}
	}
	bool Compile(const Document &document, Plan &out, Diagnostic &diagnostic) {
		ENGINE_PROFILE_CAT("imagegraph compile", core::ProfileCategory::Images);
		ENGINE_DELTA("imagegraph.documents.compile");
		if (document.Parameters.empty() && document.Bindings.empty())
			return detail::CompileResolved(document, out, diagnostic);
		Document resolved;
		if (!ResolveInputs(document, {}, resolved, diagnostic)) return false;
		return detail::CompileResolved(resolved, out, diagnostic);
	}
}

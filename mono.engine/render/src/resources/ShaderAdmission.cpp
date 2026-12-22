#include "resources/ShaderAdmission.hpp"

#include <engine/core/Log.hpp>

#include <spirv-tools/libspirv.hpp>
#include <spirv_cross.hpp>

namespace engine::render {

	namespace {
		// The first capability number the registry gives to an extension. Each needs
		// a device feature SDL never turns on, and among them are the ones that make
		// a pointer or a descriptor out of a number.
		constexpr uint32_t FIRST_EXTENSION_CAPABILITY = 4096;

		spv::ExecutionModel ModelOf(ShaderStage stage) {
			switch (stage) {
			case ShaderStage::Vertex:
				return spv::ExecutionModelVertex;
			case ShaderStage::Fragment:
				return spv::ExecutionModelFragment;
			case ShaderStage::Compute:
				return spv::ExecutionModelGLCompute;
			}
			return spv::ExecutionModelFragment;
		}
	}

	std::optional<std::string>
	AdmitShaderModule(std::span<const uint32_t> spirv, ShaderStage stage, std::string_view entryPoint) {
		// SPIRV-Cross and the driver both assume what this establishes, so nothing
		// else looks at the words first.
		spvtools::SpirvTools validator(SPV_ENV_VULKAN_1_0);
		std::string diagnostic;
		validator.SetMessageConsumer(
			[&](spv_message_level_t, const char *, const spv_position_t &, const char *message) {
				if (diagnostic.empty()) diagnostic = std::string(message).substr(0, 512);
			}
		);
		if (!validator.IsValid() || !validator.Validate(spirv.data(), spirv.size()))
			return "shader module is not valid SPIR-V: " + diagnostic;
		try {
			const spirv_cross::Compiler module(spirv.data(), spirv.size());
			for (const spv::Capability capability : module.get_declared_capabilities())
				if (static_cast<uint32_t>(capability) >= FIRST_EXTENSION_CAPABILITY)
					return "shader module needs a device extension: " +
						   ShaderCapabilityName(static_cast<uint32_t>(capability));
			const auto entries = module.get_entry_points_and_stages();
			if (entries.size() != 1 || entries.front().name != entryPoint ||
				entries.front().execution_model != ModelOf(stage))
				return "shader module needs one " + std::string(Describe(stage)) + " entry point named '" +
					   std::string(entryPoint) + "'";
		} catch (const spirv_cross::CompilerError &error) {
			return "shader module reflection failed: " + std::string(error.what());
		}
		return std::nullopt;
	}

	std::optional<std::string>
	AdmitShaderBindings(std::span<const uint32_t> spirv, const ShaderSlots &slots) {
		try {
			const spirv_cross::Compiler module(spirv.data(), spirv.size());
			// SDL's sets: what a stage reads, then a compute stage's writes, then
			// uniforms.
			const spv::ExecutionModel model = module.get_execution_model();
			const bool compute = model == spv::ExecutionModelGLCompute;
			const uint32_t reads = model == spv::ExecutionModelFragment ? 2 : 0;
			const uint32_t uniforms = compute ? 2 : reads + 1;

			// Declared and unused is harmless, and glslang keeps such declarations.
			const auto resources = module.get_shader_resources(module.get_active_interface_variables());
			std::string refused;
			const auto inside = [&](const auto &list, uint32_t set, uint32_t first, uint32_t count) {
				for (const spirv_cross::Resource &resource : list) {
					const uint32_t heldSet = module.get_decoration(resource.id, spv::DecorationDescriptorSet);
					const uint32_t binding = module.get_decoration(resource.id, spv::DecorationBinding);
					if (heldSet == set && binding >= first && binding - first < count &&
						module.get_type(resource.type_id).array.empty())
						continue;
					refused = "'" + resource.name + "' at set " + std::to_string(heldSet) + " binding " +
							  std::to_string(binding) + " is not bound by this pipeline";
					return false;
				}
				return true;
			};
			const auto none = [&](const auto &list) { return inside(list, 0, 0, 0); };
			if (!inside(resources.sampled_images, reads, 0, slots.Samplers) ||
				!inside(resources.storage_buffers, reads, slots.Samplers, slots.ReadBuffers) ||
				!inside(resources.storage_images, 1, 0, compute ? slots.WriteTextures : 0) ||
				!inside(resources.uniform_buffers, uniforms, 0, slots.Uniforms) ||
				!none(resources.separate_images) || !none(resources.separate_samplers) ||
				!none(resources.push_constant_buffers) || !none(resources.subpass_inputs) ||
				!none(resources.atomic_counters) || !none(resources.acceleration_structures) ||
				!none(resources.shader_record_buffers) || !none(resources.gl_plain_uniforms) ||
				!none(resources.tensors))
				return refused;
		} catch (const spirv_cross::CompilerError &error) {
			return "shader reflection failed: " + std::string(error.what());
		}
		return std::nullopt;
	}

	bool
	ReachesOnlyItsSlots(std::string_view name, std::span<const uint32_t> spirv, const ShaderSlots &slots) {
		const auto refused = AdmitShaderBindings(spirv, slots);
		if (refused) ENGINE_ERROR("shader '{}': {}", name, *refused);
		return !refused;
	}
}

#include "resources/ShaderAdmission.hpp"

#include <engine/assets/ContentHash.hpp>
#include <engine/core/Profiling.hpp>

#include <mutex>
#include <set>
#include <spirv-tools/libspirv.hpp>
#include <spirv_cross.hpp>

namespace engine::render {
	namespace {
		// The descriptor sets SDL's GPU API gives each stage.
		struct StageSets {
			uint32_t Read = 0;
			uint32_t Uniforms = 0;
		};

		StageSets SetsOf(ShaderStage stage) {
			switch (stage) {
			case ShaderStage::Vertex:
				return {0, 1};
			case ShaderStage::Fragment:
				return {2, 3};
			case ShaderStage::Compute:
				break;
			}
			return {0, 2};
		}
		constexpr uint32_t COMPUTE_WRITTEN_SET = 1;

		// The first capability number the registry gives to an extension. Each needs
		// a device feature SDL never turns on, and among them are the ones that make
		// a pointer or a descriptor out of a number.
		constexpr uint32_t FIRST_EXTENSION_CAPABILITY = 4096;

		// The most of a validator's message that is kept, since it can quote the module.
		constexpr size_t MAXIMUM_DIAGNOSTIC_BYTES = 512;

		spv::ExecutionModel ModelOf(ShaderStage stage) {
			switch (stage) {
			case ShaderStage::Vertex:
				return spv::ExecutionModelVertex;
			case ShaderStage::Fragment:
				return spv::ExecutionModelFragment;
			case ShaderStage::Compute:
				break;
			}
			return spv::ExecutionModelGLCompute;
		}

		// What passed in this process, by its words and by what was asked of them, so the same
		// module that comes with a second world or view is not validated again. A digest
		// nobody can forge stands for the words. Refusals are not kept.
		class Admitted {
		  public:
			bool Holds(const assets::ContentHash &module) {
				const std::scoped_lock lock(Mutex);
				return Modules.contains(module);
			}
			void Add(const assets::ContentHash &module) {
				const std::scoped_lock lock(Mutex);
				if (Modules.size() >= MAXIMUM) Modules.clear();
				Modules.insert(module);
			}

		  private:
			static constexpr size_t MAXIMUM = 8192;
			std::mutex Mutex;
			std::set<assets::ContentHash> Modules;
		};

		std::optional<std::string>
		Validate(std::span<const uint32_t> spirv, ShaderStage stage, std::string_view entryPoint) {
			ENGINE_PROFILE_CAT("shader module validation", core::ProfileCategory::Assets);
			spvtools::SpirvTools validator(SPV_ENV_VULKAN_1_0);
			std::string diagnostic;
			validator.SetMessageConsumer(
				[&](spv_message_level_t, const char *, const spv_position_t &, const char *message) {
					if (diagnostic.empty())
						diagnostic = std::string(message).substr(0, MAXIMUM_DIAGNOSTIC_BYTES);
				}
			);
			if (!validator.IsValid() || !validator.Validate(spirv.data(), spirv.size()))
				return "is not valid SPIR-V: " +
					   (diagnostic.empty() ? std::string("no reason given") : diagnostic);
			try {
				const spirv_cross::Compiler module(spirv.data(), spirv.size());
				for (const spv::Capability capability : module.get_declared_capabilities())
					if (static_cast<uint32_t>(capability) >= FIRST_EXTENSION_CAPABILITY)
						return "needs a device extension: " +
							   ShaderCapabilityName(static_cast<uint32_t>(capability));
				const auto entries = module.get_entry_points_and_stages();
				if (entries.size() != 1 || entries.front().name != entryPoint)
					return "requires '" + std::string(entryPoint) + "' as its only entry point";
				if (entries.front().execution_model != ModelOf(stage))
					return std::string("is not a ") + Describe(stage) + " shader";
			} catch (const spirv_cross::CompilerError &error) {
				return "cannot be reflected: " + std::string(error.what());
			}
			return std::nullopt;
		}
	}

	std::optional<std::string>
	AdmitShaderModule(std::span<const uint32_t> spirv, ShaderStage stage, std::string_view entryPoint) {
		static Admitted admitted;
		assets::Hasher hasher;
		const auto kind = static_cast<std::byte>(stage);
		// The name's length comes first, or its end could pass for the first word.
		const uint64_t length = entryPoint.size();
		hasher.Update({&kind, 1});
		hasher.Update(std::as_bytes(std::span(&length, 1)));
		hasher.Update(std::as_bytes(std::span(entryPoint)));
		hasher.Update(std::as_bytes(spirv));
		const assets::ContentHash module = hasher.Finish();
		if (admitted.Holds(module)) return std::nullopt;
		auto refused = Validate(spirv, stage, entryPoint);
		if (!refused) admitted.Add(module);
		return refused;
	}

	std::optional<std::string>
	AdmitShaderSlots(std::span<const uint32_t> spirv, ShaderStage stage, const ShaderSlots &slots) {
		try {
			const spirv_cross::Compiler module(spirv.data(), spirv.size());
			// A slot declared and never read needs no binding.
			const auto used = module.get_shader_resources(module.get_active_interface_variables());
			if (!used.push_constant_buffers.empty() || !used.gl_plain_uniforms.empty() ||
				!used.separate_images.empty() || !used.separate_samplers.empty() ||
				!used.subpass_inputs.empty() || !used.atomic_counters.empty() ||
				!used.acceleration_structures.empty() || !used.shader_record_buffers.empty() ||
				!used.tensors.empty())
				return "reads a kind of resource no pass binds";

			std::optional<std::string> refused;
			const auto within = [&](const auto &resources, uint32_t set, uint32_t first, uint32_t count) {
				for (const spirv_cross::Resource &resource : resources) {
					const uint32_t held = module.get_decoration(resource.id, spv::DecorationDescriptorSet);
					const uint32_t binding = module.get_decoration(resource.id, spv::DecorationBinding);
					if (held == set && binding >= first && binding - first < count &&
						module.get_type(resource.type_id).array.empty())
						continue;
					refused = "reads '" + resource.name + "' at set " + std::to_string(held) + " binding " +
							  std::to_string(binding) + ", which is not one of the " + std::to_string(count) +
							  " bound for it";
				}
			};
			const StageSets sets = SetsOf(stage);
			within(used.sampled_images, sets.Read, 0, slots.Samplers);
			within(used.storage_buffers, sets.Read, slots.Samplers, slots.StorageBuffers);
			within(used.storage_images, COMPUTE_WRITTEN_SET, 0, slots.WrittenImages);
			within(used.uniform_buffers, sets.Uniforms, 0, slots.Uniforms);
			return refused;
		} catch (const spirv_cross::CompilerError &error) {
			return "cannot be reflected: " + std::string(error.what());
		}
	}
}

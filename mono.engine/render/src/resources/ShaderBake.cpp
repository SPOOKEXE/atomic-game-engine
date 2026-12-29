#include "resources/MaterialSamplerAdmission.hpp"
#include "resources/ShaderAdmission.hpp"
#include "resources/ShaderPlan.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/resources/ShaderBake.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/materials/MaterialGraphs.hpp>
#include <engine/scene/materials/MaterialLayers.hpp>
#include <engine/scene/materials/Materials.hpp>

#include <algorithm>
#include <map>
#include <span>
#include <utility>

namespace engine::render {
	void PlanCompiles(
		const ShaderAssembly &assembled,
		std::string_view name,
		CompiledAssembly &out,
		std::vector<CompileTask> &tasks
	) {
		if (!assembled.Error.empty()) return;
		tasks.push_back(
			{assembled.Forward,
			 assembled.Compute ? ShaderStage::Compute : ShaderStage::Fragment,
			 name,
			 &out.Forward}
		);
		if (assembled.Surface)
			tasks.push_back({assembled.GBuffer, ShaderStage::Fragment, name, &out.GBuffer});
		// A content hook is compiled into every program it reaches.
		for (size_t index = 1; assembled.Content && index < assembled.ContentPrograms.size(); ++index)
			tasks.push_back(
				{assembled.ContentPrograms[index],
				 IsContentCompute(index) ? ShaderStage::Compute : ShaderStage::Fragment,
				 name,
				 &out.Content[index - 1]}
			);
		// Only a generated layer prefix is ever baked.
		if (assembled.Surface && name.starts_with("bake/"))
			tasks.push_back({assembled.Bake, ShaderStage::Fragment, name, &out.Bake});
		for (size_t stage = 0; stage < assembled.Vertex.size(); ++stage)
			if (!assembled.Vertex[stage].empty())
				tasks.push_back({assembled.Vertex[stage], ShaderStage::Vertex, name, &out.Vertex[stage]});
	}

	std::string ProgramKey(ShaderStage stage, std::string_view source) {
		assets::Hasher hasher;
		const auto tag = static_cast<std::byte>(stage);
		hasher.Update({&tag, 1});
		hasher.Update(std::as_bytes(std::span(source)));
		return hasher.Finish().ToHex();
	}

	namespace {
		const char *StageName(ShaderStage stage) {
			switch (stage) {
			case ShaderStage::Vertex:
				return "vertex";
			case ShaderStage::Compute:
				return "compute";
			case ShaderStage::Fragment:
				break;
			}
			return "fragment";
		}

		// Of a name `ShaderData::IsValid` has accepted.
		ShaderStage BakedStageOf(std::string_view name) {
			return name == "vertex"	   ? ShaderStage::Vertex
				   : name == "compute" ? ShaderStage::Compute
									   : ShaderStage::Fragment;
		}
	}

	ShaderBake BakeMaterialGraph(ecs::Store &store, ecs::Entity graph, ShaderCompiler &compiler) {
		ENGINE_PROFILE_CAT("material graph bake", core::ProfileCategory::Assets);
		ShaderBake out;
		const auto refuse = [&out](std::string error) {
			out.Error = std::move(error);
			out.Data = {};
			return std::move(out);
		};
		const scene::CompiledGraphs::Entry *compiled = scene::CompiledGraphOf(store, graph);
		if (compiled == nullptr) return refuse("not a material graph");
		if (!compiled->Error.empty()) return refuse(compiled->Error);

		scene::ResolveMaterials(store);
		const core::Name name = store.InstanceNameOf(graph);
		scene::GraphPermutations permutations = scene::GraphPermutationsOf(store, graph);
		if (permutations.Used.empty()) permutations.Used.emplace_back();
		out.Declared = permutations.Declared;

		// By name, so one document bakes to one file.
		std::map<std::string, std::string> surfaces;
		for (const std::string &set : permutations.Used) {
			scene::KeywordSurface surface = scene::SurfaceWithKeywords(name, compiled->Code, set);
			surfaces.emplace(surface.Name.Text(), std::move(surface.Source));
		}
		if (const auto *layered = store.Resource<scene::LayeredShaders>())
			for (const auto &[id, entry] : layered->Surfaces)
				if (entry.Reporter == graph) surfaces.emplace(core::Name::FromId(id).Text(), entry.Source);
		out.Surfaces = surfaces.size();

		const ShaderModuleResolver modules = [&store](std::string_view module) -> std::optional<std::string> {
			scene::ShaderText held = scene::ShaderModuleTextOf(store, core::Name(module));
			if (!held.Found) return std::nullopt;
			return std::move(held.Code);
		};
		std::map<std::string, assets::ShaderVariant> programs;
		for (const auto &[surface, source] : surfaces) {
			const ShaderAssembly assembled = AssembleShader(surface, source, modules);
			if (!assembled.Error.empty()) return refuse(assembled.Error);
			CompiledAssembly results;
			std::vector<CompileTask> tasks;
			PlanCompiles(assembled, surface, results, tasks);
			for (const CompileTask &task : tasks) {
				std::string key = ProgramKey(task.Stage, task.Source);
				if (programs.contains(key)) continue;
				const ShaderCompilation built = compiler.Compile(task.Source, task.Stage, task.Name);
				if (built.Failed) return refuse(built.Error);
				core::ByteWriter words;
				for (const uint32_t word : built.SpirV)
					words.WriteUInt32(word);
				assets::ShaderVariant variant;
				variant.Name = key;
				variant.Stage = StageName(task.Stage);
				// The container tells variants of a stage apart by feature, and these differ in source.
				variant.Features.push_back({.Name = "source", .Value = key});
				variant.Instructions = built.Capabilities.Instructions;
				variant.TextureInstructions = built.Capabilities.TextureInstructions;
				if (task.Stage == ShaderStage::Compute) {
					variant.WorkgroupX = built.Capabilities.WorkgroupX;
					variant.WorkgroupY = built.Capabilities.WorkgroupY;
					variant.WorkgroupZ = built.Capabilities.WorkgroupZ;
				}
				variant.Payloads.push_back({"spirv", "main", "spirv1.0", words.TakeBytes()});
				programs.emplace(std::move(key), std::move(variant));
			}
		}
		if (programs.size() > assets::Shader::MAXIMUM_VARIANTS)
			return refuse(
				"needs " + std::to_string(programs.size()) + " programs, and a bake holds " +
				std::to_string(assets::Shader::MAXIMUM_VARIANTS) + ": use fewer keyword sets"
			);

		out.Data.CompilerVersion = "shaderc";
		out.Data.OptimizerVersion = "engine.render";
		out.Data.TranslatorVersion = "none";
		out.Data.ShaderAbi = BAKED_SURFACE_ABI;
		out.Data.TargetEnvironment = "vulkan1.0";
		for (auto &[key, variant] : programs)
			out.Data.Variants.push_back(std::move(variant));
		if (!out.Data.IsValid()) return refuse("the bake is not a valid shader asset");
		return out;
	}

	std::optional<std::string> ReadBakedPrograms(const assets::ShaderData &data, BakedPrograms &out) {
		if (data.ShaderAbi != BAKED_SURFACE_ABI || !data.IsValid())
			return "baked shaders require a valid " + std::string(BAKED_SURFACE_ABI) + " container";
		std::vector<BakedProgram> programs(data.Variants.size());
		for (size_t index = 0; index < programs.size(); ++index) {
			const assets::ShaderVariant &variant = data.Variants[index];
			const auto payload = std::ranges::find(
				variant.Payloads, std::string_view("spirv"), &assets::ShaderPayload::Backend
			);
			if (payload == variant.Payloads.end() || payload->EntryPoint != "main" ||
				payload->Bytes.size() % sizeof(uint32_t) != 0)
				return "baked program " + variant.Name + " requires a main SPIR-V payload";
			programs[index].Stage = BakedStageOf(variant.Stage);
			std::vector<uint32_t> &words = programs[index].SpirV;
			words.reserve(payload->Bytes.size() / sizeof(uint32_t));
			core::ByteReader reader(payload->Bytes);
			while (reader.Remaining() != 0)
				words.push_back(reader.ReadUInt32());
		}
		// A few milliseconds each and a bake holds dozens, so they are shared out.
		std::vector<std::optional<std::string>> refused(programs.size());
		parallel::Jobs::For(
			programs.size(),
			1,
			[&](size_t first, size_t last) {
				for (size_t index = first; index < last; ++index) {
					BakedProgram &program = programs[index];
					refused[index] = AdmitShaderModule(program.SpirV, program.Stage);
					if (!refused[index] && program.Stage == ShaderStage::Fragment)
						refused[index] = AdmitMaterialSamplers(std::span<const uint32_t>(program.SpirV));
					if (!refused[index]) program.Capabilities = InspectShaderCapabilities(program.SpirV);
				}
			},
			2
		);
		for (size_t index = 0; index < programs.size(); ++index)
			if (refused[index]) return "baked program " + data.Variants[index].Name + ": " + *refused[index];
		for (size_t index = 0; index < programs.size(); ++index)
			out.emplace(data.Variants[index].Name, std::move(programs[index]));
		return std::nullopt;
	}
}

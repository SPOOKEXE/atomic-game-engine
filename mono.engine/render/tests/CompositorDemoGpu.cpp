#include "DemoPipelineAsset.hpp"
#include "RenderFixture.hpp"
#include "RendererTestHooks.hpp"

#include <engine/core/Name.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/graph/RenderGraph.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/capture/SceneTextures.hpp>
#include <engine/render/pipeline/PipelineReaders.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <tuple>
#include <vector>
TEST_SUITE_ID("engine.render.compositordemogpu")
TEST_DEPENDS("engine.graph.pipelinedocument")
namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;
	void InstallBoundary(
		Renderer &renderer,
		graph::RenderGraph &pipeline,
		const char *name,
		std::span<const graph::ResourceId> resources,
		graph::NodeScope scope = graph::NodeScope::View
	) {
		const core::Name sinkKind(std::string(name) + "-sink");
		graph::NodeKindSpec spec;
		spec.Kind = sinkKind;
		spec.Scope = scope;
		spec.Queue = graph::ExecutionQueue::Cpu;
		spec.Category = graph::NodeCategory::Output;
		for (const auto resource : resources)
			spec.Inputs.push_back(
				{.Name = pipeline.FindResourceDesc(resource)->Name, .Kind = graph::ResourceKind::Texture}
			);
		REQUIRE(graph::RegisterNodeKind(std::move(spec)));
		REQUIRE(renderer.InstallNodeHandler(sinkKind, [](const graph::RunContext &) { return true; }));
		graph::Node sink;
		sink.Name = sinkKind;
		sink.Kind = sinkKind;
		sink.Scope = scope;
		sink.Reads.assign(resources.begin(), resources.end());
		REQUIRE(pipeline.AddNode(std::move(sink)).IsValid());
		REQUIRE(renderer.SetPipeline(core::Name(name), pipeline));
	}

	bool Constant16(
		std::span<const std::byte> image,
		uint32_t width,
		uint32_t height,
		const std::array<float, 4> &expected
	) {
		const size_t stride = (size_t(width) * 8 + 255) / 256 * 256;
		for (uint32_t y = 0; y < height; ++y)
			for (uint32_t x = 0; x < width; ++x)
				for (size_t channel = 0; channel < 4; ++channel) {
					uint16_t bits = 0;
					std::memcpy(&bits, image.data() + y * stride + x * 8 + channel * 2, 2);
					if (glm::unpackHalf1x16(bits) != expected[channel]) return false;
				}
		return true;
	}

	// Real shader commands in the engine's interface pass, so retained GUI pixels
	// are checked independently of the backend's per-frame readiness callback.
	struct SolidInterface : FrameOverlayHook {
		SDL_GPUDevice *Device = nullptr;
		SDL_GPUGraphicsPipeline *Pipeline = nullptr;
		bool Ready = true;
		uint32_t Records = 0;
		explicit SolidInterface(Renderer &renderer)
			: Device(static_cast<SDL_GPUDevice *>(renderer.Backend().Device)) {
			ShaderCompiler compiler;
			const auto vertex = compiler.Compile(
				R"(#version 450
void main(){ vec2 p=vec2((gl_VertexIndex<<1)&2,gl_VertexIndex&2); gl_Position=vec4(p*2.0-1.0,0.0,1.0); })",
				ShaderStage::Vertex
			);
			const auto fragment = compiler.Compile(
				R"(#version 450
layout(location=0) out vec4 colour;
void main(){ colour=vec4(0.25,0.0,0.0,0.5); })",
				ShaderStage::Fragment
			);
			REQUIRE_FALSE(vertex.Failed);
			REQUIRE_FALSE(fragment.Failed);
			const auto shader = [&](const ShaderCompilation &code, SDL_GPUShaderStage stage) {
				SDL_GPUShaderCreateInfo info{};
				info.code = reinterpret_cast<const uint8_t *>(code.SpirV.data());
				info.code_size = code.SpirV.size() * sizeof(uint32_t);
				info.entrypoint = "main";
				info.format = SDL_GPU_SHADERFORMAT_SPIRV;
				info.stage = stage;
				return SDL_CreateGPUShader(Device, &info);
			};
			auto *vertexShader = shader(vertex, SDL_GPU_SHADERSTAGE_VERTEX);
			auto *fragmentShader = shader(fragment, SDL_GPU_SHADERSTAGE_FRAGMENT);
			REQUIRE(vertexShader);
			REQUIRE(fragmentShader);
			SDL_GPUColorTargetDescription target{};
			target.format = static_cast<SDL_GPUTextureFormat>(renderer.Backend().ColourFormat);
			SDL_GPUGraphicsPipelineCreateInfo info{};
			info.vertex_shader = vertexShader;
			info.fragment_shader = fragmentShader;
			info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
			info.target_info.color_target_descriptions = &target;
			info.target_info.num_color_targets = 1;
			Pipeline = SDL_CreateGPUGraphicsPipeline(Device, &info);
			SDL_ReleaseGPUShader(Device, vertexShader);
			SDL_ReleaseGPUShader(Device, fragmentShader);
			REQUIRE(Pipeline);
		}
		~SolidInterface() override {
			SDL_ReleaseGPUGraphicsPipeline(Device, Pipeline);
		}
		bool Prepare(void *) override {
			return Ready;
		}
		void Record(void *, void *renderPass) override {
			auto *pass = static_cast<SDL_GPURenderPass *>(renderPass);
			SDL_BindGPUGraphicsPipeline(pass, Pipeline);
			SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
			++Records;
		}
	};

	std::string Solid() {
		return R"(#version 450
layout(location=0) in vec2 inUv; layout(location=0) out vec4 outColour;
layout(set=3,binding=0,std140) uniform Pass { mat4 a; mat4 b; vec4 c; vec4 d; uvec4 e; } pass;
void main(){ float band=step(0.5,fract(inUv.x*7.0)); outColour=vec4(mix(vec3(0.05,0.2,1.5),vec3(1.8,0.18,0.04),band),0.375); })";
	}
	std::string BloomSource() {
		return R"(#version 450
layout(location=0) in vec2 inUv; layout(location=0) out vec4 outColour;
layout(set=3,binding=0,std140) uniform Pass { mat4 a; mat4 b; vec4 c; vec4 d; uvec4 e; } pass;
void main(){ vec2 centre=abs(inUv-vec2(0.5)); float source=step(max(centre.x,centre.y),0.12); outColour=vec4(mix(vec3(0.03),vec3(8.0,2.0,0.5),source),0.375); })";
	}
	void
	Raster(graph::PipelineDocument &d, const char *n, const char *out, const std::string &source = Solid()) {
		d.Record(
			{.Kind = graph::EditKind::AddNode,
			 .Name = core::Name(n),
			 .NodeKind = core::Name("raster"),
			 .Scope = graph::NodeScope::View}
		);
		d.Record({.Kind = graph::EditKind::Writes, .Target = core::Name(out), .Key = core::Name("colour")});
		d.Record({.Kind = graph::EditKind::Set, .Key = core::Name("source"), .Value = source});
	}
	graph::RenderGraph Install(Renderer &r) {
		auto base = engine::render::test::DemoPipelineAsset("CompositorDemo.pipeline");
		graph::PipelineDocument d;
		bool inserted = false;
		for (auto &e : base.Edits()) {
			if (e.Kind == graph::EditKind::AddNode && e.Name == core::Name("dof") && !inserted) {
				d.Record(
					{.Kind = graph::EditKind::Enable, .Name = core::Name("shader-lenses"), .Enabled = false}
				);
				Raster(d, "compositor-solid-source", "lens-b");
				inserted = true;
			}
			d.Record(e);
		}
		REQUIRE(inserted);
		core::Name sink("compositor-gpu-sink");
		graph::NodeKindSpec s;
		s.Kind = sink;
		s.Scope = graph::NodeScope::Frame;
		s.Queue = graph::ExecutionQueue::Cpu;
		s.Category = graph::NodeCategory::Output;
		for (auto n :
			 {"grade",
			  "hsv-grade",
			  "mixed",
			  "transformed",
			  "blur-horizontal",
			  "blurred",
			  "compositor-display",
			  "compositor-scene",
			  "compositor-output"})
			s.Inputs.push_back({.Name = core::Name(n), .Kind = graph::ResourceKind::Texture});
		REQUIRE(graph::RegisterNodeKind(std::move(s)));
		REQUIRE(r.InstallNodeHandler(sink, [](const graph::RunContext &) { return true; }));
		d.Record(
			{.Kind = graph::EditKind::AddNode,
			 .Name = sink,
			 .NodeKind = sink,
			 .Scope = graph::NodeScope::Frame}
		);
		for (auto n :
			 {"grade",
			  "hsv-grade",
			  "mixed",
			  "transformed",
			  "blur-horizontal",
			  "blurred",
			  "compositor-display",
			  "compositor-scene",
			  "compositor-output"})
			d.Record({.Kind = graph::EditKind::Reads, .Target = core::Name(n), .Key = core::Name(n)});
		graph::RenderGraph g;
		core::Name o;
		REQUIRE(graph::Build(d, g, o) == graph::PipelineDocumentStatus::Ok);
		REQUIRE(r.SetPipeline(core::Name("compositor-gpu"), g));
		return g;
	}
	graph::RenderGraph InstallBloom(Renderer &renderer) {
		graph::RenderGraph graph;
		const auto texture = [&graph](const char *name, graph::ResourceFormat format) {
			const graph::ResourceId resource = graph.AddResource(
				{.Name = core::Name(name), .Kind = graph::ResourceKind::Colour, .Format = format}
			);
			REQUIRE(resource.IsValid());
			return resource;
		};
		const graph::ResourceId source = texture("bloom-source", graph::ResourceFormat::RGBA16F);
		const graph::ResourceId bloom = texture("bloom-result", graph::ResourceFormat::RGBA16F);
		const graph::ResourceId tonemapped = texture("tonemapped", graph::ResourceFormat::RGBA8);

		graph::Node raster;
		raster.Name = core::Name("bloom-source-pass");
		raster.Kind = core::Name("raster");
		raster.Scope = graph::NodeScope::View;
		raster.Writes = {source};
		raster.Parameters.push_back({core::Name("source"), BloomSource()});
		REQUIRE(graph.AddNode(std::move(raster)).IsValid());

		for (const auto &[name, kind, reads, writes] : std::array{
				 std::tuple{"bloom-pass", "bloom", std::vector{source}, std::vector{bloom}},
				 std::tuple{"tonemap-pass", "tonemap", std::vector{source, bloom}, std::vector{tonemapped}},
			 }) {
			graph::Node node;
			node.Name = core::Name(name);
			node.Kind = core::Name(kind);
			node.Scope = graph::NodeScope::View;
			node.Reads = reads;
			node.Writes = writes;
			REQUIRE(graph.AddNode(std::move(node)).IsValid());
		}

		const core::Name sinkKind("bloom-test-boundary");
		graph::NodeKindSpec sinkSpec;
		sinkSpec.Kind = sinkKind;
		sinkSpec.Scope = graph::NodeScope::Frame;
		sinkSpec.Queue = graph::ExecutionQueue::Cpu;
		sinkSpec.Category = graph::NodeCategory::Output;
		sinkSpec.Inputs.push_back({.Name = core::Name("tonemapped"), .Kind = graph::ResourceKind::Texture});
		REQUIRE(graph::RegisterNodeKind(std::move(sinkSpec)));
		REQUIRE(renderer.InstallNodeHandler(sinkKind, [](const graph::RunContext &) { return true; }));
		graph::Node sink;
		sink.Name = sinkKind;
		sink.Kind = sinkKind;
		sink.Scope = graph::NodeScope::Frame;
		sink.Reads = {tonemapped};
		REQUIRE(graph.AddNode(std::move(sink)).IsValid());
		REQUIRE(renderer.SetPipeline(core::Name("bloom-gpu"), graph));
		return graph;
	}

	std::vector<std::byte>
	CaptureTexture(Renderer &r, SDL_GPUTexture *t, uint32_t w, uint32_t h, uint32_t pixelBytes) {
		auto *d = static_cast<SDL_GPUDevice *>(r.Backend().Device);
		REQUIRE(d);
		REQUIRE(t);
		size_t row = (size_t(w) * pixelBytes + 255) / 256 * 256;
		SDL_GPUTransferBufferCreateInfo i{};
		i.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
		i.size = uint32_t(row * h);
		auto *b = SDL_CreateGPUTransferBuffer(d, &i);
		REQUIRE(b);
		auto *c = SDL_AcquireGPUCommandBuffer(d);
		REQUIRE(c);
		auto *p = SDL_BeginGPUCopyPass(c);
		REQUIRE(p);
		SDL_GPUTextureRegion src{};
		src.texture = t;
		src.w = w;
		src.h = h;
		src.d = 1;
		SDL_GPUTextureTransferInfo dst{};
		dst.transfer_buffer = b;
		dst.pixels_per_row = uint32_t(row / pixelBytes);
		dst.rows_per_layer = h;
		SDL_DownloadFromGPUTexture(p, &src, &dst);
		SDL_EndGPUCopyPass(p);
		auto *f = SDL_SubmitGPUCommandBufferAndAcquireFence(c);
		REQUIRE(f);
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
		while (!SDL_QueryGPUFence(d, f) && std::chrono::steady_clock::now() < deadline)
			SDL_Delay(1);
		REQUIRE(SDL_QueryGPUFence(d, f));
		std::vector<std::byte> out(row * h);
		const void *mapped = SDL_MapGPUTransferBuffer(d, b, false);
		REQUIRE(mapped != nullptr);
		std::memcpy(out.data(), mapped, out.size());
		SDL_UnmapGPUTransferBuffer(d, b);
		SDL_ReleaseGPUFence(d, f);
		SDL_ReleaseGPUTransferBuffer(d, b);
		return out;
	}
	std::vector<std::byte> Capture16(Renderer &r, core::Name n, size_t slot, uint32_t w, uint32_t h) {
		return CaptureTexture(r, static_cast<SDL_GPUTexture *>(r.ResourceTexture(n, slot)), w, h, 8);
	}
	std::vector<std::byte> Capture32(Renderer &r, core::Name n, size_t slot, uint32_t w, uint32_t h) {
		return CaptureTexture(r, static_cast<SDL_GPUTexture *>(r.ResourceTexture(n, slot)), w, h, 16);
	}
	bool SameRgba16(
		std::span<const std::byte> left, std::span<const std::byte> right, uint32_t width, uint32_t height
	) {
		const size_t rowBytes = (static_cast<size_t>(width) * 8 + 255) / 256 * 256;
		if (left.size() != rowBytes * height || right.size() != left.size()) return false;
		for (uint32_t row = 0; row < height; ++row) {
			const size_t offset = row * rowBytes;
			if (!std::equal(left.begin() + offset, left.begin() + offset + width * 8, right.begin() + offset))
				return false;
		}
		return true;
	}

	double Diff16(std::span<const std::byte> a, std::span<const std::byte> b, uint32_t w, uint32_t h) {
		size_t row = (size_t(w) * 8 + 255) / 256 * 256;
		double sum = 0;
		for (uint32_t y = 0; y < h; y++)
			for (uint32_t x = 0; x < w; x++)
				for (size_t c = 0; c < 3; c++) {
					uint16_t l = 0, r = 0;
					std::memcpy(&l, a.data() + y * row + x * 8 + c * 2, 2);
					std::memcpy(&r, b.data() + y * row + x * 8 + c * 2, 2);
					sum += std::abs(glm::unpackHalf1x16(l) - glm::unpackHalf1x16(r));
				}
		return sum;
	}
	double
	MaxError16To32(std::span<const std::byte> half, std::span<const std::byte> full, uint32_t w, uint32_t h) {
		const size_t halfRow = (size_t(w) * 8 + 255) / 256 * 256;
		const size_t fullRow = (size_t(w) * 16 + 255) / 256 * 256;
		double maxError = 0;
		for (uint32_t y = 0; y < h; ++y)
			for (uint32_t x = 0; x < w; ++x)
				for (size_t channel = 0; channel < 4; ++channel) {
					uint16_t halfBits = 0;
					float fullValue = 0;
					std::memcpy(&halfBits, half.data() + y * halfRow + x * 8 + channel * 2, 2);
					std::memcpy(&fullValue, full.data() + y * fullRow + x * 16 + channel * 4, 4);
					maxError =
						std::max(maxError, double(std::abs(glm::unpackHalf1x16(halfBits) - fullValue)));
				}
		return maxError;
	}

	std::string FocusDepth() {
		return R"(#version 450
layout(location=0) in vec2 inUv; layout(location=0) out vec4 outColour;
layout(set=3,binding=0,std140) uniform Pass { mat4 a; mat4 b; vec4 c; vec4 d; uvec4 e; } pass;
void main(){ outColour=vec4(inUv.x < 0.5 ? 24.0 : 100.0); })";
	}
	std::string FarDepth() {
		return R"(#version 450
layout(location=0) in vec2 inUv; layout(location=0) out vec4 outColour;
layout(set=3,binding=0,std140) uniform Pass { mat4 a; mat4 b; vec4 c; vec4 d; uvec4 e; } pass;
void main(){ outColour=vec4(100.0); })";
	}
	// One bright column, at x = 20 of a 41 pixel wide target.
	std::string BrightColumn() {
		return R"(#version 450
layout(location=0) in vec2 inUv; layout(location=0) out vec4 outColour;
layout(set=3,binding=0,std140) uniform Pass { mat4 a; mat4 b; vec4 c; vec4 d; uvec4 e; } pass;
void main(){ outColour=vec4(vec3(int(gl_FragCoord.x) == 20 ? 8.0 : 0.0),1.0); })";
	}
	// One bright column, at x = 22: just inside the far half of `FocusDepth`.
	std::string BrightColumnBesideFocus() {
		return R"(#version 450
layout(location=0) in vec2 inUv; layout(location=0) out vec4 outColour;
layout(set=3,binding=0,std140) uniform Pass { mat4 a; mat4 b; vec4 c; vec4 d; uvec4 e; } pass;
void main(){ outColour=vec4(vec3(int(gl_FragCoord.x) == 22 ? 8.0 : 0.0),1.0); })";
	}
	std::string EmptyDepth() {
		return R"(#version 450
layout(location=0) in vec2 inUv; layout(location=0) out vec4 outColour;
layout(set=3,binding=0,std140) uniform Pass { mat4 a; mat4 b; vec4 c; vec4 d; uvec4 e; } pass;
void main(){ outColour=vec4(0.0); })";
	}
	std::string SunBlockerDepth() {
		return R"(#version 450
layout(location=0) in vec2 inUv; layout(location=0) out vec4 outColour;
layout(set=3,binding=0,std140) uniform Pass { mat4 a; mat4 b; vec4 c; vec4 d; uvec4 e; } pass;
void main(){ float blocked=step(0.40,inUv.x)*step(inUv.x,0.60)*step(0.40,inUv.y)*step(inUv.y,0.60); outColour=vec4(blocked); })";
	}
	graph::RenderGraph InstallEffect(
		Renderer &renderer,
		const char *pipelineName,
		const char *effectKind,
		const std::string &colour,
		const std::string &depth,
		graph::ResourceLifetime outputLifetime = graph::ResourceLifetime::Transient,
		bool laterBlur = false,
		uint32_t outputDivisor = 1
	) {
		graph::RenderGraph graph;
		auto texture = [&graph](
						   const char *name,
						   graph::ResourceFormat format,
						   graph::ResourceLifetime lifetime = graph::ResourceLifetime::Transient,
						   uint32_t divisor = 1
					   ) {
			const graph::ResourceId resource = graph.AddResource(
				{.Name = core::Name(name),
				 .Kind = graph::ResourceKind::Colour,
				 .Format = format,
				 .Divisor = divisor,
				 .Lifetime = lifetime}
			);
			REQUIRE(resource.IsValid());
			return resource;
		};
		const graph::ResourceId source = texture("effect-source", graph::ResourceFormat::RGBA16F);
		const graph::ResourceId linearDepth = texture("effect-depth", graph::ResourceFormat::R32F);
		const graph::ResourceId result =
			texture("effect-result", graph::ResourceFormat::RGBA16F, outputLifetime, outputDivisor);
		auto raster = [&graph](const char *name, graph::ResourceId output, const std::string &sourceText) {
			graph::Node node;
			node.Name = core::Name(name);
			node.Kind = core::Name("raster");
			node.Scope = graph::NodeScope::View;
			node.Writes = {output};
			node.Parameters.push_back({core::Name("source"), sourceText});
			REQUIRE(graph.AddNode(std::move(node)).IsValid());
		};
		raster("effect-colour-pass", source, colour);
		raster("effect-depth-pass", linearDepth, depth);
		graph::Node effect;
		effect.Name = core::Name("effect-pass");
		effect.Kind = core::Name(effectKind);
		effect.Scope = graph::NodeScope::View;
		effect.Reads = {source, linearDepth};
		effect.Writes = {result};
		if (std::string_view(effectKind) == "shader-lenses") {
			const auto scratch = texture(
				"effect-scratch",
				graph::ResourceFormat::RGBA16F,
				graph::ResourceLifetime::Transient,
				outputDivisor
			);
			effect.ReadPorts = {core::Name("colour"), core::Name("depth")};
			effect.Writes.push_back(scratch);
			effect.WritePorts = {core::Name("colour"), core::Name("scratch")};
		}
		REQUIRE(graph.AddNode(std::move(effect)).IsValid());
		graph::ResourceId late;
		if (laterBlur) {
			late = texture("later-blur", graph::ResourceFormat::RGBA16F);
			graph::Node blur;
			blur.Name = core::Name("later-blur-pass");
			blur.Kind = core::Name("blur");
			blur.Reads = {result};
			blur.Writes = {late};
			REQUIRE(graph.AddNode(std::move(blur)).IsValid());
		}
		const core::Name sinkKind(std::string(pipelineName) + "-sink");
		graph::NodeKindSpec sinkSpec;
		sinkSpec.Kind = sinkKind;
		sinkSpec.Scope = graph::NodeScope::Frame;
		sinkSpec.Queue = graph::ExecutionQueue::Cpu;
		sinkSpec.Category = graph::NodeCategory::Output;
		sinkSpec.Inputs.push_back({.Name = core::Name("colour"), .Kind = graph::ResourceKind::Texture});
		if (laterBlur)
			sinkSpec.Inputs.push_back({.Name = core::Name("later"), .Kind = graph::ResourceKind::Texture});
		REQUIRE(graph::RegisterNodeKind(std::move(sinkSpec)));
		REQUIRE(renderer.InstallNodeHandler(sinkKind, [](const graph::RunContext &) { return true; }));
		graph::Node sink;
		sink.Name = sinkKind;
		sink.Kind = sinkKind;
		sink.Scope = graph::NodeScope::Frame;
		sink.Reads = {result};
		if (laterBlur) sink.Reads.push_back(late);
		REQUIRE(graph.AddNode(std::move(sink)).IsValid());
		REQUIRE(renderer.SetPipeline(core::Name(pipelineName), graph));
		return graph;
	}
	double Diff16Region(
		std::span<const std::byte> a,
		std::span<const std::byte> b,
		uint32_t w,
		uint32_t h,
		uint32_t firstX,
		uint32_t lastX
	) {
		const size_t row = (size_t(w) * 8 + 255) / 256 * 256;
		double sum = 0.0;
		for (uint32_t y = 0; y < h; y++)
			for (uint32_t x = firstX; x < lastX; x++)
				for (size_t c = 0; c < 3; c++) {
					uint16_t left = 0, right = 0;
					std::memcpy(&left, a.data() + y * row + x * 8 + c * 2, 2);
					std::memcpy(&right, b.data() + y * row + x * 8 + c * 2, 2);
					sum += std::abs(glm::unpackHalf1x16(left) - glm::unpackHalf1x16(right));
				}
		return sum;
	}
	size_t Lit(const CapturedImage &i) {
		size_t n = 0;
		for (uint32_t y = 0; y < i.Height; y++)
			for (uint32_t x = 0; x < i.Width; x++) {
				auto p = y * i.RowStrideBytes + x * 4;
				n += std::to_integer<uint8_t>(i.Bytes[p]) || std::to_integer<uint8_t>(i.Bytes[p + 1]) ||
					 std::to_integer<uint8_t>(i.Bytes[p + 2]);
			}
		return n;
	}
	// Authored RGBA sRGB is sampled into the headless native BGRA unorm target.
	// Permit one code value for the GPU's storage conversion rounding.
	size_t NativeConversionMismatch(const CapturedImage &source, const CapturedImage &native) {
		size_t different = 0;
		for (uint32_t y = 0; y < source.Height; ++y)
			for (uint32_t x = 0; x < source.Width; ++x) {
				const size_t from = y * source.RowStrideBytes + x * 4;
				const size_t to = y * native.RowStrideBytes + x * 4;
				bool mismatch = false;
				for (size_t channel = 0; channel < 3; ++channel) {
					const float encoded =
						float(std::to_integer<uint8_t>(source.Bytes[from + channel])) / 255.f;
					const float linear =
						encoded <= 0.04045f ? encoded / 12.92f : std::pow((encoded + 0.055f) / 1.055f, 2.4f);
					const int expected = int(std::round(linear * 255.f));
					const int actual = std::to_integer<uint8_t>(native.Bytes[to + 2 - channel]);
					mismatch |= std::abs(expected - actual) > 1;
				}
				different += mismatch;
			}
		return different;
	}

}

size_t Different(const CapturedImage &a, const CapturedImage &b) {
	size_t changed = 0;
	for (uint32_t y = 0; y < a.Height; ++y)
		for (uint32_t x = 0; x < a.Width; ++x) {
			const size_t at = y * a.RowStrideBytes + x * 4;
			changed += a.Bytes[at] != b.Bytes[at] || a.Bytes[at + 1] != b.Bytes[at + 1] ||
					   a.Bytes[at + 2] != b.Bytes[at + 2];
		}
	return changed;
}
TEST_CASE("compositor demo runs its authored image workflow on Vulkan", "[render][gpu][compositor][.] ") {
	FixtureDevice f;
	f.Initialise();
	Install(f.Render);
	SceneTarget t{41, 31};
	View v;
	v.World = 1;
	v.Pipeline = core::Name("compositor-gpu");
	v.Target = &t;
	OverlayImage o;
	o.Resize(41, 31);
	o.Fill(2, 3, 7, 6, 17, 231, 41, 255);
	auto frame = f.Render.Render(std::span(&v, 1), o, nullptr, false);
	for (auto n :
		 {"compositor-solid-source",
		  "grade-exposure",
		  "grade-hsv",
		  "mix-original",
		  "frame-transform",
		  "blur-x",
		  "blur-y",
		  "compositor-tonemap",
		  "compositor-present",
		  "compositor-interface-pass",
		  "compositor-overlay",
		  "compositor-output-image"})
		CHECK(frame.Ran(core::Name(n)));
	auto cap = [&](const char *n) {
		return CaptureResource(f.Render, core::Name(n), v.Slot, 41, 31, ImageFormat::Rgba8Unorm);
	};
	auto grade16 = Capture16(f.Render, core::Name("grade"), v.Slot, 41, 31);
	auto source16 = Capture16(f.Render, core::Name("lens-b"), v.Slot, 41, 31);
	auto hsv16 = Capture16(f.Render, core::Name("hsv-grade"), v.Slot, 41, 31);
	auto mixed16 = Capture16(f.Render, core::Name("mixed"), v.Slot, 41, 31);
	auto transformed16 = Capture16(f.Render, core::Name("transformed"), v.Slot, 41, 31);
	auto blurX16 = Capture16(f.Render, core::Name("blur-horizontal"), v.Slot, 41, 31);
	auto blurred16 = Capture16(f.Render, core::Name("blurred"), v.Slot, 41, 31);
	CHECK(Diff16(source16, grade16, 41, 31) > 1);
	CHECK(Diff16(grade16, hsv16, 41, 31) > 1);
	CHECK(Diff16(hsv16, mixed16, 41, 31) > 1);
	CHECK(Diff16(mixed16, transformed16, 41, 31) > 1);
	CHECK(Diff16(transformed16, blurX16, 41, 31) > 1);
	CHECK(Diff16(blurX16, blurred16, 41, 31) > 0.1);
	auto display = cap("compositor-display");
	auto scene = cap("compositor-scene");
	auto output = cap("compositor-output");
	CHECK(Lit(display) > 100);
	CHECK(Lit(scene) > 100);
	CHECK(Lit(output) > 100);
	// Debug overlays belong to a visible window. The headless compositor still
	// runs the overlay node, copying the scene unchanged into its final image.
	CHECK(Different(scene, output) == 0);
}

TEST_CASE(
	"disabled default lighting effects avoid fullscreen draws on Vulkan", "[render][gpu][lighting-effects]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	SceneTarget target{41, 31};
	View view;
	view.World = 1;
	view.Target = &target;
	OverlayImage overlay;
	scene::WorldLighting lighting;
	lighting.Direction = {0.0f, 0.0f, 1.0f};
	fixture.Render.SetLighting(lighting);
	const auto disabled = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	REQUIRE(disabled.Submitted);
	const auto original =
		CaptureResource(fixture.Render, core::Name("tonemapped"), view.Slot, 41, 31, ImageFormat::Rgba8Unorm);
	for (const bool enabled : {true, false, true, false}) {
		lighting.BloomIntensity = enabled ? 1.0f : 0.0f;
		lighting.DepthOfFieldIntensity = enabled ? 1.0f : 0.0f;
		lighting.GodRayIntensity = enabled ? 1.0f : 0.0f;
		fixture.Render.SetLighting(lighting);
		const auto frame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		REQUIRE(frame.Submitted);
		// Four passes of bloom, one of depth of field and one of god rays.
		CHECK(frame.DrawCalls == disabled.DrawCalls + (enabled ? 6 : 0));
		if (!enabled) {
			const auto repeated = CaptureResource(
				fixture.Render, core::Name("tonemapped"), view.Slot, 41, 31, ImageFormat::Rgba8Unorm
			);
			CHECK(Different(original, repeated) == 0);
		}
	}
}

TEST_CASE("bloom spreads HDR highlights before tone mapping on Vulkan", "[render][gpu][bloom]") {
	FixtureDevice fixture;
	fixture.Initialise();
	RenderCounterReader work(fixture.Render);
	REQUIRE(
		fixture.Render.Backend().ColourFormat == static_cast<uint32_t>(SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM)
	);
	InstallBloom(fixture.Render);
	SceneTarget target{41, 31};
	View view;
	view.World = 1;
	view.Pipeline = core::Name("bloom-gpu");
	view.Target = &target;
	OverlayImage overlay;

	scene::WorldLighting lighting;
	lighting.BloomThreshold = 0.5f;
	lighting.BloomRadius = 6.0f;
	fixture.Render.SetLighting(lighting);
	const auto clearBefore = work[RenderCounter::ColourClearCommands];
	const auto clearBytesBefore = work[RenderCounter::ColourClearBytes];
	const auto disabled = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	CHECK(work[RenderCounter::ColourClearCommands] - clearBefore == 1);
	CHECK(work[RenderCounter::ColourClearBytes] - clearBytesBefore == 41 * 31 * 8);
	CHECK(disabled.DrawCalls == 2);
	const auto zeroBloom = Capture16(fixture.Render, core::Name("bloom-result"), view.Slot, 41, 31);
	const std::vector<std::byte> zero(zeroBloom.size());
	CHECK(SameRgba16(zeroBloom, zero, 41, 31));
	const auto withoutBloom =
		CaptureResource(fixture.Render, core::Name("tonemapped"), view.Slot, 41, 31, ImageFormat::Bgra8Unorm);

	lighting.BloomIntensity = 1.5f;
	fixture.Render.SetLighting(lighting);
	const auto enabled = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	// Gathered at half the size, blurred both ways and enlarged.
	CHECK(enabled.DrawCalls == disabled.DrawCalls + 4);
	const auto withBloom =
		CaptureResource(fixture.Render, core::Name("tonemapped"), view.Slot, 41, 31, ImageFormat::Bgra8Unorm);

	CHECK(Different(withoutBloom, withBloom) > 100);
	const size_t neighbour = 15 * withBloom.RowStrideBytes + 14 * 4;
	CHECK(
		std::to_integer<uint8_t>(withBloom.Bytes[neighbour + 2]) >
		std::to_integer<uint8_t>(withoutBloom.Bytes[neighbour + 2])
	);

	lighting.BloomIntensity = 0.0f;
	fixture.Render.SetLighting(lighting);
	const auto disabledAgain = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	CHECK(disabledAgain.DrawCalls == disabled.DrawCalls);
	const auto reset =
		CaptureResource(fixture.Render, core::Name("tonemapped"), view.Slot, 41, 31, ImageFormat::Bgra8Unorm);
	CHECK(Different(withoutBloom, reset) == 0);
	const auto clearedBloom = Capture16(fixture.Render, core::Name("bloom-result"), view.Slot, 41, 31);
	CHECK(SameRgba16(clearedBloom, zero, 41, 31));
}

TEST_CASE("depth of field preserves focus and blurs distant HDR detail on Vulkan", "[render][gpu][dof]") {
	FixtureDevice fixture;
	fixture.Initialise();
	InstallEffect(fixture.Render, "dof-gpu", "dof", Solid(), FocusDepth());
	SceneTarget target{41, 31};
	View view;
	view.World = 1;
	view.Pipeline = core::Name("dof-gpu");
	view.Target = &target;
	OverlayImage overlay;
	scene::WorldLighting lighting;
	lighting.DepthOfFieldFocusDistance = 24.0f;
	lighting.DepthOfFieldFocusRange = 2.0f;
	lighting.DepthOfFieldRadius = 6.0f;
	fixture.Render.SetLighting(lighting);
	const auto disabled = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	const auto source = Capture16(fixture.Render, core::Name("effect-source"), view.Slot, 41, 31);
	const auto copied = Capture16(fixture.Render, core::Name("effect-result"), view.Slot, 41, 31);
	CHECK(SameRgba16(source, copied, 41, 31));
	lighting.DepthOfFieldIntensity = 1.0f;
	fixture.Render.SetLighting(lighting);
	const auto enabled = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	CHECK(enabled.DrawCalls == disabled.DrawCalls + 1);
	const auto blurred = Capture16(fixture.Render, core::Name("effect-result"), view.Slot, 41, 31);
	CHECK(Diff16Region(source, blurred, 41, 31, 0, 20) < 0.01);
	const size_t rowBytes = (41 * 8 + 255) / 256 * 256;
	for (uint32_t row = 0; row < 31; ++row) {
		const size_t offset = row * rowBytes;
		CHECK(
			std::equal(source.begin() + offset, source.begin() + offset + 20 * 8, blurred.begin() + offset)
		);
	}
	CHECK(Diff16Region(source, blurred, 41, 31, 21, 41) > 10.0);

	lighting.DepthOfFieldIntensity = 0.0f;
	fixture.Render.SetLighting(lighting);
	const auto disabledAgain = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	CHECK(disabledAgain.DrawCalls == disabled.DrawCalls);
	const auto copiedAgain = Capture16(fixture.Render, core::Name("effect-result"), view.Slot, 41, 31);
	CHECK(SameRgba16(source, copiedAgain, 41, 31));
}

TEST_CASE("depth of field spreads detail across its radius on Vulkan", "[render][gpu][dof]") {
	FixtureDevice fixture;
	fixture.Initialise();
	InstallEffect(fixture.Render, "dof-spread", "dof", BrightColumn(), FarDepth());
	SceneTarget target{41, 31};
	View view;
	view.World = 1;
	view.Pipeline = core::Name("dof-spread");
	view.Target = &target;
	OverlayImage overlay;
	scene::WorldLighting lighting;
	lighting.DepthOfFieldFocusDistance = 24.0f;
	lighting.DepthOfFieldFocusRange = 2.0f;
	lighting.DepthOfFieldRadius = 6.0f;
	lighting.DepthOfFieldIntensity = 1.0f;
	fixture.Render.SetLighting(lighting);
	fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	const auto blurred = Capture16(fixture.Render, core::Name("effect-result"), view.Slot, 41, 31);
	const size_t rowBytes = (41 * 8 + 255) / 256 * 256;
	const auto red = [&](uint32_t x) {
		uint16_t bits = 0;
		std::memcpy(&bits, blurred.data() + 15 * rowBytes + x * 8, 2);
		return glm::unpackHalf1x16(bits);
	};
	// A blur fills the gap between the column and its radius on both sides.
	// Copying the column to the radius alone, which reads as a doubled
	// image, leaves these pixels dark.
	for (const uint32_t x : {19u, 21u, 17u, 23u})
		CHECK(red(x) > 0.05f);
	CHECK(red(20) < 8.0f);
	CHECK(red(20) > red(23));
	CHECK(red(10) == 0.0f);
}

TEST_CASE("depth of field adds no light beside a sharp region on Vulkan", "[render][gpu][dof]") {
	// The blurred half's pixels by the edge refuse the sharp half's samples.
	// Refused samples once repeated the running mean of the inner samples,
	// which had already seen the bright column, so the column's light was
	// counted many times over and it glowed. A blur only moves light.
	FixtureDevice fixture;
	fixture.Initialise();
	InstallEffect(fixture.Render, "dof-edge", "dof", BrightColumnBesideFocus(), FocusDepth());
	SceneTarget target{41, 31};
	View view;
	view.World = 1;
	view.Pipeline = core::Name("dof-edge");
	view.Target = &target;
	OverlayImage overlay;
	scene::WorldLighting lighting;
	lighting.DepthOfFieldFocusDistance = 24.0f;
	lighting.DepthOfFieldFocusRange = 2.0f;
	lighting.DepthOfFieldRadius = 6.0f;
	lighting.DepthOfFieldIntensity = 1.0f;
	fixture.Render.SetLighting(lighting);
	fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	const auto source = Capture16(fixture.Render, core::Name("effect-source"), view.Slot, 41, 31);
	const auto blurred = Capture16(fixture.Render, core::Name("effect-result"), view.Slot, 41, 31);
	const size_t rowBytes = (41 * 8 + 255) / 256 * 256;
	const auto total = [&](std::span<const std::byte> image) {
		double sum = 0.0;
		for (uint32_t row = 0; row < 31; ++row)
			for (uint32_t x = 0; x < 41; ++x) {
				uint16_t bits = 0;
				std::memcpy(&bits, image.data() + row * rowBytes + x * 8, 2);
				sum += glm::unpackHalf1x16(bits);
			}
		return sum;
	};
	INFO("source=" << total(source) << " blurred=" << total(blurred));
	CHECK(total(blurred) <= total(source));
}

TEST_CASE(
	"inactive lighting effects preserve HDR pixels without effect draws", "[render][gpu][inactive-effects]"
) {
	for (const auto &[name, kind] :
		 std::array{std::pair{"inactive-dof", "dof"}, std::pair{"inactive-god-rays", "god-rays"}}) {
		INFO(kind);
		FixtureDevice fixture;
		fixture.Initialise();
		RenderCounterReader work(fixture.Render);
		InstallEffect(fixture.Render, name, kind, Solid(), FocusDepth());
		SceneTarget target{41, 31};
		View view;
		view.World = 1;
		view.Pipeline = core::Name(name);
		view.Target = &target;
		OverlayImage overlay;
		scene::WorldLighting lighting;
		lighting.Direction = {0, 0, 1};
		const auto expectIdentity = [&] {
			fixture.Render.SetLighting(lighting);
			const auto copiesBefore = work[RenderCounter::IdentityCopyCommands];
			const auto bytesBefore = work[RenderCounter::IdentityCopyBytes];
			const auto frame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
			CHECK(frame.DrawCalls == 2);
			CHECK(frame.ComputeDispatches == 0);
			CHECK(work[RenderCounter::IdentityCopyCommands] - copiesBefore == 0);
			CHECK_FALSE(frame.Ran(core::Name("effect-pass")));
			CHECK(
				fixture.Render.ResourceTexture(core::Name("effect-source"), view.Slot) ==
				fixture.Render.ResourceTexture(core::Name("effect-result"), view.Slot)
			);
			CHECK(work[RenderCounter::IdentityCopyBytes] - bytesBefore == 0);
			const auto source = Capture16(fixture.Render, core::Name("effect-source"), view.Slot, 41, 31);
			const auto output = Capture16(fixture.Render, core::Name("effect-result"), view.Slot, 41, 31);
			CHECK(Diff16(source, output, 41, 31) == 0);
		};
		expectIdentity();
		lighting.DepthOfFieldIntensity = 1;
		lighting.GodRayIntensity = 1;
		fixture.Render.SetLighting(lighting);
		CHECK(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).DrawCalls == 3);
		CHECK(
			fixture.Render.ResourceTexture(core::Name("effect-source"), view.Slot) !=
			fixture.Render.ResourceTexture(core::Name("effect-result"), view.Slot)
		);
		// An active image must be replaced when the same output becomes inactive.
		lighting.DepthOfFieldRadius = 0;
		lighting.GodRayRadius = 0;
		expectIdentity();
		if (std::string_view(kind) == "god-rays") {
			lighting.GodRayRadius = 16;
			lighting.Direction = {0, 0, -1};
			expectIdentity();
		}
	}
}

TEST_CASE(
	"inactive effects publish history outputs instead of forwarding them", "[render][gpu][inactive-effects]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	RenderCounterReader work(fixture.Render);
	InstallEffect(
		fixture.Render, "inactive-history-dof", "dof", Solid(), FocusDepth(), graph::ResourceLifetime::History
	);
	SceneTarget target{41, 31};
	View view;
	view.World = 1;
	view.Pipeline = core::Name("inactive-history-dof");
	view.Target = &target;
	OverlayImage overlay;
	const auto before = work[RenderCounter::IdentityCopyCommands];
	const auto frame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	CHECK(frame.Ran(core::Name("effect-pass")));
	CHECK(work[RenderCounter::IdentityCopyCommands] - before == 1);
	CHECK(
		fixture.Render.ResourceTexture(core::Name("effect-source"), view.Slot) !=
		fixture.Render.ResourceTexture(core::Name("effect-result"), view.Slot)
	);
	const auto source = Capture16(fixture.Render, core::Name("effect-source"), view.Slot, 41, 31);
	const auto output = Capture16(fixture.Render, core::Name("effect-result"), view.Slot, 41, 31);
	CHECK(Diff16(source, output, 41, 31) == 0);
}

TEST_CASE(
	"inspection preserves fixed lighting alias publication without adding unobserved copies",
	"[render][gpu][inactive-effects]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	RenderCounterReader work(fixture.Render);
	graph::RenderGraph pipeline;
	core::Name offender;
	REQUIRE(
		graph::Build(graph::DefaultWorldHdrDocument(), pipeline, offender) ==
		graph::PipelineDocumentStatus::Ok
	);
	REQUIRE(fixture.Render.SetPipeline(core::Name("inspected-lighting-alias"), pipeline));
	SceneTarget target{41, 31};
	View view;
	view.Pipeline = core::Name("inspected-lighting-alias");
	view.Target = &target;
	view.OverrideLighting = true;
	view.Lighting.EnvironmentState.Skybox = scene::SkyboxSource::Compute;
	OverlayImage overlay;
	fixture.Render.Inspect(core::Name("lit"));
	const auto copiesBefore = work[RenderCounter::IdentityCopyCommands];
	const auto copyBytesBefore = work[RenderCounter::IdentityCopyBytes];
	const auto inspected = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	const auto copyBytesAfter = work[RenderCounter::IdentityCopyBytes];
	REQUIRE(fixture.Render.ViewPassActivity(view.Slot).Sky);
	CHECK(inspected.Ran(core::Name("fog")));
	// Present and overlay copy one native BGRA image each; inspected fog adds its HDR publication.
	CHECK(copyBytesAfter - copyBytesBefore == 41 * 31 * (4 + 4 + 8));
	CHECK(work[RenderCounter::IdentityCopyCommands] - copiesBefore == 3);
	const auto sky = Capture16(fixture.Render, core::Name("sky-lit"), view.Slot, 41, 31);
	const auto lit = Capture16(fixture.Render, core::Name("lit"), view.Slot, 41, 31);
	CHECK(Diff16(sky, lit, 41, 31) == 0);

	fixture.Render.Inspect({});
	const auto unobservedCopiesBefore = work[RenderCounter::IdentityCopyCommands];
	const auto unobservedCopyBytesBefore = work[RenderCounter::IdentityCopyBytes];
	const auto unobserved = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	const auto unobservedCopyBytesAfter = work[RenderCounter::IdentityCopyBytes];
	CHECK_FALSE(unobserved.Ran(core::Name("fog")));
	// Without inspected fog, present and overlay still copy their two BGRA images.
	CHECK(unobservedCopyBytesAfter - unobservedCopyBytesBefore == 41 * 31 * (4 + 4));
	CHECK(work[RenderCounter::IdentityCopyCommands] - unobservedCopiesBefore == 2);
	CHECK(
		fixture.Render.ResourceTexture(core::Name("volume-lit"), view.Slot) ==
		fixture.Render.ResourceTexture(core::Name("sky-lit"), view.Slot)
	);
}

TEST_CASE("later fixed publication preserves an earlier identity image", "[render][gpu][inactive-effects]") {
	FixtureDevice fixture;
	fixture.Initialise();
	graph::PipelineDocument document;
	document.Record(
		{.Kind = graph::EditKind::AddResource,
		 .Name = core::Name("future-lit-image"),
		 .Resource = graph::ResourceKind::Colour,
		 .Format = graph::ResourceFormat::RGBA16F}
	);
	core::Name currentNode;
	std::vector<graph::Edit> fog;
	const auto basis = graph::FlatDocument(graph::DefaultPbrDocument());
	for (auto edit : basis.Edits()) {
		if (edit.Kind == graph::EditKind::AddNode) currentNode = edit.Name;
		if (currentNode == core::Name("fog")) {
			if (edit.Kind == graph::EditKind::Reads && edit.Key == core::Name("colour"))
				edit.Target = core::Name("future-lit-image");
			fog.push_back(std::move(edit));
			continue;
		}
		if (edit.Kind == graph::EditKind::AddNode && edit.Name == core::Name("mirror-overlay")) {
			Raster(document, "future-lit-source", "future-lit-image", R"(#version 450
layout(location=0) in vec2 inUv; layout(location=0) out vec4 outColour;
layout(set=2,binding=0) uniform sampler2D previousImage;
layout(set=3,binding=0,std140) uniform Pass { mat4 a; mat4 b; vec4 c; vec4 d; uvec4 e; } pass;
void main(){ float band=step(0.5,fract(inUv.x*7.0));
outColour=vec4(mix(vec3(0.05,0.2,1.5),vec3(1.8,0.18,0.04),band)+texture(previousImage,inUv).rgb,1.0); })");
			document.Record(
				{.Kind = graph::EditKind::Reads,
				 .Target = core::Name("sky-lit"),
				 .Key = core::Name("previous")}
			);
			for (const auto &fogEdit : fog)
				document.Record(fogEdit);
		}
		// With no authored environment input, sky is a pure identity publication.
		if (currentNode == core::Name("sky") && edit.Kind == graph::EditKind::Reads &&
			edit.Key == core::Name("environment"))
			continue;
		document.Record(std::move(edit));
	}
	graph::RenderGraph pipeline;
	core::Name offender;
	REQUIRE(graph::Build(document, pipeline, offender) == graph::PipelineDocumentStatus::Ok);
	const auto resource = [&](core::Name name) {
		for (uint32_t value = 1; value <= pipeline.ResourceCount(); ++value) {
			const graph::ResourceId id{value};
			if (pipeline.FindResourceDesc(id)->Name == name) return id;
		}
		return graph::ResourceId{};
	};
	const std::array observed{
		resource(core::Name("lit")), resource(core::Name("sky-lit")), resource(core::Name("future-lit-image"))
	};
	InstallBoundary(fixture.Render, pipeline, "future-fixed-publication", observed, graph::NodeScope::Frame);
	SceneTarget target{41, 31};
	View view;
	view.Pipeline = core::Name("future-fixed-publication");
	view.Target = &target;
	view.OverrideLighting = true;
	view.Lighting.FogColor = {};
	OverlayImage overlay;
	const auto frame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	CHECK(frame.Ran(core::Name("sky")));
	CHECK(frame.Ran(core::Name("fog")));
	const auto earlier = Capture16(fixture.Render, core::Name("sky-lit"), view.Slot, 41, 31);
	const auto published = Capture16(fixture.Render, core::Name("lit"), view.Slot, 41, 31);
	const auto source = Capture16(fixture.Render, core::Name("future-lit-image"), view.Slot, 41, 31);
	CHECK(Constant16(earlier, 41, 31, {0.f, 0.f, 0.f, 1.f}));
	CHECK(Diff16(published, source, 41, 31) == 0);
	CHECK(Diff16(earlier, published, 41, 31) > 1);
	CHECK(
		fixture.Render.ResourceTexture(core::Name("sky-lit"), view.Slot) !=
		fixture.Render.ResourceTexture(core::Name("lit"), view.Slot)
	);
}

TEST_CASE(
	"inactive lens scaling publishes an HDR nearest image without allocating scratch",
	"[render][gpu][inactive-effects]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	RenderCounterReader work(fixture.Render);
	InstallEffect(
		fixture.Render,
		"inactive-scaled-lenses",
		"shader-lenses",
		Solid(),
		FocusDepth(),
		graph::ResourceLifetime::Transient,
		false,
		2
	);
	SceneTarget target{40, 30};
	View view;
	view.World = 1;
	view.Pipeline = core::Name("inactive-scaled-lenses");
	view.Target = &target;
	OverlayImage overlay;
	const auto before = work[RenderCounter::IdentityBlitCommands];
	const auto frame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	REQUIRE(frame.Submitted);
	CHECK(frame.Ran(core::Name("effect-pass")));
	CHECK(work[RenderCounter::IdentityBlitCommands] - before == 1);
	CHECK_FALSE(fixture.Render.ViewPassActivity(view.Slot).ShaderLenses);
	CHECK(fixture.Render.ResourceTexture(core::Name("effect-scratch"), view.Slot) == nullptr);
	const auto extent = render::ResourceTextureExtent(fixture.Render, core::Name("effect-result"), view.Slot);
	CHECK(extent.DrawnWidth == 20);
	CHECK(extent.DrawnHeight == 15);
	const auto output = Capture16(fixture.Render, core::Name("effect-result"), view.Slot, 20, 15);
	// SDL owns the exact nearest footprint, including ties between texel centres.
	// Compare against a separate device blit instead of assuming one tie direction.
	auto *device = static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device);
	SDL_GPUTextureCreateInfo info{};
	info.type = SDL_GPU_TEXTURETYPE_2D;
	info.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
	info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
	info.width = 20;
	info.height = 15;
	info.layer_count_or_depth = 1;
	info.num_levels = 1;
	const auto release = [device](SDL_GPUTexture *texture) { SDL_ReleaseGPUTexture(device, texture); };
	std::unique_ptr<SDL_GPUTexture, decltype(release)> reference(
		SDL_CreateGPUTexture(device, &info), release
	);
	REQUIRE(reference);
	auto *command = SDL_AcquireGPUCommandBuffer(device);
	REQUIRE(command);
	SDL_GPUBlitInfo blit{};
	blit.source.texture =
		static_cast<SDL_GPUTexture *>(fixture.Render.ResourceTexture(core::Name("effect-source"), view.Slot));
	blit.source.w = 40;
	blit.source.h = 30;
	blit.destination.texture = reference.get();
	blit.destination.w = 20;
	blit.destination.h = 15;
	blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
	blit.filter = SDL_GPU_FILTER_NEAREST;
	blit.cycle = true;
	SDL_BlitGPUTexture(command, &blit);
	REQUIRE(SDL_SubmitGPUCommandBuffer(command));
	const auto expected = CaptureTexture(fixture.Render, reference.get(), 20, 15, 8);
	CHECK(Diff16(expected, output, 20, 15) == 0);
}

TEST_CASE(
	"forwarded HDR survives a later pooled write and view-local active inputs",
	"[render][gpu][inactive-effects]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	InstallEffect(
		fixture.Render,
		"forward-pooled-lifetime",
		"dof",
		Solid(),
		FocusDepth(),
		graph::ResourceLifetime::Transient,
		true
	);
	SceneTarget firstTarget{41, 31}, secondTarget{41, 31};
	std::array<View, 2> views;
	views[0].World = 1;
	views[0].Slot = 0;
	views[0].Target = &firstTarget;
	views[1].World = 2;
	views[1].Slot = 1;
	views[1].Target = &secondTarget;
	for (auto &view : views) {
		view.Pipeline = core::Name("forward-pooled-lifetime");
		view.OverrideLighting = true;
	}
	views[1].Lighting.DepthOfFieldIntensity = 1;
	OverlayImage overlay;
	REQUIRE(fixture.Render.Render(views, overlay, nullptr, false).Submitted);
	CHECK_FALSE(fixture.Render.ViewPassActivity(0).DepthOfField);
	CHECK(fixture.Render.ViewPassActivity(1).DepthOfField);
	CHECK(
		fixture.Render.ResourceTexture(core::Name("effect-result"), 0) ==
		fixture.Render.ResourceTexture(core::Name("effect-source"), 0)
	);
	CHECK(
		fixture.Render.ResourceTexture(core::Name("effect-result"), 1) !=
		fixture.Render.ResourceTexture(core::Name("effect-source"), 1)
	);
	const auto source = Capture16(fixture.Render, core::Name("effect-source"), 0, 41, 31);
	const auto output = Capture16(fixture.Render, core::Name("effect-result"), 0, 41, 31);
	const auto later = Capture16(fixture.Render, core::Name("later-blur"), 0, 41, 31);
	CHECK(Diff16(source, output, 41, 31) == 0);
	CHECK(Diff16(output, later, 41, 31) > 0);
}

TEST_CASE(
	"forwarded images publish only after successful submission and recover after refusal",
	"[render][gpu][inactive-effects]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	InstallEffect(fixture.Render, "forward-submit-refusal", "dof", Solid(), FocusDepth());
	SceneTarget target{41, 31};
	View view;
	view.World = 1;
	view.Pipeline = core::Name("forward-submit-refusal");
	view.Target = &target;
	OverlayImage overlay;
	scene::WorldLighting lighting;
	fixture.Render.SetLighting(lighting);
	REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Submitted);
	REQUIRE(fixture.Render.ViewPassActivity(view.Slot).Valid);
	CHECK_FALSE(fixture.Render.ViewPassActivity(view.Slot).DepthOfField);
	CHECK(
		fixture.Render.ResourceTexture(core::Name("effect-source"), view.Slot) ==
		fixture.Render.ResourceTexture(core::Name("effect-result"), view.Slot)
	);
	struct ResetFailure {
		~ResetFailure() {
			test_support::FrameBatchSubmitFailure.Disarm();
		}
	} reset;
	lighting.DepthOfFieldIntensity = 1;
	fixture.Render.SetLighting(lighting);
	test_support::FrameBatchSubmitFailure.Arm();
	CHECK_FALSE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Submitted);
	CHECK_FALSE(fixture.Render.ViewPassActivity(view.Slot).Valid);
	CHECK(fixture.Render.ResourceTexture(core::Name("effect-result"), view.Slot) == nullptr);
	test_support::FrameBatchSubmitFailure.Disarm();
	REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Submitted);
	CHECK(fixture.Render.ViewPassActivity(view.Slot).DepthOfField);
	CHECK(
		fixture.Render.ResourceTexture(core::Name("effect-source"), view.Slot) !=
		fixture.Render.ResourceTexture(core::Name("effect-result"), view.Slot)
	);
}

TEST_CASE("god rays stop at linear-depth occluders on Vulkan", "[render][gpu][god-rays]") {
	FixtureDevice clearFixture;
	clearFixture.Initialise();
	InstallEffect(clearFixture.Render, "god-rays-clear-gpu", "god-rays", BloomSource(), EmptyDepth());
	SceneTarget target{41, 31};
	View clearView;
	clearView.World = 1;
	clearView.Pipeline = core::Name("god-rays-clear-gpu");
	clearView.Target = &target;
	OverlayImage overlay;
	scene::WorldLighting lighting;
	lighting.Direction = {0.0f, 0.0f, 1.0f};
	lighting.GodRayThreshold = 0.5f;
	lighting.GodRayRadius = 48.0f;
	clearFixture.Render.SetLighting(lighting);
	const auto disabled = clearFixture.Render.Render(std::span(&clearView, 1), overlay, nullptr, false);
	const auto clearSource =
		Capture16(clearFixture.Render, core::Name("effect-source"), clearView.Slot, 41, 31);
	const auto copied = Capture16(clearFixture.Render, core::Name("effect-result"), clearView.Slot, 41, 31);
	CHECK(SameRgba16(clearSource, copied, 41, 31));
	lighting.GodRayIntensity = 2.0f;
	clearFixture.Render.SetLighting(lighting);
	const auto clearFrame = clearFixture.Render.Render(std::span(&clearView, 1), overlay, nullptr, false);
	CHECK(clearFrame.Ran(core::Name("effect-pass")));
	CHECK(clearFrame.DrawCalls == disabled.DrawCalls + 1);
	const auto unobscured =
		Capture16(clearFixture.Render, core::Name("effect-result"), clearView.Slot, 41, 31);
	CHECK(Diff16(clearSource, unobscured, 41, 31) > 1.0);

	lighting.GodRayIntensity = 0.0f;
	clearFixture.Render.SetLighting(lighting);
	const auto disabledAgain = clearFixture.Render.Render(std::span(&clearView, 1), overlay, nullptr, false);
	CHECK(disabledAgain.DrawCalls == disabled.DrawCalls);
	const auto copiedAgain =
		Capture16(clearFixture.Render, core::Name("effect-result"), clearView.Slot, 41, 31);
	CHECK(SameRgba16(clearSource, copiedAgain, 41, 31));
	lighting.GodRayIntensity = 2.0f;

	FixtureDevice blockedFixture;
	blockedFixture.Initialise();
	InstallEffect(
		blockedFixture.Render, "god-rays-blocked-gpu", "god-rays", BloomSource(), SunBlockerDepth()
	);
	View blockedView;
	blockedView.World = 1;
	blockedView.Pipeline = core::Name("god-rays-blocked-gpu");
	blockedView.Target = &target;
	blockedFixture.Render.SetLighting(lighting);
	blockedFixture.Render.Render(std::span(&blockedView, 1), overlay, nullptr, false);
	const auto blocked =
		Capture16(blockedFixture.Render, core::Name("effect-result"), blockedView.Slot, 41, 31);
	CHECK(Diff16(unobscured, blocked, 41, 31) > 1.0);
}

TEST_CASE(
	"god rays thin out evenly, keep the sky's hue and outlast the sun's exit", "[render][gpu][god-rays]"
) {
	constexpr uint32_t SIDE = 256;
	// Sky over the upper nine tenths of the picture and ground below them, further from the sun than
	// the shafts reach.
	const std::string sky = R"(#version 450
layout(location=0) in vec2 inUv; layout(location=0) out vec4 outColour;
layout(set=3,binding=0,std140) uniform Pass { mat4 a; mat4 b; vec4 c; vec4 d; uvec4 e; } pass;
void main(){ outColour=vec4(inUv.y<0.9?vec3(2.0,1.5,1.0):vec3(0.0),1.0); })";
	const std::string ground = R"(#version 450
layout(location=0) in vec2 inUv; layout(location=0) out vec4 outColour;
layout(set=3,binding=0,std140) uniform Pass { mat4 a; mat4 b; vec4 c; vec4 d; uvec4 e; } pass;
void main(){ outColour=vec4(inUv.y<0.9?0.0:1.0); })";
	FixtureDevice fixture;
	fixture.Initialise();
	InstallEffect(fixture.Render, "god-rays-shape-gpu", "god-rays", sky, ground);
	SceneTarget target{SIDE, SIDE};
	View view;
	view.World = 1;
	view.Pipeline = core::Name("god-rays-shape-gpu");
	view.Target = &target;
	OverlayImage overlay;
	scene::WorldLighting lighting;
	lighting.GodRayIntensity = 1.0f;
	lighting.GodRayThreshold = 1.0f;
	lighting.GodRayRadius = 96.0f;
	// The picture with the sun `degrees` to the left of its middle.
	const auto turned = [&](float degrees) {
		lighting.Direction = {std::sin(glm::radians(degrees)), 0.0f, std::cos(glm::radians(degrees))};
		fixture.Render.SetLighting(lighting);
		REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Submitted);
		return Capture16(fixture.Render, core::Name("effect-result"), view.Slot, SIDE, SIDE);
	};
	const auto texel = [](std::span<const std::byte> image, uint32_t x, uint32_t y) {
		const size_t row = (size_t(SIDE) * 8 + 255) / 256 * 256;
		std::array<uint16_t, 3> half{};
		std::memcpy(half.data(), image.data() + y * row + x * 8, sizeof(half));
		return glm::vec3(
			glm::unpackHalf1x16(half[0]), glm::unpackHalf1x16(half[1]), glm::unpackHalf1x16(half[2])
		);
	};

	const auto ahead = turned(0.0f);
	const uint32_t first = SIDE * 9 / 10 + 1;
	const glm::vec3 brightest = texel(ahead, SIDE / 2, first);
	REQUIRE(brightest.r > 0.1f);
	CHECK(std::abs(brightest.g / brightest.r - 0.75f) < 0.02f);
	CHECK(std::abs(brightest.b / brightest.r - 0.5f) < 0.02f);
	// Going away from the sky no row stands out from the one before it.
	float largest = 0.0f;
	for (uint32_t y = first; y + 1 < SIDE; ++y)
		largest = std::max(largest, texel(ahead, SIDE / 2, y).r - texel(ahead, SIDE / 2, y + 1).r);
	CHECK(largest < 0.1f * brightest.r);

	// The light on the ground while the eye turns away, until none is left.
	const auto lightAt = [&](float degrees) {
		const auto image = turned(degrees);
		double sum = 0.0;
		for (uint32_t y = first; y < SIDE; ++y)
			for (uint32_t x = 0; x < SIDE; ++x)
				sum += texel(image, x, y).r;
		return sum;
	};
	const double most = lightAt(0.0f);
	double before = most, jump = 0.0;
	for (float degrees = 1.0f; degrees <= 60.0f; degrees += 1.0f) {
		const double now = lightAt(degrees);
		jump = std::max(jump, std::abs(now - before));
		before = now;
	}
	CHECK(before == 0.0);
	CHECK(jump < 0.2 * most);
}

TEST_CASE(
	"empty built-in sky skips its draw and returns after provider transitions", "[render][gpu][empty-sky]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	RenderCounterReader work(fixture.Render);
	graph::RenderGraph pipeline;
	core::Name offender;
	REQUIRE(
		graph::Build(graph::DefaultWorldHdrDocument(), pipeline, offender) ==
		graph::PipelineDocumentStatus::Ok
	);
	REQUIRE(fixture.Render.SetPipeline(core::Name("empty-sky"), pipeline));
	SceneTarget target{41, 31};
	View view;
	view.World = 31;
	view.Pipeline = core::Name("empty-sky");
	view.Target = &target;
	view.OverrideLighting = true;
	view.Lighting.FogColor = {0.4f, 0.2f, 0.1f};
	OverlayImage overlay;
	const auto render = [&] { return fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false); };
	const auto skyImage = [&] { return Capture16(fixture.Render, core::Name("sky-lit"), view.Slot, 41, 31); };

	const auto blank = render();
	REQUIRE(blank.Submitted);
	CHECK_FALSE(blank.Ran(core::Name("sky")));
	CHECK_FALSE(fixture.Render.ViewPassActivity(view.Slot).Sky);
	CHECK(Constant16(skyImage(), 41, 31, {0.f, 0.f, 0.f, 1.f}));
	const auto black = skyImage();
	const auto copies = work[RenderCounter::IdentityEnvironmentCopyCommands];
	const auto cached = render();
	CHECK_FALSE(cached.Ran(core::Name("sky")));
	CHECK(work[RenderCounter::IdentityEnvironmentCopyCommands] == copies);
	fixture.Render.Inspect(core::Name("lit"));
	view.Lighting.FogColor = {0.45f, 0.2f, 0.1f};
	const auto inspected = render();
	CHECK(inspected.Ran(core::Name("sky")));
	fixture.Render.Inspect({});

	view.Lighting.EnvironmentState.Skybox = scene::SkyboxSource::Compute;
	const auto active = render();
	CHECK(active.Ran(core::Name("sky")));
	CHECK(fixture.Render.ViewPassActivity(view.Slot).Sky);
	CHECK(Diff16(skyImage(), black, 41, 31) > 1);

	view.Lighting.EnvironmentState.Skybox = scene::SkyboxSource::None;
	const auto disabled = render();
	CHECK_FALSE(disabled.Ran(core::Name("sky")));
	CHECK_FALSE(fixture.Render.ViewPassActivity(view.Slot).Sky);
	CHECK(Constant16(skyImage(), 41, 31, {0.f, 0.f, 0.f, 1.f}));

	scene::DrawInstance instance;
	instance.Source = 1;
	instance.Frame.Position = {0.f, 0.f, -5.f};
	instance.HalfExtent = {1.f, 1.f, 1.f};
	instance.Tint = {1.f, 1.f, 1.f};
	view.Instances = std::span(&instance, 1);
	const auto occupied = render();
	CHECK(occupied.Ran(core::Name("sky")));
	CHECK(fixture.Render.ViewPassActivity(view.Slot).Sky);
}

TEST_CASE("authored environment output keeps the sky draw", "[render][gpu][empty-sky]") {
	FixtureDevice fixture;
	fixture.Initialise();
	graph::PipelineDocument document;
	bool inserted = false;
	const auto baseDocument = graph::FlatDocument(graph::DefaultWorldHdrDocument());
	for (const auto &edit : baseDocument.Edits()) {
		if (!inserted && edit.Kind == graph::EditKind::AddNode && edit.Scope == graph::NodeScope::View) {
			document.Record(
				{.Kind = graph::EditKind::AddNode,
				 .Name = core::Name("authored-environment-write"),
				 .NodeKind = core::Name("dispatch"),
				 .Scope = graph::NodeScope::World}
			);
			document.Record(
				{.Kind = graph::EditKind::Writes,
				 .Target = core::Name("environment-clouds"),
				 .Key = core::Name("result")}
			);
			document.Record(
				{.Kind = graph::EditKind::Set, .Key = core::Name("source"), .Value = R"(#version 450
layout(local_size_x=8,local_size_y=8,local_size_z=1) in;
layout(set=1,binding=0,rgba16f) writeonly uniform image2D targetImage;
void main(){
    ivec2 pixel=ivec2(gl_GlobalInvocationID.xy);
    if(any(greaterThanEqual(pixel,imageSize(targetImage)))) return;
    imageStore(targetImage,pixel,vec4(0.7,0.2,0.1,1.0));
})"}
			);
			inserted = true;
		}
		document.Record(edit);
	}
	REQUIRE(inserted);
	graph::RenderGraph pipeline;
	core::Name offender;
	REQUIRE(graph::Build(document, pipeline, offender) == graph::PipelineDocumentStatus::Ok);
	REQUIRE(fixture.Render.SetPipeline(core::Name("authored-empty-sky"), pipeline));
	SceneTarget target{41, 31};
	View view;
	view.World = 32;
	view.Pipeline = core::Name("authored-empty-sky");
	view.Target = &target;
	view.OverrideLighting = true;
	OverlayImage overlay;
	const auto frame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	REQUIRE(frame.Submitted);
	CHECK(frame.Ran(core::Name("sky")));
	CHECK(fixture.Render.ViewPassActivity(view.Slot).Sky);
	CHECK_FALSE(Constant16(
		Capture16(fixture.Render, core::Name("sky-lit"), view.Slot, 41, 31), 41, 31, {0.f, 0.f, 0.f, 1.f}
	));
}

TEST_CASE("early Lit readers keep fog colour and capture baseline", "[render][gpu][empty-sky]") {
	const auto resource = [](const graph::RenderGraph &pipeline, core::Name name) {
		for (uint32_t value = 1; value <= pipeline.ResourceCount(); ++value) {
			const graph::ResourceId id{value};
			if (pipeline.FindResourceDesc(id)->Name == name) return id;
		}
		return graph::ResourceId{};
	};
	FixtureDevice baselineFixture;
	baselineFixture.Initialise();
	graph::RenderGraph baselinePipeline;
	core::Name offender;
	REQUIRE(
		graph::Build(graph::DefaultPbrDataCaptureDocument(), baselinePipeline, offender) ==
		graph::PipelineDocumentStatus::Ok
	);
	const std::array baselineOutputs{
		resource(baselinePipeline, core::Name("lighting-baseline")),
		resource(baselinePipeline, core::Name("sky-lit"))
	};
	REQUIRE(baselineOutputs[0].IsValid());
	REQUIRE(baselineOutputs[1].IsValid());
	InstallBoundary(
		baselineFixture.Render,
		baselinePipeline,
		"blank-sky-baseline",
		baselineOutputs,
		graph::NodeScope::Frame
	);
	SceneTarget target{41, 31};
	View baselineView;
	baselineView.World = 34;
	baselineView.Pipeline = core::Name("blank-sky-baseline");
	baselineView.Target = &target;
	baselineView.OverrideLighting = true;
	baselineView.Lighting.FogColor = {0.4f, 0.2f, 0.1f};
	OverlayImage overlay;
	const auto blank = baselineFixture.Render.Render(std::span(&baselineView, 1), overlay, nullptr, false);
	REQUIRE(blank.Submitted);
	CHECK_FALSE(blank.Ran(core::Name("sky")));
	const auto baseline =
		Capture32(baselineFixture.Render, core::Name("lighting-baseline"), baselineView.Slot, 41, 31);
	CHECK(Constant16(
		Capture16(baselineFixture.Render, core::Name("sky-lit"), baselineView.Slot, 41, 31),
		41,
		31,
		{0.f, 0.f, 0.f, 1.f}
	));

	graph::PipelineDocument document;
	document.Record(
		{.Kind = graph::EditKind::AddResource,
		 .Name = core::Name("early-lit"),
		 .Resource = graph::ResourceKind::Colour,
		 .Format = graph::ResourceFormat::RGBA16F}
	);
	bool inserted = false;
	const auto captureDocument = graph::FlatDocument(graph::DefaultPbrDataCaptureDocument());
	for (const auto &edit : captureDocument.Edits()) {
		if (edit.Kind == graph::EditKind::AddNode && edit.Name == core::Name("sky")) {
			document.Record(
				{.Kind = graph::EditKind::AddNode,
				 .Name = core::Name("early-lit-reader"),
				 .NodeKind = core::Name("blit"),
				 .Scope = graph::NodeScope::View}
			);
			document.Record(
				{.Kind = graph::EditKind::Reads, .Target = core::Name("lit"), .Key = core::Name("source")}
			);
			document.Record(
				{.Kind = graph::EditKind::Writes,
				 .Target = core::Name("early-lit"),
				 .Key = core::Name("colour")}
			);
			inserted = true;
		}
		document.Record(edit);
	}
	REQUIRE(inserted);
	FixtureDevice readerFixture;
	readerFixture.Initialise();
	graph::RenderGraph readerPipeline;
	REQUIRE(graph::Build(document, readerPipeline, offender) == graph::PipelineDocumentStatus::Ok);
	const std::array readerOutputs{
		resource(readerPipeline, core::Name("early-lit")),
		resource(readerPipeline, core::Name("lighting-baseline")),
		resource(readerPipeline, core::Name("sky-lit"))
	};
	for (const auto output : readerOutputs)
		REQUIRE(output.IsValid());
	InstallBoundary(
		readerFixture.Render, readerPipeline, "early-lit-reader", readerOutputs, graph::NodeScope::Frame
	);
	View readerView = baselineView;
	readerView.Pipeline = core::Name("early-lit-reader");
	const auto observed = readerFixture.Render.Render(std::span(&readerView, 1), overlay, nullptr, false);
	REQUIRE(observed.Submitted);
	CHECK(observed.Ran(core::Name("sky")));
	const auto earlyLit = Capture16(readerFixture.Render, core::Name("early-lit"), readerView.Slot, 41, 31);
	CHECK(MaxError16To32(earlyLit, baseline, 41, 31) <= 1e-4);
	CHECK(
		MaxError16To32(
			earlyLit,
			Capture32(readerFixture.Render, core::Name("lighting-baseline"), readerView.Slot, 41, 31),
			41,
			31
		) <= 1e-4
	);
	CHECK(
		Diff16(
			earlyLit, Capture16(readerFixture.Render, core::Name("sky-lit"), readerView.Slot, 41, 31), 41, 31
		) > 1
	);
}

TEST_CASE(
	"disabled environment stages preserve histories across provider transitions",
	"[render][gpu][inactive-environment]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	RenderCounterReader work(fixture.Render);
	graph::RenderGraph pipeline;
	const auto history = [&](const char *name) {
		return pipeline.AddResource(
			{.Name = core::Name(name),
			 .Kind = graph::ResourceKind::Storage,
			 .Format = graph::ResourceFormat::RGBA16F,
			 .Width = 32,
			 .Height = 16,
			 .Lifetime = graph::ResourceLifetime::History}
		);
	};
	const auto sky = history("environment-sky"), clouds = history("environment-clouds");
	REQUIRE(sky.IsValid());
	REQUIRE(clouds.IsValid());
	for (const auto &[name, reads, writes] : std::array{
			 std::tuple{"skybox-compute", std::vector<graph::ResourceId>{}, std::vector{sky}},
			 std::tuple{"clouds-compute", std::vector{sky}, std::vector{clouds}}
		 }) {
		graph::Node node;
		node.Name = core::Name(name);
		node.Kind = node.Name;
		node.Scope = graph::NodeScope::World;
		node.Reads = reads;
		node.Writes = writes;
		REQUIRE(pipeline.AddNode(std::move(node)).IsValid());
	}
	InstallBoundary(fixture.Render, pipeline, "inactive-environment", std::array{sky, clouds});
	SceneTarget target{32, 16};
	View view;
	view.World = 17;
	view.Pipeline = core::Name("inactive-environment");
	view.Target = &target;
	view.OverrideLighting = true;
	auto &environment = view.Lighting.EnvironmentState;
	OverlayImage overlay;
	const auto render = [&] { return fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false); };
	const auto skyImage = [&] {
		return Capture16(fixture.Render, core::Name("environment-sky"), view.Slot, 32, 16);
	};
	const auto cloudImage = [&] {
		return Capture16(fixture.Render, core::Name("environment-clouds"), view.Slot, 32, 16);
	};
	const auto copiesBefore = work[RenderCounter::IdentityEnvironmentCopyCommands];
	const auto clearBefore = work[RenderCounter::EmptyEnvironmentClears];
	CHECK(render().ComputeDispatches == 0);
	CHECK(work[RenderCounter::EmptyEnvironmentClears] - clearBefore == 1);
	const auto dark = skyImage();
	CHECK(Constant16(dark, 32, 16, {0.f, 0.f, 0.f, 1.f}));
	CHECK(Diff16(dark, cloudImage(), 32, 16) == 0);
	CHECK(work[RenderCounter::IdentityEnvironmentCopyCommands] - copiesBefore == 1);
	// An unchanged disabled provider keeps both completed outputs.
	const auto cachedCopies = work[RenderCounter::IdentityEnvironmentCopyCommands];
	const auto cachedClears = work[RenderCounter::EmptyEnvironmentClears];
	environment.CloudTime = 91;
	environment.SkyCompute.Zenith = {0.3f, 0.2f, 0.1f};
	CHECK(render().ComputeDispatches == 0);
	CHECK(work[RenderCounter::IdentityEnvironmentCopyCommands] == cachedCopies);
	CHECK(work[RenderCounter::EmptyEnvironmentClears] == cachedClears);
	// An atmosphere remains a live provider even without a selected skybox.
	environment.HasAtmosphere = true;
	CHECK(render().ComputeDispatches == 1);
	const auto atmosphereOnly = skyImage();
	environment.SkyCompute.Seed += 1;
	CHECK(render().ComputeDispatches == 0);
	CHECK(Diff16(atmosphereOnly, skyImage(), 32, 16) == 0);
	environment.HasAtmosphere = false;
	CHECK(render().ComputeDispatches == 0);
	CHECK(Constant16(skyImage(), 32, 16, {0.f, 0.f, 0.f, 1.f}));

	environment.Skybox = scene::SkyboxSource::Compute;
	CHECK(render().ComputeDispatches == 1);
	const auto activeSky = skyImage();
	CHECK(Diff16(activeSky, dark, 32, 16) > 1);
	CHECK(Diff16(activeSky, cloudImage(), 32, 16) == 0);
	// The procedural sky does not consume a disabled atmosphere's values.
	environment.Air.Colour = {0.9f, 0.1f, 0.3f};
	environment.Air.Glare = 4;
	CHECK(render().ComputeDispatches == 0);
	CHECK(Diff16(activeSky, skyImage(), 32, 16) == 0);
	CHECK(Diff16(activeSky, cloudImage(), 32, 16) == 0);
	// Enabling the edited provider must regenerate both outputs immediately.
	environment.HasAtmosphere = true;
	CHECK(render().ComputeDispatches == 1);
	const auto atmosphereSky = skyImage();
	CHECK(Diff16(activeSky, atmosphereSky, 32, 16) > 1);
	CHECK(Diff16(atmosphereSky, cloudImage(), 32, 16) == 0);
	environment.AirCompute.Rayleigh = 3;
	CHECK(render().ComputeDispatches == 0);
	CHECK(Diff16(atmosphereSky, skyImage(), 32, 16) == 0);
	environment.HasAtmosphere = false;
	CHECK(render().ComputeDispatches == 1);
	CHECK(Diff16(activeSky, skyImage(), 32, 16) == 0);
	environment.HasClouds = true;
	environment.CloudLayer.WindSpeed = 0;
	environment.CloudLayer.Cover = 1;
	environment.CloudLayer.Density = 1;
	CHECK(render().ComputeDispatches == 1);
	const auto activeClouds = cloudImage();
	CHECK(Diff16(activeSky, activeClouds, 32, 16) > 1);
	CHECK(render().ComputeDispatches == 0);

	environment.Skybox = scene::SkyboxSource::None;
	environment.HasClouds = false;
	CHECK(render().ComputeDispatches == 0);
	CHECK(Constant16(skyImage(), 32, 16, {0.f, 0.f, 0.f, 1.f}));
	CHECK(Constant16(cloudImage(), 32, 16, {0.f, 0.f, 0.f, 1.f}));
	environment.Skybox = scene::SkyboxSource::Compute;
	environment.HasClouds = true;
	CHECK(render().ComputeDispatches == 2);
	CHECK(Diff16(activeSky, skyImage(), 32, 16) == 0);
	CHECK(Diff16(activeClouds, cloudImage(), 32, 16) == 0);
}

TEST_CASE(
	"disabled clouds retain clamp and alpha semantics for authored input",
	"[render][gpu][inactive-environment]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	RenderCounterReader work(fixture.Render);
	graph::RenderGraph pipeline;
	const auto source = pipeline.AddResource(
		{.Name = core::Name("authored-sky"),
		 .Kind = graph::ResourceKind::Storage,
		 .Format = graph::ResourceFormat::RGBA16F}
	);
	const auto result = pipeline.AddResource(
		{.Name = core::Name("authored-cloud-result"),
		 .Kind = graph::ResourceKind::Storage,
		 .Format = graph::ResourceFormat::RGBA16F}
	);
	// A builtin producer proves an opaque sky, then the authored writer below
	// replaces those actual texels and must invalidate both proof and cache.
	graph::Node sky;
	sky.Name = core::Name("authored-sky-generator");
	sky.Kind = core::Name("skybox-compute");
	sky.Scope = graph::NodeScope::World;
	sky.Writes = {source};
	REQUIRE(pipeline.AddNode(std::move(sky)).IsValid());
	graph::Node authoredSky;
	authoredSky.Name = core::Name("authored-sky-pass");
	authoredSky.Kind = core::Name("dispatch");
	authoredSky.Scope = graph::NodeScope::World;
	authoredSky.Writes = {source};
	authoredSky.Parameters.push_back({core::Name("source"), R"(#version 450
layout(local_size_x=8,local_size_y=8,local_size_z=1) in;
layout(set=1,binding=0,rgba16f) writeonly uniform image2D targetImage;
void main(){
    ivec2 pixel=ivec2(gl_GlobalInvocationID.xy);
    if(any(greaterThanEqual(pixel,imageSize(targetImage)))) return;
    imageStore(targetImage,pixel,vec4(-2.0,4.0,0.5,0.25));
})"});
	REQUIRE(pipeline.AddNode(std::move(authoredSky)).IsValid());
	graph::Node clouds;
	clouds.Name = core::Name("authored-clouds");
	clouds.Kind = core::Name("clouds-compute");
	clouds.Scope = graph::NodeScope::World;
	clouds.Reads = {source};
	clouds.Writes = {result};
	REQUIRE(pipeline.AddNode(std::move(clouds)).IsValid());
	InstallBoundary(fixture.Render, pipeline, "authored-clouds", std::array{source, result});
	SceneTarget target{32, 16};
	View view;
	view.World = 18;
	view.Pipeline = core::Name("authored-clouds");
	view.Target = &target;
	OverlayImage overlay;
	const auto clearsBefore = work[RenderCounter::EmptyEnvironmentClears];
	CHECK(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).ComputeDispatches == 2);
	CHECK(work[RenderCounter::EmptyEnvironmentClears] - clearsBefore == 1);
	CHECK(Constant16(
		Capture16(fixture.Render, core::Name("authored-sky"), view.Slot, 32, 16),
		32,
		16,
		{-2.f, 4.f, 0.5f, 0.25f}
	));
	CHECK(Constant16(
		Capture16(fixture.Render, core::Name("authored-cloud-result"), view.Slot, 32, 16),
		32,
		16,
		{0.f, 4.f, 0.5f, 1.f}
	));
	const auto repeatedClears = work[RenderCounter::EmptyEnvironmentClears];
	CHECK(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).ComputeDispatches == 2);
	CHECK(work[RenderCounter::EmptyEnvironmentClears] - repeatedClears == 1);
	CHECK(Constant16(
		Capture16(fixture.Render, core::Name("authored-cloud-result"), view.Slot, 32, 16),
		32,
		16,
		{0.f, 4.f, 0.5f, 1.f}
	));
}

TEST_CASE(
	"output composition skips cleared UI but retains drawn and authored interfaces",
	"[render][gpu][inactive-output]"
) {
	for (const auto &[authoredInterface, copyOverlay] : std::array{
			 std::pair{false, false}, std::pair{true, false}, std::pair{false, true}, std::pair{true, true}
		 }) {
		CAPTURE(authoredInterface, copyOverlay);
		FixtureDevice fixture;
		fixture.Initialise();
		RenderCounterReader work(fixture.Render);
		graph::PipelineDocument document;
		for (const char *name :
			 {"output-authored-source",
			  "output-source",
			  "output-interface",
			  "output-unused-interface",
			  "output-composed",
			  "output-presented"})
			document.Record(
				{.Kind = graph::EditKind::AddResource,
				 .Name = core::Name(name),
				 .Resource = graph::ResourceKind::Colour,
				 .Format = graph::ResourceFormat::RGBA8_SRGB}
			);
		Raster(document, "output-source-pass", copyOverlay ? "output-authored-source" : "output-source");
		if (authoredInterface)
			Raster(document, "authored-interface-pass", "output-interface", R"(#version 450
layout(location=0) out vec4 colour;
void main(){ colour=vec4(0.25,0.0,0.0,0.5); })");
		if (copyOverlay) {
			// Convert authored raster colour once into the native presentation format;
			// the following overlay can then copy without another present node.
			document.Record(
				{.Kind = graph::EditKind::AddNode,
				 .Name = core::Name("output-colour-convert"),
				 .NodeKind = core::Name("present"),
				 .Scope = graph::NodeScope::Frame}
			);
			document.Record(
				{.Kind = graph::EditKind::Reads,
				 .Target = core::Name("output-authored-source"),
				 .Key = core::Name("source")}
			);
			document.Record(
				{.Kind = graph::EditKind::Writes,
				 .Target = core::Name("output-source"),
				 .Key = core::Name("colour")}
			);
		}
		document.Record(
			{.Kind = graph::EditKind::AddNode,
			 .Name = core::Name("output-interface-pass"),
			 .NodeKind = core::Name("interface"),
			 .Scope = graph::NodeScope::Frame}
		);
		document.Record(
			{.Kind = graph::EditKind::Writes,
			 .Target = core::Name(authoredInterface ? "output-unused-interface" : "output-interface"),
			 .Key = core::Name("colour")}
		);

		document.Record(
			{.Kind = graph::EditKind::AddNode,
			 .Name = core::Name("output-overlay-pass"),
			 .NodeKind = core::Name("overlay"),
			 .Scope = graph::NodeScope::Frame}
		);
		document.Record(
			{.Kind = graph::EditKind::Reads,
			 .Target = core::Name("output-source"),
			 .Key = core::Name("scene")}
		);
		document.Record(
			{.Kind = graph::EditKind::Reads,
			 .Target = core::Name("output-interface"),
			 .Key = core::Name("interface")}
		);
		document.Record(
			{.Kind = graph::EditKind::Writes,
			 .Target = core::Name("output-composed"),
			 .Key = core::Name("colour")}
		);
		if (!copyOverlay) {
			document.Record(
				{.Kind = graph::EditKind::AddNode,
				 .Name = core::Name("output-present-pass"),
				 .NodeKind = core::Name("present"),
				 .Scope = graph::NodeScope::Frame}
			);
			document.Record(
				{.Kind = graph::EditKind::Reads,
				 .Target = core::Name("output-composed"),
				 .Key = core::Name("source")}
			);
			document.Record(
				{.Kind = graph::EditKind::Writes,
				 .Target = core::Name("output-presented"),
				 .Key = core::Name("colour")}
			);
		}
		graph::RenderGraph pipeline;
		core::Name offender;
		REQUIRE(graph::Build(document, pipeline, offender) == graph::PipelineDocumentStatus::Ok);
		std::vector<graph::ResourceId> retained;
		for (uint32_t value = 1; value <= pipeline.ResourceCount(); ++value) {
			const graph::ResourceId resource{value};
			const auto name = pipeline.FindResourceDesc(resource)->Name;
			if (name == core::Name("output-source") || name == core::Name("output-interface") ||
				name == core::Name("output-composed") ||
				(!copyOverlay && name == core::Name("output-presented")))
				retained.push_back(resource);
		}
		const char *pipelineName = authoredInterface
									   ? (copyOverlay ? "authored-output-copy" : "authored-output-convert")
									   : (copyOverlay ? "inactive-output-copy" : "inactive-output-convert");
		InstallBoundary(fixture.Render, pipeline, pipelineName, retained, graph::NodeScope::Frame);
		SceneTarget target{41, 31};
		View view;
		view.World = 19;
		view.Pipeline = core::Name(pipelineName);
		view.Target = &target;
		OverlayImage overlay;
		const auto copiesBefore = work[RenderCounter::IdentityCopyCommands];
		const auto empty = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		const auto source = CaptureResource(
			fixture.Render, core::Name("output-source"), view.Slot, 41, 31, ImageFormat::Rgba8Unorm
		);
		const auto composed = CaptureResource(
			fixture.Render, core::Name("output-composed"), view.Slot, 41, 31, ImageFormat::Rgba8Unorm
		);
		CHECK(empty.DrawCalls == (authoredInterface ? 4 : 2));
		CHECK(work[RenderCounter::IdentityCopyCommands] - copiesBefore == 1);
		const auto changedPixels =
			copyOverlay ? Different(source, composed) : NativeConversionMismatch(source, composed);
		if (authoredInterface)
			CHECK(changedPixels > 1);
		else
			CHECK(changedPixels == 0);
		if (!copyOverlay)
			CHECK(
				Different(
					composed,
					CaptureResource(
						fixture.Render,
						core::Name("output-presented"),
						view.Slot,
						41,
						31,
						ImageFormat::Rgba8Unorm
					)
				) == 0
			);
		if (!authoredInterface) {
			SolidInterface interface(fixture.Render);
			CHECK(fixture.Render.Render(std::span(&view, 1), overlay, &interface, false).DrawCalls == 4);
			REQUIRE(interface.Records == 1);
			const auto withGui = CaptureResource(
				fixture.Render, core::Name("output-composed"), view.Slot, 41, 31, ImageFormat::Rgba8Unorm
			);
			CHECK((copyOverlay ? Different(source, withGui) : NativeConversionMismatch(source, withGui)) > 1);
			view.Damage.GameInterface = false;
			interface.Ready = false;
			CHECK(fixture.Render.Render(std::span(&view, 1), overlay, &interface, false).DrawCalls == 3);
			CHECK(interface.Records == 1);
			CHECK(
				Different(
					withGui,
					CaptureResource(
						fixture.Render,
						core::Name("output-composed"),
						view.Slot,
						41,
						31,
						ImageFormat::Rgba8Unorm
					)
				) == 0
			);
		}
	}
}

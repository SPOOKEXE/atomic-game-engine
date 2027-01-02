#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/Recursion.hpp>

#include <algorithm>
#include <initializer_list>
#include <limits>
#include <mutex>
#include <new>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace engine::graph {

	namespace {
		// The table, and the lock that lets a kind be registered from wherever a
		// module's registration function happens to run.
		//
		// **A mutex rather than a "call this first" rule**, matching
		// `ecs::Components`: registration happens during static setup and from
		// test fixtures, and a data race there is a corrupt table rather than a
		// diagnostic.
		struct Table {
			std::mutex Guard;

			// Sorted by `Kind`'s text, so `All` hands back a span rather than
			// building one per call. A menu asks every frame.
			std::vector<NodeKindSpec> Specs;

			// `Name::Id` to the position in `Specs`, rebuilt whenever the sort
			// moves anything. A linear scan would be fine at six kinds and
			// wrong at sixty.
			std::unordered_map<uint32_t, size_t> Index;
			uint64_t Revision = 0;
			bool RevisionExhausted = false;
			bool BuiltinsCanonical = false;
		};

		void Changed(Table &table) {
			table.BuiltinsCanonical = false;
			if (table.Revision == std::numeric_limits<uint64_t>::max()) {
				table.RevisionExhausted = true;
			} else {
				++table.Revision;
			}
		}

		Table &Kinds() {
			static Table table;
			return table;
		}

		void Reindex(Table &table) {
			for (size_t position = 0; position < table.Specs.size(); position++) {
				table.Index.at(table.Specs[position].Kind.Id()) = position;
			}
		}

		bool BuildDeclaration(NodeKindSpec &spec) {
			if (spec.Inputs.size() > NodeCatalogue::MAXIMUM_SCHEMA_PORTS ||
				spec.Outputs.size() > NodeCatalogue::MAXIMUM_SCHEMA_PORTS - spec.Inputs.size())
				return false;
			size_t identityBytes = 0;
			const auto countText = [&](std::string_view text) {
				if (text.size() > NodeCatalogue::MAXIMUM_SCHEMA_IDENTITY_BYTES - identityBytes) return false;
				identityBytes += text.size();
				return true;
			};
			if (!countText(spec.Kind.Text())) return false;
			for (const auto *side : {&spec.Inputs, &spec.Outputs})
				for (const auto &port : *side) {
					const auto type = ResourcePortType(port.Kind);
					if (type.empty() || !countText(port.Name.Text()) || !countText(type)) return false;
				}
			graphcore::NodeSchema declaration{.Id = std::string(spec.Kind.Text())};
			declaration.Ports.reserve(spec.Inputs.size() + spec.Outputs.size());
			for (const auto direction : {PortDirection::Input, PortDirection::Output}) {
				const auto &side = direction == PortDirection::Input ? spec.Inputs : spec.Outputs;
				for (const auto &port : side)
					declaration.Ports.push_back({
						.Id = std::string(port.Name.Text()),
						.ValueType = std::string(ResourcePortType(port.Kind)),
						.Direction = direction == PortDirection::Input ? graphcore::PortDirection::Input
																	   : graphcore::PortDirection::Output,
						.MaximumConnections = 1,
						// Missing render inputs remain authoring warnings, not compilation refusals.
						.Optional = true,
					});
			}
			const graphcore::Limits limits{
				.MaximumSchemas = 1,
				.MaximumPorts = NodeCatalogue::MAXIMUM_SCHEMA_PORTS,
				.MaximumIdentityBytes = NodeCatalogue::MAXIMUM_SCHEMA_IDENTITY_BYTES,
			};
			graphcore::Diagnostic diagnostic;
			if (graphcore::ValidateSchemas(std::span(&declaration, 1), limits, diagnostic) !=
				graphcore::CompileStatus::Ok)
				return false;
			spec.Declaration = std::move(declaration);
			return true;
		}
	}

	std::string_view ResourcePortType(ResourceKind kind) {
		switch (kind) {
		case ResourceKind::Colour:
			return "render.colour";
		case ResourceKind::Depth:
			return "render.depth";
		case ResourceKind::Texture:
			return "render.texture";
		case ResourceKind::Storage:
			return "render.storage";
		case ResourceKind::Buffer:
			return "render.buffer";
		case ResourceKind::Camera:
			return "render.camera";
		case ResourceKind::Entities:
			return "render.entities";
		}
		return {};
	}

	bool ResourceKindFromPortType(std::string_view type, ResourceKind &out) {
		for (const auto kind :
			 {ResourceKind::Colour,
			  ResourceKind::Depth,
			  ResourceKind::Texture,
			  ResourceKind::Storage,
			  ResourceKind::Buffer,
			  ResourceKind::Camera,
			  ResourceKind::Entities})
			if (type == ResourcePortType(kind)) {
				out = kind;
				return true;
			}
		return false;
	}

	const graphcore::PortSchema *NodeKindSpec::DeclaredPort(PortDirection direction, size_t index) const {
		if (direction != PortDirection::Input && direction != PortDirection::Output) return nullptr;
		const auto sharedDirection = direction == PortDirection::Input ? graphcore::PortDirection::Input
																	   : graphcore::PortDirection::Output;
		for (const auto &port : Declaration.Ports)
			if (port.Direction == sharedDirection && index-- == 0) return &port;
		return nullptr;
	}

	const graphcore::PortSchema *
	NodeKindSpec::DeclaredPort(PortDirection direction, std::string_view name) const {
		if (direction != PortDirection::Input && direction != PortDirection::Output) return nullptr;
		const auto sharedDirection = direction == PortDirection::Input ? graphcore::PortDirection::Input
																	   : graphcore::PortDirection::Output;
		for (const auto &port : Declaration.Ports)
			if (port.Direction == sharedDirection && port.Id == name) return &port;
		return nullptr;
	}

	const char *Describe(NodeCategory category) {
		switch (category) {
		case NodeCategory::Draw:
			return "draw";
		case NodeCategory::Composite:
			return "composite";
		case NodeCategory::Interface:
			return "interface";
		case NodeCategory::Output:
			return "output";
		}
		return "?";
	}

	bool PortsCompatible(ResourceKind from, ResourceKind to) {
		if (from == to) {
			return true;
		}

		// The one narrowing rule, and the whole of it: **something that was
		// written may be sampled.** A shadow map is a `Depth` a pass wrote and
		// every lit pass samples; a mirror is a `Colour` in the same position;
		// a compute shader's `Storage` output is exactly the same relationship,
		// and leaving it out made every compute node in the catalogue an island
		// - `engine.graph.pipelinecatalogue`'s "every output can land
		// somewhere" is what found it.
		return to == ResourceKind::Texture &&
			   (from == ResourceKind::Colour || from == ResourceKind::Depth || from == ResourceKind::Storage);
	}

	std::string_view WhyIncompatible(ResourceKind from, ResourceKind to) {
		if (PortsCompatible(from, to)) {
			return {};
		}

		// **Named in the direction the author is dragging.** "a depth buffer is
		// not a colour attachment" reads as a fact about the world; "cannot
		// connect depth to colour" reads as a fact about the tool, and only one
		// of those tells somebody what to do instead.
		if (from == ResourceKind::Texture) {
			return "a sampled texture is not something a pass can render into";
		}
		if (from == ResourceKind::Depth && to == ResourceKind::Colour) {
			return "a depth buffer is not a colour attachment";
		}
		if (from == ResourceKind::Colour && to == ResourceKind::Depth) {
			return "a colour attachment is not a depth buffer";
		}
		return "these two slots hold different sorts of resource";
	}

	bool IsLossy(ResourceFormat from, ResourceFormat to) {
		if (from == to) {
			return false;
		}

		// **A block-compressed destination is always lossy**, and there is no
		// such thing as a block-compressed render target - so this is really a
		// statement that nothing should be declaring one as an output.
		if (IsBlockCompressed(to)) {
			return true;
		}

		return BitsPerPixel(to) < BitsPerPixel(from) || ChannelCount(to) < ChannelCount(from);
	}

	std::string_view WhatIsLost(ResourceFormat from, ResourceFormat to) {
		if (!IsLossy(from, to)) {
			return {};
		}
		if (ChannelCount(to) < ChannelCount(from)) {
			return "channels are dropped - what the writer put in them is gone";
		}
		return "precision is dropped - an HDR range lands in fewer bits than it needs";
	}

	namespace {
		bool Named(core::Name kind, std::initializer_list<std::string_view> names) {
			return std::find(names.begin(), names.end(), kind.Text()) != names.end();
		}

		ParameterSpec TextParam(const char *name, const char *label, const char *fallback) {
			return ParameterSpec{
				.Name = core::Name(name),
				.Label = label,
				.Widget = ParameterWidget::Text,
				.Default = fallback,
				.Options = {},
			};
		}

		ParameterSpec NumberParam(
			const char *name, const char *label, const char *fallback, double minimum, double maximum
		) {
			return ParameterSpec{
				.Name = core::Name(name),
				.Label = label,
				.Widget = ParameterWidget::Number,
				.Default = fallback,
				.Options = {},
				.Minimum = minimum,
				.Maximum = maximum,
				.HasRange = true,
			};
		}

		ParameterSpec SelectParam(
			const char *name,
			const char *label,
			const char *fallback,
			std::initializer_list<const char *> options
		) {
			ParameterSpec spec{
				.Name = core::Name(name),
				.Label = label,
				.Widget = ParameterWidget::Select,
				.Default = fallback,
				.Options = {},
			};
			for (const char *option : options) {
				spec.Options.emplace_back(option);
			}
			return spec;
		}

		ExecutionQueue QueueFor(const NodeKindSpec &spec) {
			if (Named(spec.Kind, {"viewer", "capture", "output-image", "blit"})) {
				return ExecutionQueue::Transfer;
			}
			if (Named(
					spec.Kind,
					{"world",
					 "camera",
					 "entities",
					 "cull-frustum",
					 "cull-distance",
					 "filter-tag",
					 "order-draw"}
				)) {
				return ExecutionQueue::Cpu;
			}
			if (Named(
					spec.Kind,
					{"hzb",
					 "select-lod",
					 "skybox-compute",
					 "clouds-compute",
					 "weather-field",
					 "weather-summary",
					 "weather-integrate",
					 "weather-reconstruct",
					 "weather-shadow-map",
					 "tessellate",
					 "global-illumination",
					 "raytrace",
					 "pathtrace",
					 "reference-trace",
					 "dispatch"}
				)) {
				return ExecutionQueue::Compute;
			}
			return ExecutionQueue::Graphics;
		}

		// The `recursion.<source>.*` settings of a kind that takes pictures of inner
		// views (`Recursion.hpp`).
		void AddRecursionParameters(NodeKindSpec &spec) {
			for (const RecursionSource source : RecursionSourcesOf(spec.Kind)) {
				std::string title = Describe(source);
				title.front() = static_cast<char>(title.front() - 'a' + 'A');
				const auto number = [&](const char *part,
										const char *label,
										const char *fallback,
										double least,
										double most) {
					spec.Params.push_back(NumberParam(
						RecursionSettingName(source, part).c_str(),
						(title + label).c_str(),
						fallback,
						least,
						most
					));
				};
				if (const uint32_t deepest = MAX_RECURSION_DEPTH[static_cast<size_t>(source)]; deepest != 0)
					number("depth", " depth", "0", 0.0, deepest);
				number("budget", " budget, megapixels", "0", 0.0, 1000.0);
				number("scale", " scale per level", "1", LEAST_RECURSION_SCALE, 1.0);
				if (TakesRecursionGraph(source))
					spec.Params.push_back(TextParam(
						RecursionSettingName(source, "graph").c_str(), (title + " frame").c_str(), ""
					));
			}
		}

		void AddParameters(NodeKindSpec &spec) {
			AddRecursionParameters(spec);
			if (spec.Kind == core::Name("camera")) {
				// `scene::SnapToPixels`.
				spec.Params.push_back(SelectParam("snap", "Snap to pixels", "no", {"no", "yes"}));
			}
			if (spec.Kind == core::Name("order-draw")) {
				spec.Params.push_back(SelectParam("sort", "Blended order", "depth", {"depth", "y"}));
			}
			if (spec.Kind == core::Name("cull-frustum")) {
				spec.Params.push_back(
					SelectParam("culling", "Culling", "inherit", {"inherit", "none", "frustum", "occlusion"})
				);
				spec.Params.push_back(NumberParam("smallest", "Smallest pixels", "0.6", 0.0, 64.0));
			}
			if (spec.Kind == core::Name("cull-distance")) {
				spec.Params.push_back(TextParam("radius", "Radius", "0"));
			}
			if (spec.Kind == core::Name("filter-tag")) {
				spec.Params.push_back(TextParam("mask", "Tag mask", "0"));
			}
			if (spec.Kind == core::Name("tessellate")) {
				spec.Params.push_back(NumberParam("target-pixels", "Target edge pixels", "12", 1.0, 128.0));
				spec.Params.push_back(NumberParam("max-subdivisions", "Max subdivisions", "4", 1.0, 8.0));
			}
			if (spec.Kind == core::Name("global-illumination")) {
				spec.Params.push_back(NumberParam("rays-per-pixel", "Rays per pixel", "1", 1.0, 64.0));
				spec.Params.push_back(NumberParam("max-distance", "Max distance", "24", 0.1, 10'000.0));
			}
			if (spec.Kind == core::Name("raytrace")) {
				spec.Params.push_back(NumberParam("steps", "March steps", "32", 1.0, 512.0));
				spec.Params.push_back(NumberParam("max-distance", "Max distance", "100", 0.1, 100'000.0));
				spec.Params.push_back(NumberParam("thickness", "Depth thickness", "0.1", 0.001, 100.0));
			}
			if (spec.Kind == core::Name("pathtrace")) {
				spec.Params.push_back(
					NumberParam("samples-per-frame", "Samples per frame", "1", 1.0, 4096.0)
				);
				spec.Params.push_back(NumberParam("max-bounces", "Max bounces", "3", 1.0, 64.0));
			}
			if (spec.Kind == core::Name("reference-trace")) {
				// The ranges and defaults of `render::ReferenceSettings`.
				spec.Params.push_back(NumberParam("samples-per-frame", "Samples per frame", "1", 1.0, 64.0));
				spec.Params.push_back(NumberParam("max-bounces", "Max bounces", "8", 0.0, 32.0));
				spec.Params.push_back(NumberParam("seed", "Seed", "0", 0.0, 4'294'967'295.0));
				spec.Params.push_back(NumberParam("noise-target", "Noise target", "0.02", 0.0, 1.0));
				spec.Params.push_back(
					NumberParam("sample-target", "Sample target", "4096", 1.0, 1'048'576.0)
				);
				spec.Params.push_back(
					NumberParam("most-milliseconds", "Most milliseconds a frame", "4", 0.001, 15.0)
				);
			}
			if (spec.Kind == core::Name("ray-trace")) {
				// The ranges and defaults of `render::RayLightingSettings`.
				const std::initializer_list<const char *> sizes{"off", "full", "half", "quarter"};
				spec.Params.push_back(SelectParam("shadows", "Sun shadows", "full", sizes));
				spec.Params.push_back(NumberParam("shadow-rays", "Shadow rays", "1", 1.0, 16.0));
				spec.Params.push_back(SelectParam("indirect", "Indirect light", "half", sizes));
				spec.Params.push_back(
					SelectParam("indirect-kind", "Indirect kind", "bounce", {"occlusion", "bounce"})
				);
				spec.Params.push_back(NumberParam("indirect-rays", "Indirect rays", "1", 1.0, 16.0));
				spec.Params.push_back(NumberParam("bounces", "Bounces", "1", 1.0, 8.0));
				spec.Params.push_back(NumberParam(
					"bounce-steps", "Most tree nodes a bounced path reads, 0 for all", "0", 0.0, 65'536.0
				));
				spec.Params.push_back(
					NumberParam("occlusion-distance", "Occlusion distance", "3", 0.01, 1000.0)
				);
				spec.Params.push_back(SelectParam("reflections", "Reflections", "half", sizes));
				spec.Params.push_back(NumberParam("reflection-rays", "Reflection rays", "1", 1.0, 16.0));
				spec.Params.push_back(
					NumberParam("reflection-roughness", "Roughest reflection", "0.6", 0.1, 1.0)
				);
			}
			if (spec.Kind == core::Name("path-trace")) {
				spec.Params.push_back(
					SelectParam("scale", "Traced size", "full", {"full", "half", "quarter"})
				);
				spec.Params.push_back(NumberParam("rays", "Paths a pixel", "1", 1.0, 64.0));
				spec.Params.push_back(NumberParam("bounces", "Bounces", "3", 1.0, 16.0));
			}
			if (Named(spec.Kind, {"ray-trace", "path-trace"})) {
				spec.Params.push_back(
					SelectParam("refraction", "Glass", "full", {"off", "full", "half", "quarter"})
				);
				spec.Params.push_back(SelectParam("light-cache", "Keep light by place", "on", {"on", "off"}));
				spec.Params.push_back(NumberParam("refraction-rays", "Glass rays", "1", 1.0, 16.0));
				spec.Params.push_back(NumberParam("sun-size", "Sun size in degrees", "0.53", 0.0, 45.0));
				spec.Params.push_back(
					NumberParam("distance", "Traced distance, 0 for all", "0", 0.0, 100'000.0)
				);
				spec.Params.push_back(NumberParam(
					"rest-distance", "Every other pixel rests past, 0 for never", "100", 0.0, 100'000.0
				));
				spec.Params.push_back(NumberParam("far-detail", "Detail of far things", "1", 0.1, 1000.0));
				spec.Params.push_back(
					NumberParam("most-triangles", "Most triangles held", "1048576", 65'536.0, 4'194'304.0)
				);
				spec.Params.push_back(NumberParam("brightest-ray", "Brightest ray", "32", 0.1, 65'000.0));
				spec.Params.push_back(NumberParam("history", "Frames averaged", "32", 1.0, 256.0));
				spec.Params.push_back(NumberParam("blur", "Blur passes", "5", 1.0, 6.0));
				spec.Params.push_back(NumberParam("seed", "Seed", "0", 0.0, 4'294'967'295.0));
			}
			if (spec.Kind == core::Name("upscale")) {
				spec.Params.push_back(SelectParam(
					"method", "Method", "temporal", {"none", "temporal", "fsr1", "fsr2", "neural"}
				));
				spec.Params.push_back(
					NumberParam("scale", "Drawn part of each side", "0.667", MINIMUM_VIEW_SCALE, 1.0)
				);
				spec.Params.push_back(NumberParam("sharpness", "Sharpness", "0.2", 0.0, 1.0));
			}
			if (spec.Kind == core::Name("exposure-grade")) {
				spec.Params.push_back(NumberParam("exposure", "Exposure stops", "0", -16.0, 16.0));
				spec.Params.push_back(NumberParam("contrast", "Contrast", "1", 0.0, 4.0));
				spec.Params.push_back(NumberParam("pivot", "Contrast pivot", "0.18", 0.0, 4.0));
				spec.Params.push_back(NumberParam("gamma", "Gamma", "1", 0.01, 8.0));
			}
			if (spec.Kind == core::Name("hsv")) {
				spec.Params.push_back(NumberParam("hue", "Hue degrees", "0", -360.0, 360.0));
				spec.Params.push_back(NumberParam("saturation", "Saturation", "1", 0.0, 4.0));
				spec.Params.push_back(NumberParam("value", "Value", "1", 0.0, 16.0));
				spec.Params.push_back(NumberParam("factor", "Factor", "1", 0.0, 1.0));
			}
			if (spec.Kind == core::Name("mix")) {
				spec.Params.push_back(SelectParam(
					"operation",
					"Operation",
					"alpha-over",
					{"mix", "add", "multiply", "screen", "overlay", "subtract", "difference", "alpha-over"}
				));
				spec.Params.push_back(NumberParam("factor", "Factor", "1", 0.0, 1.0));
				spec.Params.push_back(SelectParam("clamp", "Clamp", "none", {"none", "zero", "unit"}));
			}
			if (spec.Kind == core::Name("transform-crop")) {
				spec.Params.push_back(NumberParam("scale-x", "Scale X", "1", 0.01, 100.0));
				spec.Params.push_back(NumberParam("scale-y", "Scale Y", "1", 0.01, 100.0));
				spec.Params.push_back(NumberParam("translate-x", "Translate X", "0", -10.0, 10.0));
				spec.Params.push_back(NumberParam("translate-y", "Translate Y", "0", -10.0, 10.0));
				spec.Params.push_back(NumberParam("rotation", "Rotation degrees", "0", -360.0, 360.0));
				spec.Params.push_back(NumberParam("crop-left", "Crop left", "0", 0.0, 1.0));
				spec.Params.push_back(NumberParam("crop-top", "Crop top", "0", 0.0, 1.0));
				spec.Params.push_back(NumberParam("crop-right", "Crop right", "1", 0.0, 1.0));
				spec.Params.push_back(NumberParam("crop-bottom", "Crop bottom", "1", 0.0, 1.0));
				spec.Params.push_back(SelectParam(
					"extend", "Outside image", "transparent", {"transparent", "clamp", "repeat", "mirror"}
				));
			}
			if (spec.Kind == core::Name("blur")) {
				spec.Params.push_back(SelectParam("kernel", "Kernel", "gaussian", {"gaussian", "box"}));
				spec.Params.push_back(NumberParam("radius", "Radius pixels", "4", 0.0, 32.0));
				spec.Params.push_back(NumberParam("sigma", "Gaussian sigma", "2", 0.01, 32.0));
				spec.Params.push_back(NumberParam("angle", "Direction degrees", "0", -360.0, 360.0));
			}
			if (spec.Kind == core::Name("pack-channels")) {
				for (const auto &[name, label] : std::initializer_list<std::pair<const char *, const char *>>{
						 {"r-component", "R component"},
						 {"g-component", "G component"},
						 {"b-component", "B component"},
						 {"a-component", "A component"},
					 })
					spec.Params.push_back(NumberParam(name, label, "0", 0.0, 3.0));
			}
			if (Named(spec.Kind, {"raster", "dispatch"})) {
				spec.Params.push_back(TextParam("shader", "Shader", ""));
				spec.Params.push_back(TextParam("source", "GLSL source", ""));
				spec.Params.push_back(
					SelectParam("attachment", "Visual attachment", "none", {"none", "visual"})
				);
			}
			if (spec.Kind == core::Name("raster")) {
				spec.Params.push_back(SelectParam("load", "Load", "clear", {"clear", "load"}));
			}
			if (Named(
					spec.Kind, {"dispatch", "tessellate", "global-illumination", "raytrace", "pathtrace"}
				)) {
				spec.Params.push_back(
					SelectParam("dispatch.mode", "Dispatch", "target", {"target", "groups"})
				);
				spec.Params.push_back(SelectParam("uniforms", "Uniforms", "view", {"none", "view"}));
				spec.Params.push_back(
					SelectParam("instances", "Instance rows", "none", {"none", "resident"})
				);
				for (const auto &[name, label, fallback] :
					 std::initializer_list<std::tuple<const char *, const char *, const char *>>{
						 {"local.x", "Threads X", "8"},
						 {"local.y", "Threads Y", "8"},
						 {"local.z", "Threads Z", "1"},
						 {"dispatch.x", "Groups X", "1"},
						 {"dispatch.y", "Groups Y", "1"},
						 {"dispatch.z", "Groups Z", "1"},
					 }) {
					spec.Params.push_back(NumberParam(name, label, fallback, 1.0, 65'535.0));
				}
			}
			if (Named(spec.Kind, {"viewer", "capture"})) {
				spec.Params.push_back(NumberParam("view", "Viewport slot", "0", 0.0, 65'535.0));
			}
			if (spec.Kind == core::Name("authored-passes")) {
				spec.Params.push_back(SelectParam("stage", "Stage", "lighting", {"lighting", "transparent"}));
			}
			if (spec.Kind == core::Name("depth-compose")) {
				spec.Params.push_back(SelectParam(
					"mode", "Foreground mode", "opaque", {"opaque", "transparent", "premultiplied"}
				));
			}
			if (spec.Kind == core::Name("eye-image")) {
				spec.Params.push_back(SelectParam(
					"layer",
					"Image layer",
					"base",
					{"base", "transparent-0", "transparent-1", "spatial-overlay"}
				));
				spec.Params.push_back(SelectParam(
					"scope", "Capture scope", "complete-world", {"complete-world", "opaque-lighting"}
				));
				spec.Params.push_back(
					SelectParam("projection", "Capture projection", "eye", {"eye", "seam"})
				);
			}
			if (spec.Kind == core::Name("depth-linearise"))
				spec.Params.push_back(SelectParam("background", "Background depth", "far", {"far", "zero"}));
			if (spec.Kind == core::Name("capture")) {
				spec.Params.push_back(TextParam("path", "BMP path", ""));
				spec.Params.push_back(
					SelectParam("capture.mode", "Capture", "once", {"once", "every-frame"})
				);
			}
			if (spec.Kind == core::Name("blit")) {
				spec.Params.push_back(SelectParam(
					"format",
					"Target format",
					"RGBA16F",
					{"R8",
					 "RG8",
					 "RGBA8",
					 "RGBA8_SRGB",
					 "RGB10A2",
					 "RG11B10F",
					 "R16F",
					 "RG16F",
					 "RGBA16F",
					 "RGBA32F",
					 "R32F",
					 "RG32F"}
				));
			}
		}

		// What each output's pixels hold, where its format alone does not say.
		//
		// The default reads the port's own format: floats run past one, the rest
		// stay inside zero to one, a full-width fourth channel is used and the two
		// bits of `RGB10A2` are a flag. A row here corrects that from the shader
		// that writes the output and the passes that read it.
		void AddOutputValues(NodeKindSpec &spec) {
			struct Row {
				const char *Kind;
				const char *Port;
				AlphaUse Alpha;
				ValueRange Range;
			};
			using A = AlphaUse;
			using R = ValueRange;
			static constexpr Row ROWS[] = {
				// The opaque scene in HDR. Every pass carries the alpha along and none
				// reads it: the blended passes use their own source alpha.
				{"deferred-lighting", "colour", A::Unused, R::Positive},
				{"bounced-light", "colour", A::Unused, R::Positive},
				{"screen-space-reflections", "colour", A::Unused, R::Positive},
				{"authored-passes", "colour", A::Unused, R::Positive},
				{"water-surface", "colour", A::Unused, R::Positive},
				{"water-underwater", "colour", A::Unused, R::Positive},
				{"sky", "colour", A::Unused, R::Positive},
				{"fog", "colour", A::Unused, R::Positive},
				{"particles", "colour", A::Unused, R::Positive},
				{"mirror-overlay", "colour", A::Unused, R::Positive},
				{"transparent", "colour", A::Unused, R::Positive},
				{"highlights", "colour", A::Unused, R::Positive},
				{"wormholes", "colour", A::Unused, R::Positive},
				{"shader-lenses", "colour", A::Unused, R::Positive},
				{"shader-lenses", "scratch", A::Unused, R::Positive},
				{"dof", "colour", A::Unused, R::Positive},
				{"god-rays", "colour", A::Unused, R::Positive},
				{"motion-blur", "colour", A::Unused, R::Positive},
				{"upscale", "colour", A::Unused, R::Positive},
				{"path-trace", "colour", A::Unused, R::Positive},
				{"path-trace", "glass", A::Full, R::Positive},
				{"ray-trace", "glass", A::Full, R::Positive},
				{"bloom", "bloom", A::Unused, R::Positive},
				// The same scene after the tone map.
				{"tonemap", "colour", A::Unused, R::Unit},
				{"forward", "colour", A::Unused, R::Unit},
				{"last-frame", "image", A::Unused, R::Unit},
				{"taa", "colour", A::Unused, R::Unit},
				{"taa", "history", A::Unused, R::Unit},
				{"fxaa", "colour", A::Unused, R::Unit},
				{"smaa-resolve", "colour", A::Unused, R::Unit},
				{"sharpen", "colour", A::Unused, R::Unit},
				{"grade", "colour", A::Unused, R::Unit},
				{"present", "image", A::Unused, R::Unit},
				{"adornments", "colour", A::Unused, R::Unit},
				{"overlay", "image", A::Unused, R::Unit},
				// Signed values.
				{"gbuffer", "mesh-uv", A::Unused, R::Signed},
				{"terrain", "mesh-uv", A::Unused, R::Signed},
				{"foliage", "mesh-uv", A::Unused, R::Signed},
				{"impostors", "mesh-uv", A::Unused, R::Signed},
				{"particle-meshes", "mesh-uv", A::Unused, R::Signed},
				{"velocity", "velocity", A::Unused, R::Signed},
				{"water-motion", "velocity", A::Unused, R::Signed},
				{"camera-motion", "velocity", A::Unused, R::Signed},
				{"mix", "colour", A::Full, R::Signed},
				// The author writes the shader or the constant, so nothing is ruled out.
				{"raster", "colour", A::Unused, R::Unit},
				{"dispatch", "result", A::Unused, R::Unit},
				{"clear", "target", A::Unused, R::Unit},
			};
			for (PortSpec &output : spec.Outputs) {
				Precision own{};
				const bool unorm =
					PrecisionOf(output.Format, own) &&
					(own == Precision::UNorm8 || own == Precision::UNorm10 || own == Precision::UNorm16);
				output.Range = unorm ? ValueRange::Unit : ValueRange::Positive;
				output.Alpha = own == Precision::UNorm10 ? AlphaUse::Flag
							   : HasAlpha(output.Format) ? AlphaUse::Full
														 : AlphaUse::Unused;
				for (const Row &row : ROWS)
					if (spec.Kind == core::Name(row.Kind) && output.Name == core::Name(row.Port)) {
						output.Alpha = row.Alpha;
						output.Range = row.Range;
					}
				// Every built-in storage image has its format spelled in the shader,
				// the weather history images hold copies of two of them, a packed plane
				// is read back as four float32 values, `blit` has its own `format`, and
				// the last frame is a copy of what the view showed.
				output.FixedFormat =
					(output.Kind == ResourceKind::Storage && spec.Kind != core::Name("dispatch")) ||
					Named(spec.Kind, {"weather-history", "pack-channels", "blit", "last-frame"});
			}
		}

		// Replaces the generated precision settings with ones that match the outputs.
		void AddPrecisionParameters(NodeKindSpec &spec) {
			std::erase_if(spec.Params, [](const ParameterSpec &parameter) {
				const std::string_view name = parameter.Name.Text();
				return name == PRECISION_SETTING || name.starts_with(PRECISION_PORT_SETTING);
			});
			const auto select = [](std::string name, std::string label, const std::vector<Precision> &legal) {
				ParameterSpec parameter;
				parameter.Name = core::Name(name);
				parameter.Label = std::move(label);
				parameter.Widget = ParameterWidget::Select;
				parameter.Default = PRECISION_AUTO;
				parameter.Options.emplace_back(PRECISION_AUTO);
				for (const Precision word : legal)
					parameter.Options.emplace_back(Describe(word));
				return parameter;
			};
			std::vector<ParameterSpec> perPort;
			std::vector<Precision> any;
			for (const PortSpec &output : spec.Outputs) {
				const std::vector<Precision> legal = LegalPrecisions(output);
				// One legal word is the format the port already has.
				if (legal.size() < 2) continue;
				for (const Precision word : legal)
					if (std::find(any.begin(), any.end(), word) == any.end()) any.push_back(word);
				const std::string port(output.Name.Text());
				perPort.push_back(
					select(std::string(PRECISION_PORT_SETTING) + port, "Precision of " + port, legal)
				);
			}
			if (any.empty()) return;
			std::sort(any.begin(), any.end());
			spec.Params.push_back(select(std::string(PRECISION_SETTING), "Precision", any));
			// One output is already all of them.
			if (perPort.size() < 2) return;
			for (ParameterSpec &parameter : perPort)
				spec.Params.push_back(std::move(parameter));
		}

		void AddExecutionMetadata(NodeKindSpec &spec) {
			spec.Queue = QueueFor(spec);
			spec.TransferOnlyFallback = Named(spec.Kind, {"mesh-residency", "delta-upload"});
			spec.BuiltInBackend = Named(
				spec.Kind,
				{"world",
				 "shadow",
				 "local-shadows",
				 "rain-exposure",
				 "surface-wetness",
				 "camera",
				 "entities",
				 "cull-frustum",
				 "cull-distance",
				 "filter-tag",
				 "order-draw",
				 "mesh-residency",
				 "delta-upload",
				 "select-lod",
				 "last-frame",
				 "surface-capture",
				 "forward",
				 "gbuffer",
				 "terrain",
				 "foliage",
				 "impostors",
				 "particle-meshes",
				 "depth-peel",
				 "decals",
				 "depth-linearise",
				 "depth-validity",
				 "camera-motion",
				 "velocity",
				 "upscale",
				 "ray-trace",
				 "path-trace",
				 "depth-compose",
				 "ambient-response",
				 "ambient-merge",
				 "ambient-correct",
				 "colour-compose",
				 "spatial-overlay",
				 "transparent-layer",
				 "fxaa",
				 "taa",
				 "smaa-edges",
				 "smaa-blend",
				 "smaa-resolve",
				 "hzb",
				 "skybox-compute",
				 "clouds-compute",
				 "weather-residency",
				 "weather-field",
				 "weather-summary",
				 "weather-integrate",
				 "weather-history",
				 "weather-reconstruct",
				 "weather-shadow-map",
				 "ssao",
				 "ssao-upsample",
				 "deferred-lighting",
				 "bounced-light",
				 "screen-space-reflections",
				 "authored-passes",
				 "water-simulate",
				 "water-surface",
				 "water-motion",
				 "water-underwater",
				 "sky",
				 "fog",
				 "wormholes",
				 "shader-lenses",
				 "bloom",
				 "dof",
				 "god-rays",
				 "tonemap",
				 "adornments",
				 "eye-image",
				 "mirror-overlay",
				 "transparent",
				 "highlights",
				 "exposure-grade",
				 "hsv",
				 "mix",
				 "transform-crop",
				 "blur",
				 "pack-channels",
				 "blit",
				 "raster",
				 "dispatch",
				 "present",
				 "viewer",
				 "capture",
				 "overlay",
				 "interface",
				 "output-image",
				 "tessellate",
				 "tessellated-draw",
				 "global-illumination",
				 "raytrace",
				 "pathtrace",
				 "reference-trace"}
			);
			spec.Repeatable = Named(
				spec.Kind,
				{"authored-passes",
				 "depth-compose",
				 "ambient-response",
				 "ambient-merge",
				 "ambient-correct",
				 "colour-compose",
				 "spatial-overlay",
				 "shader-lenses",
				 "eye-image",
				 "transparent-layer",
				 "fxaa",
				 "taa",
				 "smaa-edges",
				 "smaa-blend",
				 "smaa-resolve",
				 "exposure-grade",
				 "hsv",
				 "mix",
				 "transform-crop",
				 "blur",
				 "cull-frustum",
				 "cull-distance",
				 "filter-tag",
				 "order-draw",
				 "blit",
				 "raster",
				 "dispatch",
				 "viewer",
				 "capture",
				 "reference-trace"}
			);
			spec.FlexibleScope =
				spec.Kind == core::Name("dispatch") || spec.Kind == core::Name("pack-channels");
			// Bounced light and reflections draw over their image after the dispatches that trace them.
			// The upscaler accumulates in compute and sharpens into its output.
			const bool traces = Named(
				spec.Kind, {"bounced-light", "screen-space-reflections", "upscale", "ray-trace", "path-trace"}
			);
			spec.Needs.Compute = spec.Queue == ExecutionQueue::Compute || traces;
			spec.Needs.StorageTextures =
				traces ||
				std::any_of(
					spec.Outputs.begin(),
					spec.Outputs.end(),
					[](const PortSpec &port) { return port.Kind == ResourceKind::Storage; }
				) ||
				Named(spec.Kind, {"global-illumination", "raytrace", "pathtrace"});
			spec.Needs.IndirectDraws = Named(
				spec.Kind,
				{"shadow",
				 "local-shadows",
				 "surface-capture",
				 "select-lod",
				 "gbuffer",
				 "terrain",
				 "foliage",
				 "impostors",
				 "particle-meshes",
				 "depth-peel",
				 "decals",
				 "velocity",
				 "transparent",
				 "highlights",
				 "wormholes"}
			);
			if (Named(spec.Kind, {"gbuffer", "terrain", "foliage", "impostors", "particle-meshes"})) {
				spec.Needs.ColourTargets = 8;
			}
			for (const PortSpec &output : spec.Outputs) {
				// Ordinary deferred views do not allocate or require the optional capture target.
				if (spec.Kind == core::Name("deferred-lighting") &&
					(output.Name == core::Name("lighting-baseline") ||
					 output.Name == core::Name("directional-response")))
					continue;
				if (output.Kind != ResourceKind::Colour && output.Kind != ResourceKind::Depth &&
					output.Kind != ResourceKind::Texture && output.Kind != ResourceKind::Storage) {
					continue;
				}
				if (std::find(spec.Needs.Formats.begin(), spec.Needs.Formats.end(), output.Format) ==
					spec.Needs.Formats.end()) {
					spec.Needs.Formats.push_back(output.Format);
				}
			}
			spec.Needs.TimestampsUseful = spec.Queue != ExecutionQueue::Cpu;
			AddOutputValues(spec);
			AddParameters(spec);
		}
	}

	bool NodeCatalogue::Register(NodeKindSpec spec) {
		if (!spec.Kind.IsValid()) return false;
		try {
			if (!BuildDeclaration(spec)) return false;
			AddPrecisionParameters(spec);
			Table &table = Kinds();
			const std::lock_guard<std::mutex> held(table.Guard);
			const auto found = table.Index.find(spec.Kind.Id());
			static_assert(std::is_nothrow_move_assignable_v<NodeKindSpec>);
			static_assert(std::is_nothrow_move_constructible_v<NodeKindSpec>);
			if (found != table.Index.end()) {
				table.Specs[found->second] = std::move(spec);
				Changed(table);
				return true;
			}
			// Complete every allocating step before publishing the new entry.
			// Reindex only updates keys already reserved and inserted here.
			if (table.Specs.size() == table.Specs.capacity()) {
				const size_t available = table.Specs.max_size() - table.Specs.capacity();
				if (available == 0) return false;
				const size_t growth = std::max(size_t{1}, std::min(table.Specs.capacity(), available));
				table.Specs.reserve(table.Specs.capacity() + growth);
			}
			table.Index.emplace(spec.Kind.Id(), 0);
			table.Specs.push_back(std::move(spec));
			std::sort(
				table.Specs.begin(), table.Specs.end(), [](const NodeKindSpec &a, const NodeKindSpec &b) {
					return a.Kind.Text() < b.Kind.Text();
				}
			);
			Reindex(table);
			Changed(table);
			return true;
		} catch (const std::bad_alloc &) {
			return false;
		}
	}

	const NodeKindSpec *NodeCatalogue::Find(core::Name kind) {
		Table &table = Kinds();
		const std::lock_guard<std::mutex> held(table.Guard);

		const auto found = table.Index.find(kind.Id());
		return found == table.Index.end() ? nullptr : &table.Specs[found->second];
	}

	std::span<const NodeKindSpec> NodeCatalogue::All() {
		Table &table = Kinds();
		const std::lock_guard<std::mutex> held(table.Guard);
		return table.Specs;
	}

	void NodeCatalogue::Reset() {
		Table &table = Kinds();
		const std::lock_guard<std::mutex> held(table.Guard);
		table.Specs.clear();
		table.Index.clear();
		Changed(table);
	}

	bool RegisterNodeKind(NodeKindSpec spec) {
		return NodeCatalogue::Register(std::move(spec));
	}

	// Every built-in kind, before anything replaces one in the catalogue.
	static std::vector<NodeKindSpec> MakeBuiltinKinds() {
		using K = ResourceKind;
		using F = ResourceFormat;
		using C = NodeCategory;
		using S = NodeScope;

		// **A table rather than forty blocks.** The vocabulary is the point; the
		// registration is not, and forty near-identical paragraphs would bury
		// what differs between two kinds under what does not.
		struct Port {
			const char *Name;
			K Kind;
			F Format;
			bool Required;
			const char *Summary;
			bool InternalUse = false;
		};

		struct Kind {
			const char *Name;
			const char *Label;
			C Category;
			NodeScope Scope;
			std::vector<Port> Inputs;
			std::vector<Port> Outputs;
			const char *Summary;

			// Whether it reads nothing from the frame. See `NodeKindSpec::Source`
			// - the four that set it are the four that legitimately have no
			// inputs.
			bool Source = false;

			// The shader the engine ships for this kind, if it is a fullscreen
			// effect with one correct implementation. See
			// `NodeKindSpec::DefaultShader`.
			const char *Shader = "";
		};

		// Shorthands, so a row fits on a line and the table reads as a table.
		constexpr F RGBA8 = F::RGBA8;
		constexpr F RGBA16 = F::RGBA16F;
		constexpr F RG16 = F::RG16F;
		constexpr F R32 = F::R32F;
		constexpr F R32U = F::R32U;
		constexpr F D24 = F::D24S8;
		constexpr F D32 = F::D32F;
		constexpr F HDR = F::RG11B10F;
		constexpr F LDR = F::RGB10A2;

		const std::vector<Kind> table = {
			// --- geometry: passes that rasterise the world ---------------------
			{"depth-prepass",
			 "Depth pre-pass",
			 C::Draw,
			 S::View,
			 {{"entities", K::Entities, F::R8, false, "What to lay depth for."}},
			 {{"depth", K::Depth, D24, true, "Scene depth, before any shading."}},
			 "Depth only, so the base pass shades each pixel once. Worth about 7% "
			 "on a frame that lacks it.",
			 true},

			{"shadow",
			 "Shadow",
			 C::Draw,
			 // **Per world, and this is the distinction the boolean could not
			 // make.** Four split-screen views of one world sample one atlas;
			 // two worlds need two. `ExecuteRenderStage` was already running
			 // the shared block once per distinct world - the vocabulary is
			 // only now catching up with it.
			 S::World,
			 {{"entities",
			   K::Entities,
			   F::R8,
			   false,
			   "The casters. Deliberately not frustum culled - one off screen still shadows in."},
			  {"meshes", K::Buffer, F::R8, true, "Resident ranges and world upload completion."}},
			 {{"shadow", K::Depth, D32, true, "The light's depth atlas."}},
			 "Draws the casters from the light, into a depth map every view samples.",
			 false},

			{"local-shadows",
			 "Local shadows",
			 C::Draw,
			 S::View,
			 {{"entities", K::Entities, F::R8, false, "The casters."},
			  {"instances", K::Buffer, F::R8, true, "The uploaded instance attributes."}},
			 {{"atlas", K::Depth, D32, true, "One depth tile per face of every shadow-casting light."}},
			 "Draws the casters from each point and spot light that casts, into one atlas that fog "
			 "and particles sample. Free while no such light is on or nothing samples it."},

			{"last-frame",
			 "Last Frame",
			 C::Composite,
			 S::View,
			 {},
			 {{"image", K::Colour, LDR, true, "The previous completed image for this viewport."}},
			 "Exposes the viewport's previous completed image without creating a same-frame cycle.",
			 true},

			{"surface-capture",
			 "Surface Capture",
			 C::Draw,
			 S::View,
			 {{"world-state", K::Entities, F::R8, true, "The complete world revealed by child cameras."},
			  {"shadow", K::Texture, D32, false, "The owning world's shadows."},
			  {"entities", K::Entities, F::R8, false, "The ordered world draw ranges."},
			  {"instances", K::Buffer, F::R8, false, "Uploaded instance attributes."},
			  {"local-shadows", K::Texture, D32, false, "Shadows of local lights on particles."},
			  {"environment", K::Texture, RGBA16, false, "The world's sky, behind every picture."}},
			 {{"surface", K::Colour, HDR, true, "Root mirror radiance."}},
			 "Captures a bounded mirror tree in child-first order, before composition."},

			{"rain-exposure",
			 "Rain exposure",
			 C::Draw,
			 S::World,
			 {{"entities", K::Entities, F::R8, false, "The casters that shelter what is under them."},
			  {"meshes", K::Buffer, F::R8, true, "Resident ranges and world upload completion."}},
			 // A token: the map is the renderer's own, sized by `Workspace`, not the view.
			 {{"rain", K::Buffer, F::R8, true, "Depth along the rain's fall over a box round the eye."}},
			 "Draws the casters along the rain's fall every few frames while it rains, so a surface "
			 "under a roof reads as sheltered (`engine/rain`).",
			 false},

			{"surface-wetness",
			 "Surface wetness",
			 C::Draw,
			 S::World,
			 {{"rain", K::Buffer, F::R8, false, "Where the rain reaches."},
			  {"meshes", K::Buffer, F::R8, true, "Resident ranges and world upload completion."}},
			 // A token too: each state image is sized by its SurfaceWetness.
			 {{"wetness", K::Buffer, F::R8, true, "Each SurfaceWetness part's water over its UVs."}},
			 "Steps every SurfaceWetness state image: film, soak, drops and dry clock from the rain, "
			 "splashes and wipes, and the drops a script set.",
			 false},

			{"gbuffer",
			 "G-buffer",
			 C::Draw,
			 S::View,
			 {{"shadow", K::Texture, D32, false, "Shadows, if any."},
			  {"rain", K::Buffer, F::R8, false, "The rain exposure map, if any."},
			  {"wetness", K::Buffer, F::R8, false, "SurfaceWetness state images, if any."},
			  {"entities", K::Entities, F::R8, false, "What to fill the buffers from."},
			  {"instances", K::Buffer, F::R8, false, "The uploaded instance attributes."}},
			 // The fixed eight attachments include ID planes that the internal occlusion
			 // second pass LOADs and preserves.
			 {{"albedo", K::Colour, RGBA8, true, "Base colour. Alpha is opacity."},
			  {"normal", K::Colour, LDR, true, "World normals. Ten bits an axis is enough."},
			  {"material", K::Colour, RGBA8, true, "Roughness, metalness, and material tags."},
			  {"emissive", K::Colour, RGBA16, true, "Light emitted by the surface before exposure."},
			  {"mesh-uv", K::Colour, RG16, true, "Visible authored mesh texture coordinates.", true},
			  {"object-ids", K::Colour, R32U, true, "Dense object labels; zero is background.", true},
			  {"semantic-ids",
			   K::Colour,
			   R32U,
			   true,
			   "Dense authored semantic labels; zero is background.",
			   true},
			  {"part-ids", K::Colour, R32U, true, "Dense authored part labels; zero is background.", true},
			  {"depth", K::Depth, D24, true, "Scene depth."}},
			 "The deferred split of the opaque pass: surface properties, not light. "
			 "**Built** - eight colour targets plus depth, and the engine ships the shader. Declare "
			 "albedo, normal and material in that order; a node declaring fewer is "
			 "refused rather than drawn short."},

			{"terrain",
			 "Terrain",
			 C::Draw,
			 S::View,
			 {{"albedo", K::Colour, RGBA8, true, "The planes the geometry pass filled."},
			  {"normal", K::Colour, LDR, true, "World normals."},
			  {"material", K::Colour, RGBA8, true, "Roughness and metalness."},
			  {"emissive", K::Colour, RGBA16, true, "Emitted light."},
			  {"depth", K::Depth, D24, true, "What stands on the ground or in it."},
			  {"mesh-uv", K::Colour, RG16, false, "Mesh texture coordinates."},
			  {"object-ids", K::Colour, R32U, false, "Object labels."},
			  {"semantic-ids", K::Colour, R32U, false, "Semantic labels."},
			  {"part-ids", K::Colour, R32U, false, "Part labels."}},
			 {{"albedo", K::Colour, RGBA8, true, "The same planes, drawn on in place."},
			  {"normal", K::Colour, LDR, true, "World normals."},
			  {"material", K::Colour, RGBA8, true, "Roughness and metalness."},
			  {"emissive", K::Colour, RGBA16, true, "Emitted light."},
			  {"mesh-uv", K::Colour, RG16, true, "Mesh texture coordinates.", true},
			  {"object-ids", K::Colour, R32U, true, "Object labels; the ground's is zero.", true},
			  {"semantic-ids", K::Colour, R32U, true, "Semantic labels; the ground's is zero.", true},
			  {"part-ids", K::Colour, R32U, true, "Part labels; the ground's is zero.", true},
			  {"depth", K::Depth, D24, true, "Scene depth with the ground in it."}},
			 "Draws a `Terrain` whose `Smooth` is on into the planes of the G-buffer pass: chunks from the "
			 "edited field, finer near the eye, with the layers' materials blended over them. Wire every "
			 "output to the resource it reads. Free while the view has no smooth ground."},

			{"foliage",
			 "Foliage",
			 C::Draw,
			 S::View,
			 {{"albedo", K::Colour, RGBA8, true, "The planes the geometry pass filled."},
			  {"normal", K::Colour, LDR, true, "World normals."},
			  {"material", K::Colour, RGBA8, true, "Roughness and metalness."},
			  {"emissive", K::Colour, RGBA16, true, "Emitted light."},
			  {"depth", K::Depth, D24, true, "What the plants stand behind."},
			  {"mesh-uv", K::Colour, RG16, false, "Mesh texture coordinates."},
			  {"object-ids", K::Colour, R32U, false, "Object labels."},
			  {"semantic-ids", K::Colour, R32U, false, "Semantic labels."},
			  {"part-ids", K::Colour, R32U, false, "Part labels."}},
			 {{"albedo", K::Colour, RGBA8, true, "The same planes, drawn on in place."},
			  {"normal", K::Colour, LDR, true, "World normals."},
			  {"material", K::Colour, RGBA8, true, "Roughness and metalness."},
			  {"emissive", K::Colour, RGBA16, true, "Emitted light."},
			  {"mesh-uv", K::Colour, RG16, true, "Mesh texture coordinates.", true},
			  {"object-ids", K::Colour, R32U, true, "Object labels; a plant's is zero.", true},
			  {"semantic-ids", K::Colour, R32U, true, "Semantic labels; a plant's is zero.", true},
			  {"part-ids", K::Colour, R32U, true, "Part labels; a plant's is zero.", true},
			  {"depth", K::Depth, D24, true, "Scene depth with the plants in it."}},
			 "Draws every `FoliageField`'s plants into the planes of the G-buffer pass: culled, given a "
			 "level "
			 "of detail and faded between levels on the device, and bent by the wind. Wire every output to "
			 "the resource it reads. Free while the view has no foliage."},

			{"impostors",
			 "Impostors",
			 C::Draw,
			 S::View,
			 {{"albedo", K::Colour, RGBA8, true, "The planes the geometry pass filled."},
			  {"normal", K::Colour, LDR, true, "World normals."},
			  {"material", K::Colour, RGBA8, true, "Roughness and metalness."},
			  {"emissive", K::Colour, RGBA16, true, "Emitted light."},
			  {"depth", K::Depth, D24, true, "What the impostors stand behind."},
			  {"mesh-uv", K::Colour, RG16, false, "Mesh texture coordinates."},
			  {"object-ids", K::Colour, R32U, false, "Object labels."},
			  {"semantic-ids", K::Colour, R32U, false, "Semantic labels."},
			  {"part-ids", K::Colour, R32U, false, "Part labels."}},
			 {{"albedo", K::Colour, RGBA8, true, "The same planes, drawn on in place."},
			  {"normal", K::Colour, LDR, true, "World normals."},
			  {"material", K::Colour, RGBA8, true, "Roughness and metalness."},
			  {"emissive", K::Colour, RGBA16, true, "Emitted light."},
			  {"mesh-uv", K::Colour, RG16, true, "Mesh texture coordinates.", true},
			  {"object-ids", K::Colour, R32U, true, "Object labels of the parts they stand for.", true},
			  {"semantic-ids", K::Colour, R32U, true, "Semantic labels of the parts they stand for.", true},
			  {"part-ids", K::Colour, R32U, true, "Part labels of the parts they stand for.", true},
			  {"depth", K::Depth, D24, true, "Scene depth with the impostors in it."}},
			 "Draws every part whose coarsest mesh is too small on the screen as a square that looks into "
			 "views of it baked on this machine, and bakes a row of views a frame. Without this node parts "
			 "and plants keep their coarsest mesh. Wire every output to the resource it reads. Free while "
			 "nothing is small enough."},

			{"particle-meshes",
			 "Mesh Particles",
			 C::Draw,
			 S::View,
			 {{"albedo", K::Colour, RGBA8, true, "The planes the geometry pass filled."},
			  {"normal", K::Colour, LDR, true, "World normals."},
			  {"material", K::Colour, RGBA8, true, "Roughness and metalness."},
			  {"emissive", K::Colour, RGBA16, true, "Emitted light."},
			  {"depth", K::Depth, D24, true, "What the particles are behind."},
			  {"mesh-uv", K::Colour, RG16, false, "Mesh texture coordinates."},
			  {"object-ids", K::Colour, R32U, false, "Object labels."},
			  {"semantic-ids", K::Colour, R32U, false, "Semantic labels."},
			  {"part-ids", K::Colour, R32U, false, "Part labels."}},
			 {{"albedo", K::Colour, RGBA8, true, "The same planes, drawn on in place."},
			  {"normal", K::Colour, LDR, true, "World normals."},
			  {"material", K::Colour, RGBA8, true, "Roughness and metalness."},
			  {"emissive", K::Colour, RGBA16, true, "Emitted light."},
			  {"mesh-uv", K::Colour, RG16, true, "Mesh texture coordinates.", true},
			  {"object-ids", K::Colour, R32U, true, "Object labels; a particle's is zero.", true},
			  {"semantic-ids", K::Colour, R32U, true, "Semantic labels; a particle's is zero.", true},
			  {"part-ids", K::Colour, R32U, true, "Part labels; a particle's is zero.", true},
			  {"depth", K::Depth, D24, true, "Scene depth with the particles in it."}},
			 "Draws the emitters whose particles are meshes into the planes of the G-buffer pass, so they "
			 "are "
			 "lit, shadowed and reflected as parts are. Each emitter is culled and picks its near or far "
			 "mesh "
			 "as a whole. Wire every output to the resource it reads. Free while no emitter in the view has "
			 "a "
			 "mesh."},

			{"depth-peel",
			 "Second Surface Depth",
			 C::Draw,
			 S::View,
			 {{"first-depth", K::Texture, D24, true, "The visible opaque hardware depth."},
			  {"entities", K::Entities, F::R8, false, "The same ordered opaque draw ranges."},
			  {"instances", K::Buffer, F::R8, false, "The uploaded instance attributes."}},
			 {{"z", K::Depth, D24, true, "Private nearest eligible second-fragment depth."},
			  {"depth", K::Colour, R32, true, "Camera-forward metres, zero when invalid."},
			  {"validity", K::Colour, F::R8, true, "255 for a second hit and zero otherwise."}},
			 "Peels the nearest built-in opaque fragment strictly behind visible hardware depth. "
			 "This is a second surface sample, not amodal geometry truth."},

			{"forward",
			 "Forward",
			 C::Draw,
			 S::View,
			 {{"entities", K::Entities, F::R8, false, "What to draw."},
			  {"instances", K::Buffer, F::R8, false, "The uploaded instance attributes."}},
			 {{"colour", K::Colour, LDR, true, "The directly lit scene."},
			  {"depth", K::Depth, D24, true, "Depth for the directly lit scene."}},
			 "A reduced direct-lighting path for devices that cannot allocate the deferred frame."},

			{"velocity",
			 "Velocity",
			 C::Draw,
			 S::View,
			 {{"depth", K::Texture, D24, true, "The opaque hardware depth."},
			  {"entities", K::Entities, F::R8, false, "What to draw."},
			  {"instances", K::Buffer, F::R8, true, "The uploaded instance attributes."}},
			 {{"velocity",
			   K::Colour,
			   RG16,
			   true,
			   "How far each pixel moved since the last frame, as a part of the image."}},
			 "Where every pixel was last frame. The camera's motion is worked out from depth, sky "
			 "included; opaque rows that moved, bent or deformed are drawn over it. Jitter is left out. "
			 "Feeds `upscale`, `taa` and motion blur.",
			 false,
			 "velocity-camera.frag"},

			{"camera-motion",
			 "Camera Motion",
			 C::Composite,
			 S::View,
			 {{"depth", K::Texture, D24, true, "Visible opaque hardware depth."}},
			 {{"velocity", K::Colour, RG16, true, "Current to preceding camera pixel displacement."}},
			 "Reprojects visible static opaque or masked geometry through the preceding completed "
			 "camera. "
			 "The first frame and a changed viewport extent have no temporal sample.",
			 false,
			 "camera-motion.frag"},

			{"transparent",
			 "Transparent",
			 C::Draw,
			 S::View,
			 {{"colour", K::Colour, RGBA16, true, "What to blend over."},
			  {"depth", K::Depth, D24, true, "The opaque depth."},
			  {"surface", K::Texture, RGBA16, false, "Mirror and portal images to project."},
			  {"entities", K::Entities, F::R8, false, "The blended tail, already ordered back to front."},
			  {"instances", K::Buffer, F::R8, false, "The uploaded instance attributes."},
			  {"local-shadows", K::Texture, D32, false, "Shadows of local lights on particles."},
			  {"linear-depth", K::Texture, R32, false, "What particles with a DepthFade fade in front of."},
			  {"traced-glass",
			   K::Texture,
			   RGBA16,
			   false,
			   "What `ray-trace` or `path-trace` found at the glass. Without it glass bends the picture "
			   "behind it."}},
			 {{"colour", K::Colour, RGBA16, true, "The blended frame."}},
			 "The blended tail, back to front, tested against the opaque depth."},

			{"highlights",
			 "Highlights",
			 C::Draw,
			 S::View,
			 {{"colour", K::Colour, RGBA16, true, "The finished scene."},
			  {"depth", K::Depth, D24, true, "What hides an occluded highlight."},
			  {"entities", K::Entities, F::R8, false, "The instances a highlight may cover."},
			  {"instances", K::Buffer, F::R8, false, "The uploaded instance attributes."}},
			 {{"colour", K::Colour, RGBA16, true, "The same image, drawn on in place."}},
			 "Fills and outlines the instances each Highlight covers. Wire the output to the resource it "
			 "reads. Free while the view has no highlight."},

			{"sky",
			 "Sky",
			 C::Draw,
			 S::View,
			 {{"colour", K::Colour, RGBA16, true, "The lit scene to preserve."},
			  {"depth", K::Depth, D24, true, "So it fills only what nothing covered."},
			  {"environment", K::Texture, RGBA16, false, "The completed world environment."}},
			 {{"colour", K::Colour, RGBA16, true, "The background."}},
			 "The background, drawn where the depth buffer is still far."},

			{"skybox-compute",
			 "Skybox compute",
			 C::Composite,
			 S::World,
			 {},
			 {{"sky", K::Storage, RGBA16, true, "The fixed-resolution linear sky history."}},
			 "Generates the sky and atmosphere once per changed world environment.",
			 true},

			{"clouds-compute",
			 "Clouds compute",
			 C::Composite,
			 S::World,
			 {{"sky", K::Texture, RGBA16, true, "The generated sky and atmosphere."}},
			 {{"clouds", K::Storage, RGBA16, true, "The completed world environment history."}},
			 "Composites clouds into the stable world environment image."},

			{"weather-residency",
			 "Weather residency",
			 C::Composite,
			 S::World,
			 {},
			 {{"pages", K::Buffer, F::R8, true, "Current resident weather brick page keys."},
			  {"previous-pages", K::Buffer, F::R8, true, "Previous LOD page keys for temporal transitions."}},
			 "Uploads the bounded set of resident weather brick keys for this world.",
			 true},

			{"weather-field",
			 "Weather field",
			 C::Composite,
			 S::World,
			 {{"pages", K::Buffer, F::R8, true, "Resident weather brick page keys."}},
			 {{"field", K::Buffer, F::R8, true, "Retained packed canonical weather samples."}},
			 "Generates world weather at the accepted weather tick; unchanged inputs reuse the field.",
			 false},

			{"weather-summary",
			 "Weather summary",
			 C::Composite,
			 S::World,
			 {{"field", K::Buffer, F::R8, true, "Completed packed weather samples."},
			  {"pages", K::Buffer, F::R8, true, "Resident weather brick page keys."}},
			 {{"summary", K::Buffer, F::R8, true, "Conservative brick density and occupancy summaries."}},
			 "Reduces weather cells for bounded volume traversal and lazy maintenance."},

			{"weather-shadow-map",
			 "Weather shadow map",
			 C::Composite,
			 S::World,
			 {{"field", K::Buffer, F::R8, true, "Completed packed canonical weather samples."},
			  {"pages", K::Buffer, F::R8, true, "Resident weather brick page keys."}},
			 {{"shadow", K::Storage, RGBA16, true, "Optical depth in four cloud-height bands."}},
			 "Builds the world's cloud optical-depth atlas for receiver-height-aware directional "
			 "transmission."},

			{"weather-history",
			 "Weather history",
			 C::Composite,
			 S::View,
			 {},
			 {{"history", K::Texture, RGBA16, true, "Previous per-view cloud radiance and transmittance."},
			  {"history-depth", K::Texture, RGBA16, true, "Previous per-view cloud depth metadata."}},
			 "Provides retained per-view weather images from the preceding frame.",
			 true},

			{"weather-integrate",
			 "Weather integrate",
			 C::Composite,
			 S::View,
			 {{"colour", K::Texture, RGBA16, true, "Scene colour before participating weather."},
			  {"depth", K::Texture, D24, true, "Opaque depth clipping the view ray."},
			  {"field", K::Buffer, F::R8, true, "The world's completed packed weather field."},
			  {"summary", K::Buffer, F::R8, true, "Conservative brick traversal bounds."},
			  {"pages", K::Buffer, F::R8, true, "Current resident weather brick page keys."},
			  {"previous-pages", K::Buffer, F::R8, true, "Previous LOD page keys for temporal transitions."},
			  {"local-shadows", K::Texture, D32, false, "Shadows of local lights in the clouds."}},
			 {{"clouds", K::Storage, RGBA16, true, "Half-resolution cloud scattering and transmittance."},
			  {"cloud-depth", K::Storage, RGBA16, true, "Half-resolution cloud depth metadata."}},
			 "Integrates world-space volumetric weather at half resolution independently for each view."},

			{"weather-reconstruct",
			 "Weather reconstruct",
			 C::Composite,
			 S::View,
			 {{"colour", K::Texture, RGBA16, true, "Sky-lit scene colour."},
			  {"depth", K::Texture, D24, true, "Opaque depth clipping the view ray."},
			  {"clouds",
			   K::Texture,
			   RGBA16,
			   true,
			   "Current half-resolution cloud scattering and transmittance."},
			  {"cloud-depth", K::Texture, RGBA16, true, "Current half-resolution cloud depth metadata."},
			  {"history",
			   K::Texture,
			   RGBA16,
			   false,
			   "Previous cloud radiance and transmittance, absent on the first frame."},
			  {"history-depth",
			   K::Texture,
			   RGBA16,
			   false,
			   "Previous cloud depth metadata, absent on the first frame."}},
			 {{"resolved",
			   K::Storage,
			   RGBA16,
			   true,
			   "Depth-aware half-resolution temporal result consumed by full-resolution reconstruction.",
			   true},
			  {"colour", K::Storage, RGBA16, true, "Full-resolution cloud and fog composition."}},
			 "Reprojects retained cloud history, reconstructs at full resolution, and stores current "
			 "half-resolution history."},

			{"particles",
			 "Particles",
			 C::Draw,
			 S::View,
			 {{"colour", K::Colour, RGBA16, true, "What to blend over."},
			  {"depth", K::Depth, D24, false, "For soft particles."}},
			 {{"colour", K::Colour, RGBA16, true, "The frame with sprites on it."}},
			 "The emitter pool's live particles, as camera-facing sprites."},

			{"decals",
			 "Decals",
			 C::Draw,
			 S::View,
			 {{"albedo", K::Colour, RGBA8, true, "The surfaces' colour."},
			  {"normal", K::Colour, LDR, true, "Their normals."},
			  {"material", K::Colour, RGBA8, true, "Their roughness and metalness."},
			  {"emissive", K::Colour, RGBA16, true, "Their glow."},
			  {"linear-depth", K::Texture, R32, true, "Where each surface point is."},
			  {"depth", K::Depth, D24, true, "What each decal's box is tested against."},
			  {"entities", K::Entities, F::R8, false, "The instances a receiver rule tells apart."},
			  {"instances", K::Buffer, F::R8, false, "The uploaded instance attributes."}},
			 {{"albedo", K::Colour, RGBA8, true, "The same colour, painted in place."},
			  {"normal", K::Colour, LDR, true, "The same normals, painted in place."},
			  {"material", K::Colour, RGBA8, true, "The same properties, painted in place."},
			  {"emissive", K::Colour, RGBA16, true, "The same glow, painted in place."}},
			 "Paints each ProjectedDecal and its stamps onto the surfaces inside its box, before they are "
			 "lit. Wire each output to the resource it reads. Free while the view has no decal."},

			// --- depth derivatives ---------------------------------------------
			{"depth-linearise",
			 "Linearise depth",
			 C::Composite,
			 S::View,
			 {{"depth", K::Texture, D24, true, "Hardware depth."},
			  {"after-colour",
			   K::Texture,
			   RGBA16,
			   false,
			   "Wait for a colour pass that also writes the shared hardware depth."}},
			 {{"linear", K::Colour, R32, true, "Linear view-space depth."}},
			 "Hardware depth to linear float. Cheap as a blit; expensive as a "
			 "full-screen triangle, which is how most engines do it.",
			 false,
			 "depth-linearise.frag"},

			{"depth-validity",
			 "First surface validity",
			 C::Composite,
			 S::View,
			 {{"depth", K::Texture, D24, true, "Hardware depth."}},
			 {{"validity", K::Colour, ResourceFormat::R8, true, "Binary visible opaque or masked coverage."}},
			 "A binary coverage plane from G-buffer depth. Transparent draws stay excluded.",
			 false,
			 "depth-linearise.frag"},

			{"hzb",
			 "Hierarchical Z",
			 C::Composite,
			 S::View,
			 {{"depth", K::Texture, R32, true, "Linear depth."}},
			 {{"hzb", K::Storage, R32, true, "A min pyramid, for occlusion and SSR."}},
			 "The depth pyramid occlusion culling and screen-space tracing walk."},

			{"depth-discontinuity",
			 "Depth edges",
			 C::Composite,
			 S::View,
			 {{"depth", K::Texture, R32, true, "Linear depth."}},
			 {{"edges", K::Colour, RGBA16, true, "Min, max and edge strength per 2x2."}},
			 "Where depth jumps, packed per 2x2. What light culling and upscaling "
			 "both want and neither should recompute.",
			 false,
			 "depth-discontinuity.frag"},

			// --- lighting -------------------------------------------------------
			{"light-bounds",
			 "Light bounds",
			 C::Composite,
			 S::View,
			 {{"depth", K::Texture, D24, true, "A downscaled depth to test against."},
			  {"edges", K::Texture, RGBA16, false, "Depth discontinuities."}},
			 {{"lights", K::Buffer, RGBA8, true, "The per-tile light list."}},
			 "Rasterises each light's volume to build the tile lists. Measured "
			 "faster than compute culling in at least one shipping engine."},

			{"deferred-lighting",
			 "Deferred lighting",
			 C::Composite,
			 S::View,
			 {{"albedo", K::Texture, RGBA8, true, "Base colour."},
			  {"normal", K::Texture, LDR, true, "World normals."},
			  {"material", K::Texture, RGBA8, true, "Roughness and metalness."},
			  {"emissive", K::Texture, RGBA16, true, "Surface emission in linear HDR."},
			  {"depth", K::Texture, R32, true, "Linear depth."},
			  {"occlusion", K::Texture, F::R8, false, "Ambient visibility, one when open."},
			  {"lights", K::Buffer, RGBA8, false, "The tile lists."},
			  {"shadow", K::Texture, D32, false, "The shadow atlas."},
			  {"weather-shadow",
			   K::Texture,
			   RGBA16,
			   false,
			   "Cloud optical depth by height band for directional transmission."},
			  {"ray-visibility",
			   K::Texture,
			   RGBA8,
			   false,
			   "`ray-trace`'s shadows and occlusion. The three come together or not at all."},
			  {"ray-bounce", K::Texture, RGBA16, false, "`ray-trace`'s bounced light."},
			  {"ray-reflections", K::Texture, RGBA16, false, "`ray-trace`'s reflections."}},
			 {{"colour", K::Colour, RGBA16, true, "The lit frame."},
			  {"lighting-baseline",
			   K::Colour,
			   F::RGBA32F,
			   false,
			   "The same lighting before half-float storage."},
			  {"directional-response",
			   K::Colour,
			   F::RGBA32F,
			   false,
			   "Directional radiance after fog/cloud transmission and before solid/portal visibility. "
			   "Requires lighting-baseline."}},
			 "Shades the G-buffer. Cloud transmission attenuates directional radiance before "
			 "solid/portal "
			 "visibility. "
			 "One pass over the screen, however much geometry "
			 "went into it.",
			 false,
			 "deferred-lighting.frag"},

			{"shadow-project",
			 "Shadow projection",
			 C::Composite,
			 S::View,
			 {{"shadow", K::Texture, D32, true, "The atlas."},
			  {"depth", K::Texture, R32, true, "Linear scene depth."}},
			 {{"mask", K::Colour, F::R8, true, "A screen-space shadow mask."}},
			 "Resolves the shadow atlas into a screen mask. Restrict it with the "
			 "stencil or it shades pixels no light reaches."},

			{"ssao",
			 "Ambient occlusion",
			 C::Composite,
			 S::View,
			 {{"depth", K::Texture, R32, true, "Linear depth."},
			  {"normal", K::Texture, LDR, true, "World normals."}},
			 {{"occlusion", K::Colour, F::R8, true, "How shut in each pixel is."}},
			 "Screen-space ambient occlusion. Noisy by nature; wants a depth-aware "
			 "blur after it. **The engine ships the shader** - drop the node and "
			 "it works; name your own and yours wins.",
			 false,
			 "ssao.frag"},

			{"ssao-upsample",
			 "Ambient occlusion upsample",
			 C::Composite,
			 S::View,
			 {{"occlusion", K::Texture, F::R8, true, "What `ssao` traced."},
			  {"depth", K::Texture, R32, true, "Linear depth."}},
			 {{"occlusion", K::Colour, F::R8, true, "How shut in each pixel is."}},
			 "Widens occlusion traced at half the resolution, weighted by depth so it stops at edges. "
			 "Free while ambient occlusion is traced at full resolution.",
			 false,
			 "ssao-upsample.frag"},

			{"raytrace",
			 "Ray trace",
			 C::Composite,
			 S::View,
			 {{"scene", K::Texture, RGBA16, true, "Radiance to reflect."},
			  {"depth", K::Texture, R32, true, "Linear depth."},
			  {"normal", K::Texture, LDR, true, "World normals and material tags."},
			  {"material", K::Texture, RGBA8, true, "Roughness, to pick which pixels trace."},
			  {"indirect", K::Texture, RGBA16, false, "Optional indirect-light estimate."}},
			 {{"reflection", K::Storage, RGBA16, true, "Screen-space reflected radiance."}},
			 "Marches low-roughness screen-space rays through the current depth and radiance. "
			 "It is not hardware ray tracing and has no off-screen hit guarantee.",
			 false,
			 "raytrace.comp"},

			{"tessellate",
			 "Tessellate geometry",
			 C::Draw,
			 S::View,
			 {{"instances", K::Buffer, F::R8, true, "LOD-selected source instances."},
			  {"camera", K::Camera, F::R8, true, "The projection that sets edge density."}},
			 {{"vertices", K::Buffer, F::R8, true, "Generated MeshVertex stream."},
			  {"indices", K::Buffer, F::R8, true, "Generated uint32 index stream."},
			  {"commands", K::Buffer, F::R8, true, "Generated indexed indirect commands."}},
			 "Expands bounded material ranges into generated vertices, indices and indirect draws.",
			 false,
			 "tessellate.comp"},

			{"tessellated-draw",
			 "Tessellated geometry",
			 C::Draw,
			 S::View,
			 {{"vertices", K::Buffer, F::R8, true, "Generated MeshVertex stream."},
			  {"indices", K::Buffer, F::R8, true, "Generated uint32 index stream."},
			  {"commands", K::Buffer, F::R8, true, "Generated indexed indirect commands."}},
			 {{"colour", K::Colour, RGBA16, true, "Tessellated geometry colour."},
			  {"depth", K::Depth, D32, true, "Tessellated geometry depth."}},
			 "Binds generated streams and consumes their indirect commands in a geometry pass.",
			 false},

			{"global-illumination",
			 "Global illumination",
			 C::Composite,
			 S::View,
			 {{"albedo", K::Texture, RGBA8, true, "Surface base colour."},
			  {"normal", K::Texture, LDR, true, "Surface normal."},
			  {"material", K::Texture, RGBA8, true, "Surface roughness and metalness."},
			  {"depth", K::Texture, R32, true, "Linear view depth."},
			  {"occlusion", K::Texture, F::R8, false, "Ambient visibility, when available."}},
			 {{"indirect", K::Storage, RGBA16, true, "Estimated indirect radiance."}},
			 "Estimates one-bounce indirect radiance from the visible G-buffer, composed with direct "
			 "lighting.",
			 false,
			 "global-illumination.comp"},

			{"pathtrace",
			 "Path trace",
			 C::Composite,
			 S::View,
			 {{"camera", K::Camera, F::R8, true, "The camera that owns ray generation."},
			  {"entities", K::Entities, F::R8, true, "Visible scene identity and material lookup."},
			  {"instances", K::Buffer, F::R8, true, "Tessellated or LOD-selected geometry rows."},
			  {"albedo", K::Texture, RGBA8, true, "Visible surface base colour."},
			  {"normal", K::Texture, LDR, true, "Visible surface normal."},
			  {"material", K::Texture, RGBA8, true, "Visible surface material."},
			  {"depth", K::Texture, R32, true, "Visible hit distance."},
			  {"indirect", K::Texture, RGBA16, false, "Optional one-bounce guide."},
			  {"history", K::Texture, RGBA16, true, "Previous completed accumulation generation."}},
			 {{"radiance", K::Storage, RGBA16, true, "One-sample screen-space transport estimate."}},
			 "Builds a bounded, stochastic one-bounce estimate and blends the previous history "
			 "generation. "
			 "It has no acceleration structure or off-screen hits.",
			 false,
			 "pathtrace.comp"},

			{"ray-trace",
			 "Ray trace",
			 C::Composite,
			 S::View,
			 {{"depth", K::Texture, R32, true, "Linear depth."},
			  {"normal", K::Texture, LDR, true, "World normals."},
			  {"material", K::Texture, RGBA8, true, "Roughness and metalness."},
			  {"albedo", K::Texture, RGBA8, true, "Base colour, which is a metal's reflectance."},
			  {"velocity", K::Texture, RG16, true, "Screen motion, which old light is followed by."},
			  {"environment",
			   K::Texture,
			   RGBA16,
			   false,
			   "The sky or cloud image. Without it the sky is the world's even ambient light."}},
			 {{"visibility", K::Storage, RGBA8, true, "Of the sun and of the surroundings."},
			  {"bounce", K::Storage, RGBA16, true, "Light off the surroundings."},
			  {"reflections", K::Storage, RGBA16, true, "What a smooth surface shows."},
			  {"glass", K::Storage, RGBA16, false, "What is seen at glass, for `transparent`."}},
			 "Rays through the world's real geometry for sun shadows, light bounced off the surroundings "
			 "and reflections, on screen or not. Each has its own size and rays, is averaged over frames "
			 "and blurred along surfaces. `deferred-lighting` shades with all three in place of the "
			 "shadow map, the ambient light and `screen-space-reflections`.",
			 false,
			 "ray-lighting-bounce.comp"},

			{"path-trace",
			 "Path trace",
			 C::Composite,
			 S::View,
			 {{"depth", K::Texture, R32, true, "Linear depth."},
			  {"normal", K::Texture, LDR, true, "World normals."},
			  {"material", K::Texture, RGBA8, true, "Roughness and metalness."},
			  {"albedo", K::Texture, RGBA8, true, "Base colour."},
			  {"emissive", K::Texture, RGBA16, true, "Surface emission in linear HDR."},
			  {"velocity", K::Texture, RG16, true, "Screen motion, which old light is followed by."},
			  {"environment",
			   K::Texture,
			   RGBA16,
			   false,
			   "The sky or cloud image. Without it the sky is the world's even ambient light."},
			  {"shadow", K::Texture, D32, false, "The sun's maps, for the plants no ray meets."}},
			 {{"colour", K::Storage, RGBA16, true, "The lit frame."},
			  {"glass", K::Storage, RGBA16, false, "What is seen at glass, for `transparent`."}},
			 "Lights the G-buffer by following paths through the world's real geometry, in real time: a "
			 "few paths a pixel, averaged over frames and blurred along surfaces. The same tracer as "
			 "`reference-trace`, which takes its time instead. Stands where `deferred-lighting` would.",
			 false,
			 "ray-lighting-path.comp"},

			{"reference-trace",
			 "Reference path trace",
			 C::Composite,
			 S::View,
			 {{"camera", K::Camera, F::R8, true, "The camera the picture is seen from."},
			  {"environment",
			   K::Texture,
			   RGBA16,
			   false,
			   "The sky or cloud image. Without it the sky is the world's even ambient light."}},
			 {{"radiance", K::Storage, RGBA16, true, "The picture so far, in the scene's own units."}},
			 "Follows light through the world's real geometry, on screen or not, and adds samples until "
			 "its noise or sample target is met. It starts again when anything changes. For checking "
			 "the other passes against, as a frame of it is far from finished.",
			 false},

			{"fog",
			 "Volumetric fog",
			 C::Composite,
			 S::View,
			 {{"colour", K::Colour, RGBA16, true, "The lit frame."},
			  {"depth", K::Texture, R32, true, "Linear depth."},
			  {"local-shadows", K::Texture, D32, false, "Shadows of local lights in the fog."}},
			 {{"colour", K::Colour, RGBA16, true, "The frame with fog in it."}},
			 "Froxel fog, composited over the frame. Use blue noise, not an "
			 "interleaved gradient, or the pattern shows."},

			{"wormholes",
			 "Wormholes",
			 C::Composite,
			 S::View,
			 {{"colour", K::Texture, RGBA16, true, "The HDR scene around every mouth."},
			  {"depth", K::Texture, R32, true, "Linear depth, so geometry in front of a mouth occludes it."},
			  {"environment",
			   K::Texture,
			   RGBA16,
			   false,
			   "The world environment, shown where a cube saw only sky."}},
			 {{"colour", K::Colour, RGBA16, true, "The scene with each mouth's lensed far side."}},
			 "Captures an environment cube at each live mouth, opaque and transparent rows with the sky "
			 "behind them, then lenses each mouth's screen bounds through the 4D throat. Scene depth is "
			 "kept."},

			{"shader-lenses",
			 "Shader lenses",
			 C::Composite,
			 S::View,
			 {{"colour", K::Texture, RGBA16, true, "The HDR scene behind every lens."},
			  {"depth", K::Texture, R32, true, "Linear depth for spatial occlusion."}},
			 {{"colour", K::Colour, RGBA16, true, "The lensed HDR scene."},
			  {"scratch",
			   K::Colour,
			   RGBA16,
			   true,
			   "Intermediate HDR image for the ordered lens chain.",
			   true}},
			 "Composes bounded world-space lens shader runs in priority order before tone mapping."},

			// --- composite -------------------------------------------------------
			{"temporal-reconstruct",
			 "Temporal reconstruct",
			 C::Composite,
			 S::View,
			 {{"current", K::Texture, RGBA16, true, "This frame, at trace resolution."},
			  {"history", K::Texture, RGBA16, true, "Last frame's accumulation."},
			  {"velocity", K::Texture, RG16, true, "Where each pixel came from."}},
			 {{"resolved", K::Colour, RGBA16, true, "Accumulated, at full resolution."},
			  {"history", K::Colour, RGBA16, true, "Kept for next frame."}},
			 "Accumulates a sub-resolution buffer against history. The output that "
			 "feeds next frame is why history resources exist."},

			{"mix",
			 "Mix",
			 C::Composite,
			 S::View,
			 {{"a", K::Texture, RGBA16, true, "The bottom image."},
			  {"b", K::Texture, RGBA16, true, "The top image."}},
			 {{"colour", K::Colour, RGBA16, true, "The blend."}},
			 "Combines two straight-alpha images with an authored operation and constant factor.",
			 false,
			 "mix.frag"},

			{"exposure-grade",
			 "Exposure and contrast",
			 C::Composite,
			 S::View,
			 {{"source", K::Texture, RGBA16, true, "Linear colour to grade."}},
			 {{"colour", K::Colour, RGBA16, true, "Exposure, contrast and gamma adjusted colour."}},
			 "Applies exposure in stops, contrast around an authored pivot, and display-independent "
			 "gamma.",
			 false,
			 "exposure-grade.frag"},

			{"hsv",
			 "Hue saturation value",
			 C::Composite,
			 S::View,
			 {{"source", K::Texture, RGBA16, true, "Colour to adjust."}},
			 {{"colour", K::Colour, RGBA16, true, "Adjusted colour."}},
			 "Offsets hue and scales saturation and value, blended by one factor.",
			 false,
			 "hsv.frag"},

			{"transform-crop",
			 "Transform and crop",
			 C::Composite,
			 S::View,
			 {{"source", K::Texture, RGBA16, true, "Image to transform."}},
			 {{"colour", K::Colour, RGBA16, true, "Transformed and cropped image."}},
			 "Scales, rotates, translates and crops an image with explicit outside-image sampling.",
			 false,
			 "transform-crop.frag"},

			{"blur",
			 "Blur",
			 C::Composite,
			 S::View,
			 {{"source", K::Texture, RGBA16, true, "What to blur."}},
			 {{"colour", K::Colour, RGBA16, true, "The blurred image."}},
			 "One directional Gaussian or box pass. Chain horizontal and vertical nodes for a full blur.",
			 false,
			 "blur.frag"},

			{"bloom",
			 "Bloom",
			 C::Composite,
			 S::View,
			 {{"source", K::Texture, RGBA16, true, "The lit frame."}},
			 {{"bloom", K::Colour, F::RGBA16F, true, "The bright parts, spread."}},
			 "Takes what is brighter than the threshold and spreads it smoothly through smaller images.",
			 false,
			 "bloom.frag"},

			{"dof",
			 "Depth of field",
			 C::Composite,
			 S::View,
			 {{"colour", K::Texture, RGBA16, true, "The frame."},
			  {"depth", K::Texture, R32, true, "To decide the circle of confusion."}},
			 {{"colour", K::Colour, RGBA16, true, "Near and far blurred, composited."}},
			 "A depth-aware disc gather over each blurred pixel; focused pixels pass through.",
			 false,
			 "dof.frag"},

			{"god-rays",
			 "God rays",
			 C::Composite,
			 S::View,
			 {{"colour", K::Texture, RGBA16, true, "The HDR frame."},
			  {"depth", K::Texture, R32, true, "Linear depth that blocks shafts behind opaque surfaces."}},
			 {{"colour", K::Colour, RGBA16, true, "Sun shafts added in HDR."}},
			 "Samples bright radiance toward the visible directional sun, masked by linear depth.",
			 false,
			 "god-rays.frag"},

			{"motion-blur",
			 "Motion blur",
			 C::Composite,
			 S::View,
			 {{"colour", K::Texture, RGBA16, true, "The frame."},
			  {"velocity", K::Texture, RG16, true, "Screen motion."}},
			 {{"colour", K::Colour, RGBA16, true, "Smeared along motion."}},
			 "Smears each pixel along its velocity.",
			 false,
			 "motion-blur.frag"},

			{"exposure",
			 "Exposure",
			 C::Composite,
			 S::Frame,
			 {{"luminance", K::Texture, RG16, true, "A 1x1 average, from a reduce chain."}},
			 {{"exposure", K::Buffer, RG16, true, "The scale the tone mapper applies."}},
			 "Turns an average luminance into an exposure scale, with adaptation "
			 "over time."},

			{"transparent-layer",
			 "Capture transparent depth layer",
			 C::Composite,
			 S::View,
			 {{"opaque-z", K::Depth, D32, true, "Opaque device depth from the same projection."},
			  {"previous-z", K::Depth, D32, false, "Previous peeled device depth; one is empty."},
			  {"entities", K::Buffer, RG16, true, "Ordered entity slots."},
			  {"instances", K::Buffer, RG16, true, "Uploaded instance data."},
			  {"shadow", K::Texture, D32, false, "Current shadow atlas, if used by the surface lighting."},
			  {"local-shadows", K::Texture, D32, false, "Shadows of local lights on particles."}},
			 {{"colour",
			   K::Colour,
			   RGBA16,
			   true,
			   "Premultiplied radiance of all fragments at the selected depth."},
			  {"depth", K::Colour, R32, true, "Layer camera-forward distance; zero is empty."},
			  {"z", K::Depth, D32, true, "Private nearest-fragment depth attachment."},
			  {"interface-colour", K::Colour, RGBA16, false, "Per-batch spatial interface scratch colour."},
			  {"interface-z", K::Depth, D32, false, "Per-batch spatial interface scratch depth."}},
			 "Peels ordinary transparent geometry and depth-tested spatial interface batches before "
			 "blending. "
			 "Unsupported surface or custom-shader geometry rows "
			 "refuse capture. "
			 "Capture an extra layer to detect overflow before publishing a bounded set.",
			 false,
			 "transparent-layer.frag"},

			{"spatial-overlay",
			 "Spatial UI overlay",
			 C::Composite,
			 S::View,
			 {},
			 {{"colour", K::Colour, RGBA16, true, "Premultiplied always-on-top spatial UI."},
			  {"z", K::Depth, F::D32F, true, "Scratch attachment required by spatial UI pipelines."}},
			 "Captures top-only world-space UI without physical depth ordering. Screen UI is excluded.",
			 true},

			{"colour-compose",
			 "Compose colour layers",
			 C::Composite,
			 S::View,
			 {{"foreground", K::Colour, RGBA16, true, "Premultiplied overlay."},
			  {"background", K::Colour, RGBA16, true, "Background radiance."}},
			 {{"colour", K::Colour, RGBA16, true, "Premultiplied source-over result."}},
			 "Blends a depth-free overlay over background radiance. Depth remains a separate graph "
			 "resource.",
			 false,
			 "colour-compose.frag"},

			{"ambient-response",
			 "Retain ambient response",
			 C::Composite,
			 S::View,
			 {{"albedo", K::Texture, RGBA8, true, "Native base colour."},
			  {"normal", K::Texture, LDR, true, "Native normal and validity."},
			  {"material", K::Texture, RGBA8, true, "Native material including AO."},
			  {"depth", K::Texture, R32, true, "Linear camera depth."},
			  {"occlusion", K::Texture, F::R8, true, "Original screen-space ambient visibility."}},
			 {{"response",
			   K::Colour,
			   F::RGBA32F,
			   true,
			   "Fog-attenuated ambient response and original sampled AO."}},
			 "Retains the ambient-only response used to recompute AO without changing other radiance.",
			 false,
			 "ambient-response.frag"},
			{"ambient-merge",
			 "Merge ambient geometry",
			 C::Composite,
			 S::View,
			 {{"body-depth", K::Texture, R32, true, "Current body depth, far for background."},
			  {"body-normal", K::Texture, LDR, true, "Current body normal and validity."},
			  {"room-depth", K::Texture, R32, true, "Retained room depth, zero for background."},
			  {"room-normal", K::Texture, LDR, true, "Retained room normal and validity."}},
			 {{"depth", K::Colour, R32, true, "Merged native AO depth, far for background."},
			  {"normal", K::Colour, LDR, true, "Visible surface normal and validity."}},
			 "Selects room or body geometry in one room's depth domain before SSAO and aperture "
			 "composition.",
			 false,
			 "ambient-merge.frag"},
			{"ambient-correct",
			 "Correct retained ambient",
			 C::Composite,
			 S::View,
			 {{"lighting-baseline", K::Texture, F::RGBA32F, true, "Unrounded retained room radiance."},
			  {"response", K::Texture, F::RGBA32F, true, "Ambient response and original sampled AO."},
			  {"occlusion", K::Texture, F::R8, true, "Merged ambient visibility."},
			  {"directional-response",
			   K::Texture,
			   F::RGBA32F,
			   false,
			   "Directional response and original visibility; requires depth, normal and shadow."},
			  {"room-depth", K::Texture, R32, false, "Retained linear depth in the current camera domain."},
			  {"room-normal", K::Texture, LDR, false, "Retained normal in the current world domain."},
			  {"shadow",
			   K::Texture,
			   D32,
			   false,
			   "Combined directional map in the current light projection."}},
			 {{"colour", K::Colour, RGBA16, true, "Room radiance with current ambient occlusion."}},
			 "Corrects retained ambient visibility and optionally directional visibility with a complete "
			 "shadow input group.",
			 false,
			 "ambient-correct.frag"},

			{"depth-compose",
			 "Compose depth layers",
			 C::Composite,
			 S::View,
			 {{"foreground",
			   K::Colour,
			   RGBA16,
			   true,
			   "Foreground radiance; straight or premultiplied alpha as selected by mode."},
			  {"foreground-depth", K::Colour, R32, true, "Camera-forward distance, zero for no surface."},
			  {"background",
			   K::Colour,
			   RGBA16,
			   true,
			   "Background radiance; premultiplied in transparent mode."},
			  {"background-depth", K::Colour, R32, true, "Distance in the same camera and world units."}},
			 {{"colour", K::Colour, RGBA16, true, "Composed radiance; premultiplied in transparent mode."},
			  {"depth", K::Colour, R32, true, "Opaque surface camera-forward distance."}},
			 "Composes opaque layers sharing one capture projection, with matched extents within each "
			 "pair. "
			 "Equal depths retain the background. "
			 "Transparent mode blends straight-alpha foreground in front of opaque depth and preserves "
			 "that "
			 "depth. "
			 "Apply transparent layers back to front, then spatial lenses.",
			 false,
			 "depth-compose.frag"},

			{"eye-image",
			 "Remote eye image",
			 C::Composite,
			 S::View,
			 {},
			 {{"colour", K::Colour, RGBA16, true, "Owned destination HDR radiance."},
			  {"depth", K::Colour, R32, false, "Paired camera-forward depth; zero means no surface."},
			  {"normal", K::Colour, LDR, false, "Retained native normal and validity."},
			  {"ambient-response",
			   K::Colour,
			   F::RGBA32F,
			   false,
			   "Retained ambient response and original AO."},
			  {"lighting-baseline", K::Colour, F::RGBA32F, false, "Retained unrounded room lighting."},
			  {"directional-response",
			   K::Colour,
			   F::RGBA32F,
			   false,
			   "Retained directional response and shadow visibility."}},
			 "Copies the viewport's owned image before local tone mapping and interface composition. "
			 "The selected scope and projection must match the capture. Seam projection supplies an "
			 "intermediate for mapped body composition; opaque lighting precedes later scene effects.",
			 true},

			{"tonemap",
			 "Tone map",
			 C::Composite,
			 S::View,
			 {{"colour", K::Texture, RGBA16, true, "The HDR frame."},
			  {"bloom", K::Texture, F::RGBA16F, false, "Composited while we are here."},
			  {"exposure", K::Buffer, RG16, false, "How much to scale by."},
			  {"lut", K::Texture, RGBA8, false, "A colour grade."}},
			 {{"colour", K::Colour, LDR, true, "Display range."}},
			 "HDR to display, with bloom and grading folded in so the frame is read "
			 "once.",
			 false,
			 "tonemap.frag"},

			{"bounced-light",
			 "Bounced light",
			 C::Composite,
			 S::View,
			 {{"colour", K::Colour, RGBA16, true, "The lit frame, whose surfaces give the light."},
			  {"depth", K::Texture, R32, true, "Linear depth."},
			  {"normal", K::Texture, LDR, true, "World normals."},
			  {"material", K::Texture, RGBA8, true, "Roughness, metalness and baked occlusion."},
			  {"albedo", K::Texture, RGBA8, true, "Base colour, which the light takes on."},
			  {"occlusion", K::Texture, F::R8, false, "The share of the flat light the frame was lit with."}},
			 {{"colour", K::Colour, RGBA16, true, "The same image, drawn on in place."}},
			 "Puts light that has come off other surfaces in the place of the flat ambient light: that of "
			 "the baked `LightProbeVolume`s round a place, and what the surfaces in the picture give each "
			 "other. A metal that a baked `ReflectionProbe` reflects for keeps none of it. Wire the output "
			 "to the resource it reads. Free while `Lighting.BouncedLight` is off and no box of probes "
			 "is in view.",
			 false,
			 "bounced-light.frag"},

			{"screen-space-reflections",
			 "Screen-space reflections",
			 C::Composite,
			 S::View,
			 {{"colour", K::Colour, RGBA16, true, "The lit frame, which rays also sample."},
			  {"depth", K::Texture, R32, true, "Linear depth."},
			  {"normal", K::Texture, LDR, true, "World normals."},
			  {"material", K::Texture, RGBA8, true, "Roughness and metalness."},
			  {"albedo", K::Texture, RGBA8, true, "Base colour, which tints a metal's reflection."},
			  {"environment", K::Texture, RGBA16, false, "The sky a ray that hits nothing sees."},
			  {"rain", K::Buffer, F::R8, false, "Where rain reaches, so a puddle ripples."}},
			 {{"colour", K::Colour, RGBA16, true, "The same image, drawn on in place."}},
			 "Marches a depth pyramid from every smooth pixel and adds what it hits, or else what a baked "
			 "`ReflectionProbe` holds there. Wire the output to the resource it reads. Free while "
			 "`Lighting` asks for no reflections and no probe has a picture.",
			 false,
			 "ssr-composite.frag"},

			{"authored-passes",
			 "Authored passes",
			 C::Composite,
			 S::View,
			 {{"colour", K::Colour, RGBA16, true, "The scene image the passes draw over."},
			  {"depth", K::Texture, R32, true, "Linear depth."},
			  {"normal", K::Texture, LDR, false, "World normals."},
			  {"albedo", K::Texture, RGBA8, false, "Base colour."},
			  {"emissive", K::Texture, RGBA16, false, "Surface emission in linear HDR."}},
			 {{"colour", K::Colour, RGBA16, true, "The same image, drawn on in place."}},
			 "Runs the world's `RenderPass` instances of one stage, in their order. Wire the output to "
			 "the resource it reads. Free while the world has no pass of that stage."},

			{"water-simulate",
			 "Water simulation",
			 C::Draw,
			 S::View,
			 {},
			 // A token: the grids are the renderer's own, sized by their `WaterBody`.
			 {{"cells", K::Buffer, F::R8, true, "The depth and motion of every simulated body's cells."}},
			 "Steps the shallow water of each `Simulated` `WaterBody` toward what the authority sent, once "
			 "a frame. Free while the world has none, or while they are still.",
			 true},

			{"water-surface",
			 "Water surface",
			 C::Composite,
			 S::View,
			 {{"colour", K::Colour, RGBA16, true, "The lit scene, which the water bends and mirrors."},
			  {"depth", K::Depth, D24, true, "The scene depth the surface is hidden behind."},
			  {"linear-depth", K::Colour, R32, true, "The same depth, which says how deep the water is."},
			  {"environment", K::Texture, RGBA16, false, "The sky a reflection that hits nothing sees."},
			  {"shadow", K::Texture, D32, false, "The sun's shadow map."},
			  {"cells", K::Buffer, F::R8, false, "Simulated bodies' cells, if any were stepped."},
			  {"normal",
			   K::Texture,
			   F::RGB10A2,
			   false,
			   "The relief of the ground, which the shine of wet sand and the net of light follow."},
			  {"albedo",
			   K::Texture,
			   F::RGBA8,
			   false,
			   "The colour of the bed, which the sun's part of its light is told by."},
			  {"material", K::Texture, F::RGBA8, false, "The bed's roughness and metalness, for the same."},
			  {"emissive", K::Texture, RGBA16, false, "Light the bed sends itself, which no net lies on."}},
			 {{"colour", K::Colour, RGBA16, true, "The same image, drawn on in place."},
			  {"depth", K::Depth, D24, true, "The same depth, with the surface in it."},
			  {"linear-depth", K::Colour, R32, true, "The same linear depth, with the surface in it."}},
			 "Draws the world's `WaterBody` surfaces over the lit scene with refraction, absorption, "
			 "reflection and foam, and wets their shores. Wire each output to the resource it reads, "
			 "before the sky. Free while no water is in view.",
			 false,
			 "water-surface.frag"},

			{"water-motion",
			 "Water motion",
			 C::Composite,
			 S::View,
			 {{"linear-depth", K::Texture, R32, true, "The depth `water-surface` drew its surfaces into."},
			  {"velocity", K::Colour, RG16, false, "Screen motion drawn before the water was."}},
			 {{"mark",
			   K::Colour,
			   F::R8,
			   true,
			   "How much of a pixel moves with no motion vector to follow, for the `mark` of `upscale`."},
			  {"velocity", K::Colour, RG16, false, "The same motion, with the surfaces in it."}},
			 "Tells an upscaler where water moves by itself: ripples and waves that are seen and have "
			 "moved on. Wire `velocity` to the resource it reads where the motion was drawn before the "
			 "water. Clears its mark and draws nothing while no water is in view.",
			 false,
			 "water-motion.frag"},

			{"water-underwater",
			 "Underwater",
			 C::Composite,
			 S::View,
			 {{"colour", K::Colour, RGBA16, true, "The scene as the eye would see it in air."},
			  {"linear-depth", K::Texture, R32, true, "How much water is in front of it."}},
			 {{"colour", K::Colour, RGBA16, true, "The same image, drawn on in place."}},
			 "Absorbs and scatters light between an eye below a water surface and what it sees. Wire the "
			 "output to the resource it reads. Free while the eye is out of the water.",
			 false,
			 "water-underwater.frag"},

			{"adornments",
			 "Adornments",
			 C::Composite,
			 S::View,
			 {{"colour", K::Colour, LDR, true, "The finished display image."},
			  {"depth", K::Depth, D24, false, "The scene depth. Unwired, nothing hides an adornment."}},
			 {{"colour", K::Colour, LDR, true, "The same image, drawn on in place."}},
			 "Draws selection boxes and handle adornments over the display image, hidden behind the "
			 "scene unless they are always on top. Wire the output to the resource it reads, after "
			 "tone mapping and any antialiasing."},

			{"mirror-overlay",
			 "Mirror Overlay",
			 C::Composite,
			 S::View,
			 {{"colour", K::Texture, RGBA16, true, "The scene below the mirror panes."},
			  {"depth", K::Depth, D24, true, "The opaque scene depth."},
			  {"surface", K::Texture, RGBA16, false, "The captured mirror views."},
			  {"entities", K::Entities, F::R8, false, "The ordered mirror panes."},
			  {"instances", K::Buffer, F::R8, false, "The uploaded instance attributes."}},
			 {{"colour", K::Colour, RGBA16, true, "The scene with mirror panes composed."}},
			 "Projects each captured mirror view onto its pane before ordinary transparent geometry."},

			{"taa",
			 "Temporal AA",
			 C::Composite,
			 S::View,
			 {{"colour", K::Texture, LDR, true, "This frame."},
			  {"history", K::Texture, LDR, true, "Last frame's output."},
			  {"velocity", K::Texture, RG16, true, "Screen motion."}},
			 {{"colour", K::Colour, LDR, true, "Resolved."},
			  {"history", K::Colour, LDR, true, "Kept for next frame."}},
			 "Jittered accumulation. The more competent it is, the less it can be "
			 "abused to hide undersampling.",
			 false,
			 "taa.frag"},

			{"fxaa",
			 "FXAA",
			 C::Composite,
			 S::View,
			 {{"colour", K::Texture, LDR, true, "The tone-mapped frame."}},
			 {{"colour", K::Colour, LDR, true, "Edge-smoothed."}},
			 "Single-pass luminance edge search for a low-cost spatial antialiasing choice.",
			 false,
			 "fxaa.frag"},

			{"smaa-edges",
			 "SMAA edges",
			 C::Composite,
			 S::View,
			 {{"colour", K::Texture, LDR, true, "The tone-mapped frame."}},
			 {{"edges", K::Colour, F::RG8, true, "A two-channel edge mask."}},
			 "First of three. Writes the stencil so the blend pass can skip "
			 "everything it did not touch.",
			 false,
			 "smaa-edges.frag"},

			{"smaa-blend",
			 "SMAA blend",
			 C::Composite,
			 S::View,
			 {{"edges", K::Texture, F::RG8, true, "The edge mask."}},
			 {{"weights", K::Colour, RGBA8, true, "Blending weights."}},
			 "Second of three.",
			 false,
			 "smaa-blend.frag"},

			{"smaa-resolve",
			 "SMAA resolve",
			 C::Composite,
			 S::View,
			 {{"colour", K::Texture, LDR, true, "The tone-mapped frame."},
			  {"weights", K::Texture, RGBA8, true, "Blending weights."}},
			 {{"colour", K::Colour, LDR, true, "Edge-smoothed."}},
			 "Third of three.",
			 false,
			 "smaa-resolve.frag"},

			{"sharpen",
			 "Sharpen",
			 C::Composite,
			 S::View,
			 {{"colour", K::Texture, LDR, true, "The frame."}},
			 {{"colour", K::Colour, LDR, true, "Sharpened."}},
			 "Contrast-adaptive sharpening, to claw back what a temporal resolve "
			 "blurred.",
			 false,
			 "sharpen.frag"},

			{"grade",
			 "Grade",
			 C::Composite,
			 S::View,
			 {{"colour", K::Texture, LDR, true, "The frame."},
			  {"lut", K::Texture, RGBA8, false, "A lookup table."}},
			 {{"colour", K::Colour, LDR, true, "Graded."}},
			 "Vignette, grain, chromatic aberration and a LUT. One pass, because "
			 "each of them alone is a full-screen read.",
			 false,
			 "grade.frag"},

			{"separate",
			 "Separate channels",
			 C::Composite,
			 S::View,
			 {{"source", K::Texture, RGBA16, true, "Any image."}},
			 {{"r", K::Colour, F::R16F, true, "Red."},
			  {"g", K::Colour, F::R16F, true, "Green."},
			  {"b", K::Colour, F::R16F, true, "Blue."},
			  {"a", K::Colour, F::R16F, true, "Alpha."}},
			 "Splits a target into channels. How an empty alpha becomes visible "
			 "without a capture tool."},

			{"combine",
			 "Combine channels",
			 C::Composite,
			 S::View,
			 {{"r", K::Texture, F::R16F, true, "Red."},
			  {"g", K::Texture, F::R16F, true, "Green."},
			  {"b", K::Texture, F::R16F, true, "Blue."},
			  {"a", K::Texture, F::R16F, false, "Alpha."}},
			 {{"colour", K::Colour, RGBA16, true, "The packed image."}},
			 "The other half of Separate."},

			// --- resample --------------------------------------------------------
			{"scale",
			 "Scale",
			 C::Composite,
			 S::View,
			 {{"source", K::Texture, RGBA16, true, "What to resample."}},
			 {{"colour", K::Colour, RGBA16, true, "At the declared size."}},
			 "To a fraction or an absolute size. The node that makes resolution "
			 "something an author sets."},

			{"reduce-chain",
			 "Reduce",
			 C::Composite,
			 S::Frame,
			 {{"source", K::Texture, RGBA16, true, "What to reduce."}},
			 {{"result", K::Storage, RG16, true, "Down to 1x1, if asked."}},
			 "Repeated halving to a fixed size. One node, not seven, because "
			 "nobody wires the intermediate steps by hand."},

			{"upscale",
			 "Upscale",
			 C::Composite,
			 S::View,
			 {{"source", K::Texture, RGBA16, true, "The scene in linear light, at the drawn size."},
			  {"depth", K::Texture, D24, false, "The opaque hardware depth. Temporal methods need it."},
			  {"velocity", K::Texture, RG16, false, "Screen motion. Temporal methods need it."},
			  {"opaque",
			   K::Texture,
			   RGBA16,
			   false,
			   "The scene before translucency. Where it differs from the source, history counts for "
			   "less."},
			  {"mark",
			   K::Texture,
			   F::R8,
			   false,
			   "What moves without motion vectors, such as water: 0 keeps the history, 1 counts it "
			   "least."},
			  {"glass",
			   K::Texture,
			   RGBA16,
			   false,
			   "What rays found at the glass. Glass that shows it keeps its history as a solid does."}},
			 {{"colour", K::Colour, RGBA16, true, "The scene at the view's size."}},
			 "Splits a view in two: every image drawn before this node is held at `scale` times the "
			 "view's size, and every node after it works at the full size. A temporal method also "
			 "jitters the camera and keeps a history for each view.",
			 false,
			 "temporal-upscale.comp"},

			{"pack-channels",
			 "Pack channels",
			 C::Composite,
			 S::View,
			 {{"r", K::Texture, F::R32F, true, "Retained source plane for output R."},
			  {"g", K::Texture, F::R8, true, "Retained source plane for output G."},
			  {"b", K::Texture, F::RGBA8, true, "Retained source plane for output B."},
			  {"a", K::Texture, F::RGBA8, true, "Retained source plane for output A."}},
			 {{"packed", K::Colour, F::RGBA32F, true, "Four selected source components as float32."}},
			 "Copies one selected component from each native texture into RGBA32F. The R input sets the "
			 "output extent; "
			 "each source uses pixel-center nearest selection.",
			 false,
			 "pack-channels.frag"},

			{"blit",
			 "Blit",
			 C::Composite,
			 S::View,
			 {{"source", K::Texture, RGBA16, true, "What to copy."}},
			 {{"colour", K::Colour, RGBA16, true, "The copy."}},
			 "A straight copy. Its own kind so that a copy done as a full-screen "
			 "triangle shows up as the mistake it is.",
			 false,
			 "blit.frag"},

			{"clear",
			 "Clear",
			 C::Composite,
			 S::View,
			 {},
			 {{"target", K::Colour, RGBA16, true, "Cleared to a constant."}},
			 "Explicit, because an implicit clear is a cost nobody sees and "
			 "sometimes a cost nobody needs.",
			 true},

			{"dispatch",
			 "Compute",
			 C::Composite,
			 S::View,
			 {{"source", K::Texture, RGBA16, false, "Whatever it reads."}},
			 {{"result", K::Storage, RGBA16, true, "Whatever it writes."}},
			 "A named or live GLSL compute shader. Sampled inputs use set 0, storage "
			 "outputs use set 1, and `local.x/y/z` must match the shader. Target mode "
			 "covers the output; groups mode uses `dispatch.x/y/z`."},

			// --- interface and output ---------------------------------------------
			{"overlay",
			 "Image Overlay",
			 C::Interface,
			 S::Frame,
			 {{"scene", K::Texture, LDR, true, "The image below."},
			  {"interface", K::Texture, LDR, false, "The image above."}},
			 {{"image", K::Colour, LDR, true, "The composed image."}},
			 "Composes an in-game interface image over a scene image. Debug drawing joins the "
			 "same composition instead of bypassing the graph."},

			{"interface",
			 "Interface Image",
			 C::Interface,
			 S::Frame,
			 {},
			 {{"image", K::Colour, F::RGBA8_SRGB, true, "The in-game widget tree on transparency."}},
			 "Renders the in-game widget tree to a transparent image for a compositor. "
			 "Studio chrome is a host overlay outside the universe graph.",
			 true},

			{"present",
			 "Scene Image",
			 C::Output,
			 S::Frame,
			 {{"image", K::Texture, LDR, true, "Any image produced by the view graph."}},
			 {{"image", K::Colour, LDR, true, "The scene image at frame resolution."}},
			 "Turns any view image, including depth and intermediate targets, into the "
			 "scene image consumed by frame compositors."},

			// --- the entity flow ---------------------------------------------
			//
			// **What a pass draws, as wires.** Everything above describes what is
			// drawn *into*; these describe what goes in. They carry
			// `ResourceKind::Entities` - a list of indices into the view's draw
			// list - and every one of them is list-in, list-out, so they compose
			// in any order somebody wires them.
			{"raster",
			 "Custom raster",
			 C::Composite,
			 S::View,
			 {{"source", K::Texture, RGBA16, false, "What it samples, in slot order."},
			  {"second", K::Texture, RGBA16, false, "A second input, if the shader takes one."}},
			 {{"colour", K::Colour, RGBA16, true, "Whatever it drew."}},
			 "A fullscreen pass running a named or live GLSL fragment shader. Inputs "
			 "are samplers in set 2 and slot order. Set 3 binding 0 is the engine's "
			 "camera, target and time block. The renderer builds and caches the "
			 "pipeline, then draws one fullscreen triangle. "
			 "Two of these are one kind and two pipelines, which is what node "
			 "parameters are for."},

			{"world",
			 "World",
			 C::Draw,
			 S::World,
			 {},
			 {{"entities", K::Entities, F::R8, true, "Everything this world put in the frame."}},
			 "The world this view belongs to, as a source of geometry. **Where a "
			 "frame of several worlds starts**: each world's shared work runs "
			 "once for it, and what comes out of here is that world's draw list "
			 "rather than the frame's.",
			 true},

			{"camera",
			 "Camera",
			 C::Draw,
			 S::View,
			 {},
			 {{"camera", K::Camera, F::R8, true, "Where this view looks from."}},
			 "The view's own eye, as a value. What a filter culls against and "
			 "what a colour pass projects with, when nothing says otherwise.",
			 true},

			{"light-camera",
			 "Light camera",
			 C::Draw,
			 S::World,
			 {{"entities", K::Entities, F::R8, false, "What the light must cover."}},
			 {{"camera", K::Camera, F::R8, true, "The light's fitted viewpoint."}},
			 "The sun, fitted to the bound of what it is given. **This is what "
			 "makes 'do not frustum cull the shadow pass' sayable as something "
			 "better** - cull against the light's box instead, which drops what "
			 "casts into nothing rather than keeping everything.",
			 true},

			{"entities",
			 "Entities",
			 C::Draw,
			 S::View,
			 {},
			 {{"entities", K::Entities, F::R8, true, "Every instance this view was given."}},
			 "The source: the whole draw list, before anything has filtered it. "
			 "Everything that draws geometry ultimately reads from one of these.",
			 true},

			{"cull-frustum",
			 "Frustum cull",
			 C::Draw,
			 S::View,
			 {{"entities", K::Entities, F::R8, true, "What to consider."},
			  {"camera", K::Camera, F::R8, false, "Whose frustum. Unwired, the view's own eye."}},
			 {{"entities", K::Entities, F::R8, true, "What the camera can see."}},
			 "Drops what the view frustum does not contain. The single most "
			 "valuable filter, and the one a shadow pass must not have - a caster "
			 "off screen still shadows into it."},

			{"cull-distance",
			 "Distance cull",
			 C::Draw,
			 S::View,
			 {{"entities", K::Entities, F::R8, true, "What to consider."},
			  {"camera", K::Camera, F::R8, false, "Where to measure from. Unwired, the view's own eye."}},
			 {{"entities", K::Entities, F::R8, true, "What is near enough."}},
			 "Drops what is further than a radius. Unconfigured it keeps "
			 "everything, because a node somebody has not set up should be a "
			 "no-op rather than an empty frame."},

			{"filter-tag",
			 "Tag filter",
			 C::Draw,
			 S::View,
			 {{"entities", K::Entities, F::R8, true, "What to consider."}},
			 {{"entities", K::Entities, F::R8, true, "What carries the tag."}},
			 "Keeps what matches a tag mask. How a pass draws one layer of a "
			 "scene - the casters, the mirrors, the terrain - without the scene "
			 "having to be split up to say so."},

			{"order-draw",
			 "Order for drawing",
			 C::Draw,
			 S::View,
			 {{"entities", K::Entities, F::R8, true, "What to order."},
			  {"camera",
			   K::Camera,
			   F::R8,
			   false,
			   "Who the back-to-front sort is for. Unwired, the view's own eye."}},
			 {{"entities", K::Entities, F::R8, true, "Opaque first, then blended back to front."}},
			 "Sorts a list the way a colour pass needs it. A depth-only pass does "
			 "not need this and should not pay for it."},

			{"mesh-residency",
			 "Mesh residency",
			 C::Draw,
			 S::World,
			 {},
			 {{"meshes", K::Buffer, F::R8, true, "The resident mesh vertex and index ranges."}},
			 "Admits pending mesh ranges and records their delta into this frame's command buffer. "
			 "The graph owns the transfer, so a draw cannot observe a newly-resolved range before its "
			 "bytes.",
			 true},

			{"delta-upload",
			 "Upload draw deltas",
			 C::Draw,
			 S::View,
			 {{"meshes", K::Buffer, F::R8, true, "Resident mesh ranges required by the draw list."},
			  {"entities", K::Entities, F::R8, true, "What to put in the buffer."}},
			 {{"instances", K::Buffer, F::R8, true, "The per-instance attributes, on the GPU."}},
			 "Puts a list's changed instance, skin, indirect, ribbon, and overlay rows where the GPU can "
			 "read them. **The join "
			 "between what a pipeline decided and what it draws** - a filter "
			 "upstream of one of these changes the frame; a filter with none "
			 "downstream changes a list nobody reads."},

			{"select-lod",
			 "Select authored LOD",
			 C::Draw,
			 S::View,
			 {{"instances", K::Buffer, F::R8, true, "Packed level rows and zeroed indirect draws."},
			  {"camera", K::Camera, F::R8, false, "The view used to measure projected pixel area."}},
			 {{"instances", K::Buffer, F::R8, true, "The same rows with one mesh level enabled."}},
			 "Chooses one of four authored meshes per visual on the GPU from projected pixels per "
			 "triangle. No selected level returns to the CPU."},

			{"output-image",
			 "Output Image",
			 C::Output,
			 S::Frame,
			 {{"image", K::Texture, LDR, true, "Any image to put on the display."}},
			 {},
			 "The one terminal display sink. Colour, depth, storage and intermediate "
			 "images can all end here; image conversion happens while presenting it.",
			 false},

			{"overdraw",
			 "Overdraw",
			 C::Draw,
			 S::View,
			 {},
			 {{"overdraw", K::Colour, F::R8, true, "Fragments per pixel, one step of 1/255 each."}},
			 "Counts how many times each pixel would be shaded, by drawing the "
			 "camera's whole list with the depth test off. Fault 9 of the eleven, "
			 "and the only one no reading of the graph can answer - overdraw is a "
			 "property of what the geometry happens to overlap.",
			 true},

			{"viewer",
			 "Viewer",
			 C::Output,
			 S::Frame,
			 {{"source", K::Texture, RGBA16, true, "Anything at all."}},
			 {},
			 "Shows whatever is wired into it. Attach one to any wire to see what "
			 "is on it - inspection as a node, which is Blender's idea and a good "
			 "one."},

			{"capture",
			 "Capture",
			 C::Output,
			 S::Frame,
			 {{"source", K::Texture, LDR, true, "The frame to write out."},
			  {"depth", K::Colour, F::R32F, false, "Optional camera-forward depth paired with the frame."},
			  {"normal", K::Colour, F::RGB10A2, false, "Native room normal and validity paired with depth."},
			  {"ambient-response",
			   K::Colour,
			   F::RGBA32F,
			   false,
			   "Ambient response and original sampled SSAO."},
			  {"lighting-baseline",
			   K::Colour,
			   F::RGBA32F,
			   false,
			   "Unrounded lighting paired with the ambient planes."},
			  {"directional-response",
			   K::Colour,
			   F::RGBA32F,
			   false,
			   "Optional directional response and shadow visibility paired with the ambient planes."}},
			 {},
			 "Writes a frame to a file. What --capture does today, as a node."},
		};

		std::vector<NodeKindSpec> made;
		made.reserve(table.size());
		for (const Kind &row : table) {
			NodeKindSpec spec;
			spec.Kind = core::Name(row.Name);
			spec.Label = row.Label;
			spec.Summary = row.Summary;
			spec.Category = row.Category;
			spec.Scope = row.Scope;
			spec.Source = row.Source;
			spec.DefaultShader = row.Shader;
			if (spec.Kind == core::Name("last-frame")) {
				spec.Lifetime = ResourceLifetime::History;
				spec.HistoryReads = 1;
			}

			const auto fill = [](const std::vector<Port> &from, std::vector<PortSpec> &into) {
				for (const Port &port : from) {
					PortSpec filled;
					filled.Name = core::Name(port.Name);
					filled.Kind = port.Kind;
					filled.Format = port.Format;
					filled.Required = port.Required;
					filled.Summary = port.Summary;
					filled.InternalUse = port.InternalUse;
					into.push_back(std::move(filled));
				}
			};
			fill(row.Inputs, spec.Inputs);
			fill(row.Outputs, spec.Outputs);
			AddExecutionMetadata(spec);
			AddPrecisionParameters(spec);
			BuildDeclaration(spec);
			made.push_back(std::move(spec));
		}
		return made;
	}

	static const std::vector<NodeKindSpec> &BuiltinKinds() {
		static const std::vector<NodeKindSpec> kinds = MakeBuiltinKinds();
		return kinds;
	}

	const NodeKindSpec *FindNodeKind(core::Name kind) {
		if (const NodeKindSpec *registered = NodeCatalogue::Find(kind)) return registered;
		for (const NodeKindSpec &builtin : BuiltinKinds())
			if (builtin.Kind == kind) return &builtin;
		return nullptr;
	}

	void RegisterRenderNodeKinds() {
		Table &registry = Kinds();
		uint64_t startRevision;
		{
			const std::lock_guard<std::mutex> held(registry.Guard);
			if (registry.BuiltinsCanonical) return;
			startRevision = registry.Revision;
		}

		uint64_t installed = 0;
		for (const NodeKindSpec &builtin : BuiltinKinds())
			if (NodeCatalogue::Register(builtin)) ++installed;
		{
			const std::lock_guard<std::mutex> held(registry.Guard);
			// Only this invocation may have changed the registry during the
			// rebuild, or a concurrent replacement could have won after its row.
			if (!registry.RevisionExhausted && installed == BuiltinKinds().size() &&
				registry.Revision - startRevision == installed) {
				registry.BuiltinsCanonical = true;
			}
		}
	}
}

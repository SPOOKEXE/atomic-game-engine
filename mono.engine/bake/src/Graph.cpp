#include <engine/assets/Builtin.hpp>
#include <engine/assets/MeshDecimate.hpp>
#include <engine/assets/Resample.hpp>
#include <engine/bake/Graph.hpp>
#include <engine/bake/Image.hpp>
#include <engine/bake/Model.hpp>
#include <engine/bakegraph/Schema.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/Clock.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/graphcore/Compile.hpp>

#include <algorithm>
#include <cmath>

namespace engine::bake {

	namespace {
		const Payload EMPTY;

		bool IsInput(NodeKind kind) {
			return kind == NodeKind::Source || kind == NodeKind::Builtin;
		}
	}

	NodeId Graph::Append(Node node) {
		if (Nodes.size() >= MAXIMUM_NODES) {
			// The caller gets an invalid id it may not check, and the pipeline
			// then bakes with a node silently missing from it.
			ENGINE_WARN("bake graph is at its {} node cap; the node was not appended", MAXIMUM_NODES);
			return {};
		}
		Nodes.push_back(std::move(node));

		// Ids are one-based so that a default-constructed `NodeId` names no
		// node rather than the first one - the same reason `RequestId::NONE` is
		// zero.
		return NodeId{static_cast<uint32_t>(Nodes.size())};
	}

	NodeId Graph::AddSource(std::string_view name, std::span<const std::byte> bytes) {
		Node node;
		node.Kind = NodeKind::Source;
		node.Name.assign(name);
		node.Result.Bytes.assign(bytes.begin(), bytes.end());
		return Append(std::move(node));
	}

	NodeId Graph::AddBuiltin(std::string_view name) {
		assets::BuiltinMesh mesh = assets::BuiltinMesh::Cube;
		if (!assets::BuiltinFromName(name, mesh)) {
			return {};
		}

		Node node;
		node.Kind = NodeKind::Builtin;
		node.Name.assign(name);
		return Append(std::move(node));
	}

	NodeId Graph::Add(NodeKind kind) {
		if (!IsBareNode(kind)) {
			// Parameterised kinds need their own overload so a default cannot
			// become an authored value. The closed list also refuses an unknown
			// tag before it can pass through evaluation as an identity node.
			return {};
		}
		Node node;
		node.Kind = kind;
		return Append(std::move(node));
	}

	NodeId Graph::AddFit(float size) {
		Node node;
		node.Kind = NodeKind::Fit;
		node.Size = size;
		return Append(std::move(node));
	}

	NodeId Graph::AddScale(const core::Vector3 &amount) {
		Node node;
		node.Kind = NodeKind::Scale;
		node.Amount = amount;
		return Append(std::move(node));
	}

	NodeId Graph::AddResize(uint32_t width, uint32_t height) {
		Node node;
		node.Kind = NodeKind::Resize;
		node.Width = width;
		node.Height = height;
		return Append(std::move(node));
	}

	NodeId Graph::AddRasterize(uint32_t width, uint32_t height) {
		Node node;
		node.Kind = NodeKind::Rasterize;
		node.Width = width;
		node.Height = height;
		return Append(std::move(node));
	}

	NodeId Graph::AddRetime(float fps) {
		Node node;
		node.Kind = NodeKind::Retime;
		node.Size = fps;
		return Append(std::move(node));
	}

	NodeId Graph::AddFlipbook(uint8_t side, uint16_t frames, float fps) {
		Node node;
		node.Kind = NodeKind::Flipbook;
		node.FlipbookSide = side;
		node.FlipbookFrames = frames;
		node.Size = fps;
		return Append(std::move(node));
	}

	NodeId Graph::AddDecimate(float ratio) {
		Node node;
		node.Kind = NodeKind::Decimate;
		node.Size = ratio;
		return Append(std::move(node));
	}

	NodeId Graph::AddWrite(std::string_view name) {
		Node node;
		node.Kind = NodeKind::Write;
		node.Name.assign(name);
		return Append(std::move(node));
	}

	bool Graph::Connect(NodeId from, NodeId to) {
		if (!from.IsValid() || !to.IsValid() || from.Value > Nodes.size() || to.Value > Nodes.size()) {
			return false;
		}
		if (from == to) {
			return false;
		}

		Node &target = Nodes[to.Value - 1];
		const graphcore::NodeSchema *sourceSchema = NodeSchemaFor(Nodes[from.Value - 1].Kind);
		const graphcore::NodeSchema *targetSchema = NodeSchemaFor(target.Kind);
		if (sourceSchema == nullptr || targetSchema == nullptr) {
			return false;
		}
		const auto output = std::find_if(
			sourceSchema->Ports.begin(), sourceSchema->Ports.end(), [](const graphcore::PortSchema &port) {
				return port.Direction == graphcore::PortDirection::Output;
			}
		);
		const auto input = std::find_if(
			targetSchema->Ports.begin(), targetSchema->Ports.end(), [](const graphcore::PortSchema &port) {
				return port.Direction == graphcore::PortDirection::Input;
			}
		);
		if (output == sourceSchema->Ports.end() || input == targetSchema->Ports.end() ||
			input->MaximumConnections != 1 || target.Input.IsValid()) {
			return false;
		}

		// The cycle check, and it is a walk up rather than a search: a node has
		// at most one input, so the only way this wire closes a loop is if `to`
		// is already somewhere above `from`.
		NodeId walk = from;
		size_t steps = 0;
		while (walk.IsValid()) {
			if (walk == to) {
				return false;
			}
			if (++steps > Nodes.size()) {
				// Unreachable while every wire has passed this check, and a
				// cheap standing guarantee that a corrupted graph cannot make
				// this spin.
				return false;
			}
			walk = Nodes[walk.Value - 1].Input;
		}

		target.Input = from;
		return true;
	}

	bool Graph::Evaluate(size_t index, std::string &failure) {
		Node &node = Nodes[index];

		// **The one chokepoint every one of the nine decoders passes through.**
		// Timing here rather than in each format keeps one place to read, and
		// this is per asset rather than per frame - so a plain statement per
		// node is the right granularity.
		const uint64_t began = core::Clock::Nanoseconds();

		if (IsInput(node.Kind)) {
			if (node.Kind == NodeKind::Source) {
				node.Result.Kind = PayloadKind::Bytes;
				node.Result.Source = node.Name;
				return true;
			}

			assets::BuiltinMesh builtin = assets::BuiltinMesh::Cube;
			if (!assets::BuiltinFromName(node.Name, builtin)) {
				failure = "graph: unknown built-in mesh '" + node.Name + "'";
				return false;
			}
			node.Result.Kind = PayloadKind::Mesh;
			node.Result.Source = node.Name;
			node.Result.Mesh = assets::MakeBuiltin(builtin);
			return true;
		}

		if (!node.Input.IsValid()) {
			failure = "graph: a node has no input";
			return false;
		}

		// Copied rather than referenced: the input may fan out to several
		// consumers, and a processor writing through a reference would change
		// what its siblings see.
		const Payload &input = Nodes[node.Input.Value - 1].Result;
		Payload result = input;

		const auto wrongKind = [&failure, &input](const char *wanted) {
			failure = "graph: node wants " + std::string(wanted) + " and its input is '" + input.Source + "'";
			return false;
		};

		switch (node.Kind) {
		case NodeKind::Import: {
			if (input.Kind != PayloadKind::Bytes) {
				return wrongKind("bytes");
			}

			// **The image sniff runs first and the model sniff second**, and the
			// order matters for exactly one case: a `.gltf` is JSON and JSON is
			// text, so a model sniff that ran first on an arbitrary file would
			// claim anything beginning with a brace. An image signature is
			// unambiguous, so trying it first costs nothing and removes the
			// overlap.
			if (const ImageFormat sniffed = ImageFormatOfBytes(input.Bytes);
				sniffed != ImageFormat::Unknown) {
				// Which decoder claimed a file is the fact a wrong-looking
				// import needs first: a `.svg` holding a PNG decodes as a PNG
				// here, by design, and nothing else says so.
				ENGINE_DEBUG(
					"'{}' sniffed as {} from {} bytes", input.Source, Describe(sniffed), input.Bytes.size()
				);
				assets::TextureData texture;
				if (!ReadImage(input.Bytes, texture, failure)) {
					ENGINE_WARN("'{}' failed to decode: {}", input.Source, failure);
					return false;
				}
				result.Kind = PayloadKind::Texture;
				result.Texture = std::move(texture);
				result.Bytes.clear();
				break;
			}

			// **The name is asked for exactly one format, and only once the
			// bytes have said nothing.** An SVG is XML and carries no signature,
			// so nothing but its name can identify it - and a `<svg` or `<?xml`
			// prefix sniff would be the same mistake the paragraph above
			// describes, a claim over text that the next XML-shaped format would
			// walk into. A signature still wins, so a `.svg` holding a PNG
			// decoded as one above.
			if (ImageFormatOfName(input.Source) == ImageFormat::Svg) {
				failure = "graph: '" + input.Source +
						  "' is an svg, which states a coordinate system and no pixels - import it with "
						  "a rasterize node, which carries the size";
				return false;
			}

			ModelFormat format = ModelFormatOfName(input.Source);
			if (format == ModelFormat::Unknown) {
				format = ModelFormatOfBytes(input.Bytes);
			}
			if (format == ModelFormat::Unknown) {
				failure = "graph: '" + input.Source + "' is not a format this imports";
				return false;
			}

			ENGINE_DEBUG(
				"'{}' importing as {} from {} bytes", input.Source, Describe(format), input.Bytes.size()
			);

			ImportedModel model;
			if (!ReadModel(format, input.Bytes, model, failure)) {
				ENGINE_WARN("'{}' failed to import: {}", input.Source, failure);
				return false;
			}
			result.Kind = PayloadKind::Mesh;
			result.Mesh = std::move(model.Mesh);
			result.MaterialLibrary = std::move(model.MaterialLibrary);
			result.Bytes.clear();
			break;
		}
		case NodeKind::Fit:
			if (input.Kind != PayloadKind::Mesh) {
				return wrongKind("a mesh");
			}
			if (!FitMesh(result.Mesh, node.Size)) {
				failure = "graph: '" + input.Source + "' cannot be fitted - it has no extent";
				return false;
			}
			break;
		case NodeKind::Scale: {
			if (input.Kind != PayloadKind::Mesh) {
				return wrongKind("a mesh");
			}
			const float amount[3] = {node.Amount.X, node.Amount.Y, node.Amount.Z};
			for (assets::MeshVertex &vertex : result.Mesh.Vertices) {
				for (int axis = 0; axis < 3; axis++) {
					vertex.Position[axis] *= amount[axis];
				}
			}
			for (assets::MorphTarget &target : result.Mesh.Morphs) {
				for (assets::MorphDelta &delta : target.Deltas) {
					for (int axis = 0; axis < 3; axis++) {
						delta.Position[axis] *= amount[axis];
					}
				}
			}

			// **A non-uniform scale invalidates the normals**, so they are
			// rebuilt rather than left pointing where the unscaled surface
			// faced. A uniform one does not, and rebuilding anyway would turn a
			// flat-shaded model smooth as a side effect of resizing it.
			if (amount[0] != amount[1] || amount[1] != amount[2]) {
				SmoothNormals(result.Mesh);
			}
			result.Mesh.ComputeBounds();
			break;
		}
		case NodeKind::Smooth:
			if (input.Kind != PayloadKind::Mesh) {
				return wrongKind("a mesh");
			}
			SmoothNormals(result.Mesh);
			break;
		case NodeKind::Rasterize: {
			if (input.Kind != PayloadKind::Bytes) {
				return wrongKind("bytes");
			}

			// **A format that already has pixels is refused here rather than
			// handed to an XML parser**, which would fail somewhere inside a
			// PNG's compressed data with a message about markup. This node is
			// for the one format with no size of its own.
			const ImageFormat sniffed = ImageFormatOfBytes(input.Bytes);
			if (sniffed != ImageFormat::Unknown) {
				failure = "graph: '" + input.Source + "' is a " + std::string(Describe(sniffed)) +
						  " and already has a size - import it, and resize it if it is the wrong one";
				return false;
			}

			assets::TextureData texture;
			if (!RasterizeSvg(input.Bytes, node.Width, node.Height, texture, failure)) {
				return false;
			}
			result.Kind = PayloadKind::Texture;
			result.Texture = std::move(texture);
			result.Bytes.clear();
			break;
		}
		case NodeKind::Resize: {
			if (input.Kind != PayloadKind::Texture) {
				return wrongKind("a texture");
			}
			assets::TextureData resized;
			if (!assets::ResizeImage(input.Texture, node.Width, node.Height, resized)) {
				failure = "graph: '" + input.Source + "' cannot be resized to that size";
				return false;
			}
			result.Texture = std::move(resized);
			break;
		}
		case NodeKind::Opaque:
			if (input.Kind != PayloadKind::Texture) {
				return wrongKind("a texture");
			}
			if (result.Texture.Format == assets::TextureFormat::RGBA8) {
				for (size_t pixel = 3; pixel < result.Texture.Pixels.size(); pixel += 4) {
					result.Texture.Pixels[pixel] = std::byte{255};
				}
			}
			break;
		case NodeKind::Mipmap:
			if (input.Kind != PayloadKind::Texture) {
				return wrongKind("a texture");
			}
			// **Last of the texture nodes, and the graph does not enforce it.**
			// A resize after this one drops the chain and an opaque pass after it
			// would leave the levels' alpha as it was, so the order is the
			// pipeline's to get right - `Bake.cpp` puts it immediately before the
			// write for that reason.
			if (!assets::BuildMipChain(result.Texture)) {
				failure = "graph: '" + input.Source + "' cannot carry a mip chain";
				return false;
			}
			break;
		case NodeKind::Retime:
			if (input.Kind != PayloadKind::Texture) {
				return wrongKind("a texture");
			}
			if (!result.Texture.FlipbookFrameDurations.empty()) {
				if (!std::isfinite(node.Size) || node.Size <= 0.0f) {
					failure = "graph: '" + input.Source + "' needs a finite positive flipbook rate";
					return false;
				}
				const auto &durations = result.Texture.FlipbookFrameDurations;
				double total = 0.0;
				for (const float duration : durations)
					total += duration;
				const double target = static_cast<double>(durations.size()) / node.Size;
				const double scale = target / total;
				std::vector<float> retimed;
				retimed.reserve(durations.size());
				float end = 0.0f;
				for (const float duration : durations) {
					const float changed = static_cast<float>(duration * scale);
					const float next = end + changed;
					if (!std::isfinite(changed) || changed <= 0.0f || !std::isfinite(next) || next <= end) {
						failure = "graph: '" + input.Source + "' retime loses a frame duration";
						return false;
					}
					retimed.push_back(changed);
					end = next;
				}
				result.Texture.FlipbookFrameDurations = std::move(retimed);
				break;
			}
			// **Only a flipbook is retimed.** A frame rate on a still image is
			// a number nothing would read, and stamping one would make
			// `TextureData::IsFlipbook` - which asks about the grid, not the
			// rate - the only thing keeping them apart.
			if (node.Size > 0.0f && result.Texture.IsFlipbook()) {
				result.Texture.FlipbookFrameRate = node.Size;
			}
			break;
		case NodeKind::Flipbook: {
			if (input.Kind != PayloadKind::Texture) {
				return wrongKind("a texture");
			}

			// Static atlas metadata is only meaningful for the RGBA texture that a
			// particle shader samples. A mask has no alpha lane to preserve, and an
			// existing flipbook has source animation facts this node must not erase.
			const uint32_t side = node.FlipbookSide;
			const uint32_t cells = side * side;
			const bool powerOfTwoSide = side == 1 || side == 2 || side == 4 || side == 8 || side == 16;
			if (result.Texture.Format != assets::TextureFormat::RGBA8 || result.Texture.IsFlipbook() ||
				!powerOfTwoSide || node.FlipbookFrames == 0 || node.FlipbookFrames > cells ||
				!std::isfinite(node.Size) || node.Size <= 0.0f || node.Size >= 1000.0f ||
				result.Texture.Width % side != 0 || result.Texture.Height % side != 0) {
				failure = "graph: '" + input.Source + "' is not a valid static RGBA flipbook atlas";
				return false;
			}

			result.Texture.FlipbookSide = node.FlipbookSide;
			result.Texture.FlipbookFrames = node.FlipbookFrames;
			result.Texture.FlipbookFrameRate = node.Size;
			break;
		}
		case NodeKind::Decimate:
			if (input.Kind != PayloadKind::Mesh) {
				return wrongKind("a mesh");
			}
			if (!assets::DecimateMesh(input.Mesh, node.Size, result.Mesh)) {
				failure = "graph: '" + input.Source + "' cannot be decimated to that ratio";
				return false;
			}
			break;
		case NodeKind::Write: {
			core::ByteWriter writer;
			BakedAsset baked;
			baked.Name = node.Name;

			if (input.Kind == PayloadKind::Mesh) {
				if (!assets::Mesh::Write(writer, input.Mesh)) {
					failure = "graph: '" + node.Name + "' is not a mesh the format can hold";
					return false;
				}
				baked.Kind = assets::AssetKind::Mesh;
			} else if (input.Kind == PayloadKind::Texture) {
				if (!assets::Texture::Write(writer, input.Texture)) {
					failure = "graph: '" + node.Name + "' is not a texture the format can hold";
					return false;
				}
				baked.Kind = assets::AssetKind::Texture;
			} else {
				return wrongKind("a mesh or a texture");
			}

			const std::span<const std::byte> bytes = writer.Bytes();
			baked.Bytes.assign(bytes.begin(), bytes.end());
			Exports.push_back(std::move(baked));

			// A write passes its input through unchanged, so a chain may write
			// a mesh and then go on doing something else with it.
			break;
		}
		case NodeKind::Source:
		case NodeKind::Builtin:
			break;
		}

		node.Result = std::move(result);

		// Per node and per asset, not per frame. The histogram is what says
		// which decoder a slow bake is spending its time in.
		const uint64_t elapsed = core::Clock::Nanoseconds() - began;
		core::Metrics::ObserveTime("bake.node", elapsed);
		ENGINE_TRACE("node {} took {} ms", index, static_cast<double>(elapsed) / 1.0e6);
		return true;
	}

	bool Graph::Run(std::string &failure) {
		Exports.clear();
		for (Node &node : Nodes) {
			node.Result.Kind = PayloadKind::None;
		}

		std::vector<graphcore::Dependency> dependencies;
		dependencies.reserve(Nodes.size());
		for (size_t index = 0; index < Nodes.size(); ++index) {
			const NodeId input = Nodes[index].Input;
			if (input.IsValid()) {
				dependencies.push_back({input.Value - 1, static_cast<graphcore::NodeIndex>(index)});
			}
		}
		const graphcore::Limits limits{
			.MaximumNodes = MAXIMUM_NODES,
			.MaximumConnections = MAXIMUM_NODES,
			.MaximumSchemas = 0,
			.MaximumPorts = 0,
			.MaximumIdentityBytes = 0,
		};
		graphcore::Topology topology;
		graphcore::Diagnostic diagnostic;
		const graphcore::CompileStatus status = graphcore::CompileDependencies(
			Nodes.size(), dependencies, limits, topology, diagnostic, graphcore::OrderPolicy::AuthoredSweep
		);
		if (status != graphcore::CompileStatus::Ok) {
			if (status == graphcore::CompileStatus::Cycle) {
				ENGINE_ERROR("a cycle survived the wiring check");
				failure = "graph: a cycle survived the wiring check";
			} else {
				failure = "graph: dependency compilation failed: " + std::string(graphcore::Describe(status));
			}
			return false;
		}
		for (const graphcore::NodeIndex index : topology.Order) {
			if (!Evaluate(index, failure)) {
				// Earlier write nodes may have produced bytes before a later chain
				// refused its input; a caller cannot publish that partial bake.
				Exports.clear();
				return false;
			}
		}
		return true;
	}

	const Payload &Graph::Output(NodeId node) const {
		if (!node.IsValid() || node.Value > Nodes.size()) {
			return EMPTY;
		}
		return Nodes[node.Value - 1].Result;
	}

	std::span<const BakedAsset> Graph::Baked() const {
		return Exports;
	}

	size_t Graph::NodeCount() const {
		return Nodes.size();
	}
}

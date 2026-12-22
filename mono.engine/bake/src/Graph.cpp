#include <engine/assets/Builtin.hpp>
#include <engine/assets/MeshDecimate.hpp>
#include <engine/assets/Resample.hpp>
#include <engine/bake/Flipbook.hpp>
#include <engine/bake/Graph.hpp>
#include <engine/bake/Image.hpp>
#include <engine/bake/Importer.hpp>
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

			const Importer *row = ImporterRegistry::BuiltIn().For(input.Source, input.Bytes);
			if (row != nullptr && row->Drawing) {
				failure = "graph: '" + input.Source + "' is an " + row->Name +
						  ", which states a coordinate system and no pixels - import it with a rasterize "
						  "node, which carries the size";
				return false;
			}
			if (row == nullptr || (!row->Image && !row->Model)) {
				failure = "graph: '" + input.Source + "' is not a format this imports";
				return false;
			}

			// Which reader claimed a file is the fact a wrong-looking import needs
			// first: a `.svg` holding a PNG is read as a PNG, by design.
			ENGINE_DEBUG("'{}' importing as {} from {} bytes", input.Source, row->Name, input.Bytes.size());
			ImportNote refused;
			bool read = false;
			if (row->Image) {
				result.Kind = PayloadKind::Texture;
				read = row->Image(input.Bytes, result.Texture, refused);
			} else {
				ImportedModel model;
				result.Kind = PayloadKind::Mesh;
				read = row->Model(input.Bytes, model, refused);
				for (const ImportNote &note : model.Notes)
					ENGINE_WARN("'{}' {}", input.Source, Text(note));
				result.Mesh = std::move(model.Mesh);
				result.MaterialLibrary = std::move(model.MaterialLibrary);
			}
			if (!read) {
				failure = Text(refused);
				ENGINE_WARN("'{}' failed to import: {}", input.Source, failure);
				return false;
			}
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

			// This node is for a format with no size of its own, and one that has
			// pixels says so better than an XML parser would.
			const Importer *row = ImporterRegistry::BuiltIn().For(input.Source, input.Bytes);
			if (row != nullptr && row->Image) {
				failure = "graph: '" + input.Source + "' is a " + row->Name +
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
			if (!RetimeFlipbook(result.Texture, node.Size, failure)) {
				failure = "graph: '" + input.Source + "': " + failure;
				return false;
			}
			break;
		case NodeKind::Flipbook:
			if (input.Kind != PayloadKind::Texture) {
				return wrongKind("a texture");
			}
			if (!MarkFlipbook(result.Texture, node.FlipbookSide, node.FlipbookFrames, node.Size, failure)) {
				failure = "graph: '" + input.Source + "': " + failure;
				return false;
			}
			break;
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

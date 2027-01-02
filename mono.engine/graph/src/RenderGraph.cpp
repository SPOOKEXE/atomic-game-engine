#include <engine/core/Log.hpp>
#include <engine/graph/RenderGraph.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <new>
#include <span>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace engine::graph {
	const char *Describe(ResourceKind kind) {
		switch (kind) {
		case ResourceKind::Colour:
			return "colour";
		case ResourceKind::Depth:
			return "depth";
		case ResourceKind::Texture:
			return "texture";
		case ResourceKind::Storage:
			return "storage";
		case ResourceKind::Buffer:
			return "buffer";
		case ResourceKind::Camera:
			return "camera";
		case ResourceKind::Entities:
			return "entities";
		}
		return "unknown";
	}

	const char *Describe(NodeScope scope) {
		switch (scope) {
		case NodeScope::Frame:
			return "frame";
		case NodeScope::World:
			return "world";
		case NodeScope::View:
			return "view";
		}
		return "?";
	}

	bool RunsPerView(NodeScope scope) {
		return scope == NodeScope::View;
	}

	namespace {
		struct FormatFacts {
			ResourceFormat Format;
			const char *Name;
			uint32_t Bits;
			uint32_t Channels;
			NumericClass Class;
		};

		// One row per format, in enum order, so the enum value is the index.
		constexpr auto FORMATS = [] {
			using Format = ResourceFormat;
			using Class = NumericClass;
			return std::to_array<FormatFacts>({
				{Format::R8, "R8", 8, 1, Class::Float},
				{Format::RG8, "RG8", 16, 2, Class::Float},
				{Format::RGBA8, "RGBA8", 32, 4, Class::Float},
				{Format::RGBA8_SRGB, "RGBA8_SRGB", 32, 4, Class::Float},
				{Format::RGB10A2, "RGB10A2", 32, 4, Class::Float},
				{Format::RG11B10F, "RG11B10F", 32, 3, Class::Float},
				{Format::R16F, "R16F", 16, 1, Class::Float},
				{Format::RG16F, "RG16F", 32, 2, Class::Float},
				{Format::RGBA16F, "RGBA16F", 64, 4, Class::Float},
				{Format::R32F, "R32F", 32, 1, Class::Float},
				{Format::R32U, "R32U", 32, 1, Class::Unsigned},
				{Format::RG32F, "RG32F", 64, 2, Class::Float},
				{Format::RGBA32F, "RGBA32F", 128, 4, Class::Float},
				{Format::D24S8, "D24S8", 32, 1, Class::Depth},
				{Format::D32F, "D32F", 32, 1, Class::Depth},
				// Amortised over a 4x4 block: eight bytes for BC1, sixteen for the rest.
				{Format::BC1_SRGB, "BC1_SRGB", 4, 3, Class::Float},
				{Format::BC3, "BC3", 8, 4, Class::Float},
				{Format::BC5, "BC5", 8, 2, Class::Float},
				{Format::BC7_SRGB, "BC7_SRGB", 8, 4, Class::Float},
				{Format::R16, "R16", 16, 1, Class::Float},
				{Format::RG16, "RG16", 32, 2, Class::Float},
				{Format::RGBA16, "RGBA16", 64, 4, Class::Float},
				{Format::R8_SNORM, "R8_SNORM", 8, 1, Class::Float},
				{Format::RG8_SNORM, "RG8_SNORM", 16, 2, Class::Float},
				{Format::RGBA8_SNORM, "RGBA8_SNORM", 32, 4, Class::Float},
				{Format::R16_SNORM, "R16_SNORM", 16, 1, Class::Float},
				{Format::RG16_SNORM, "RG16_SNORM", 32, 2, Class::Float},
				{Format::RGBA16_SNORM, "RGBA16_SNORM", 64, 4, Class::Float},
				{Format::R8U, "R8U", 8, 1, Class::Unsigned},
				{Format::RG8U, "RG8U", 16, 2, Class::Unsigned},
				{Format::RGBA8U, "RGBA8U", 32, 4, Class::Unsigned},
				{Format::R16U, "R16U", 16, 1, Class::Unsigned},
				{Format::RG16U, "RG16U", 32, 2, Class::Unsigned},
				{Format::RGBA16U, "RGBA16U", 64, 4, Class::Unsigned},
				{Format::RG32U, "RG32U", 64, 2, Class::Unsigned},
				{Format::RGBA32U, "RGBA32U", 128, 4, Class::Unsigned},
				{Format::R8I, "R8I", 8, 1, Class::Signed},
				{Format::RG8I, "RG8I", 16, 2, Class::Signed},
				{Format::RGBA8I, "RGBA8I", 32, 4, Class::Signed},
				{Format::R16I, "R16I", 16, 1, Class::Signed},
				{Format::RG16I, "RG16I", 32, 2, Class::Signed},
				{Format::RGBA16I, "RGBA16I", 64, 4, Class::Signed},
				{Format::R32I, "R32I", 32, 1, Class::Signed},
				{Format::RG32I, "RG32I", 64, 2, Class::Signed},
				{Format::RGBA32I, "RGBA32I", 128, 4, Class::Signed},
				{Format::D16, "D16", 16, 1, Class::Depth},
			});
		}();

		consteval bool FormatsInOrder() {
			if constexpr (std::size(FORMATS) != static_cast<size_t>(LAST_RESOURCE_FORMAT) + 1) return false;
			for (size_t index = 0; index < std::size(FORMATS); ++index)
				if (static_cast<size_t>(FORMATS[index].Format) != index) return false;
			return true;
		}
		static_assert(FormatsInOrder(), "every ResourceFormat has a row, in enum order");

		const FormatFacts *Facts(ResourceFormat format) {
			const auto index = static_cast<size_t>(format);
			return index < std::size(FORMATS) ? &FORMATS[index] : nullptr;
		}
	}

	const char *Describe(ResourceFormat format) {
		const FormatFacts *facts = Facts(format);
		return facts == nullptr ? "?" : facts->Name;
	}

	bool ParseResourceFormat(std::string_view text, ResourceFormat &out) {
		for (const FormatFacts &facts : FORMATS) {
			if (text == facts.Name) {
				out = facts.Format;
				return true;
			}
		}
		return false;
	}

	uint32_t BitsPerPixel(ResourceFormat format) {
		const FormatFacts *facts = Facts(format);
		return facts == nullptr ? 32 : facts->Bits;
	}

	uint32_t ChannelCount(ResourceFormat format) {
		const FormatFacts *facts = Facts(format);
		return facts == nullptr ? 4 : facts->Channels;
	}

	bool HasAlpha(ResourceFormat format) {
		return ChannelCount(format) == 4;
	}

	NumericClass NumericClassOf(ResourceFormat format) {
		const FormatFacts *facts = Facts(format);
		return facts == nullptr ? NumericClass::Float : facts->Class;
	}

	bool IsDepth(ResourceFormat format) {
		return NumericClassOf(format) == NumericClass::Depth;
	}

	bool IsBlockCompressed(ResourceFormat format) {
		return format == ResourceFormat::BC1_SRGB || format == ResourceFormat::BC3 ||
			   format == ResourceFormat::BC5 || format == ResourceFormat::BC7_SRGB;
	}

	const char *Describe(ResourceAccess access) {
		switch (access) {
		case ResourceAccess::Automatic:
			return "auto";
		case ResourceAccess::Read:
			return "read";
		case ResourceAccess::Write:
			return "write";
		case ResourceAccess::ReadWrite:
			return "read-write";
		}
		return "?";
	}

	bool ParseResourceAccess(std::string_view text, ResourceAccess &out) {
		for (const ResourceAccess candidate :
			 {ResourceAccess::Automatic,
			  ResourceAccess::Read,
			  ResourceAccess::Write,
			  ResourceAccess::ReadWrite}) {
			if (text == Describe(candidate)) {
				out = candidate;
				return true;
			}
		}
		return false;
	}

	const char *Describe(ResourceColourSpace space) {
		switch (space) {
		case ResourceColourSpace::Automatic:
			return "auto";
		case ResourceColourSpace::Linear:
			return "linear";
		case ResourceColourSpace::SRGB:
			return "srgb";
		}
		return "?";
	}

	bool ParseResourceColourSpace(std::string_view text, ResourceColourSpace &out) {
		for (const ResourceColourSpace candidate :
			 {ResourceColourSpace::Automatic, ResourceColourSpace::Linear, ResourceColourSpace::SRGB}) {
			if (text == Describe(candidate)) {
				out = candidate;
				return true;
			}
		}
		return false;
	}

	const char *Describe(ResourceAlphaSpace space) {
		switch (space) {
		case ResourceAlphaSpace::Automatic:
			return "auto";
		case ResourceAlphaSpace::Opaque:
			return "opaque";
		case ResourceAlphaSpace::Straight:
			return "straight";
		case ResourceAlphaSpace::Premultiplied:
			return "premultiplied";
		}
		return "?";
	}

	bool ParseResourceAlphaSpace(std::string_view text, ResourceAlphaSpace &out) {
		for (const ResourceAlphaSpace candidate :
			 {ResourceAlphaSpace::Automatic,
			  ResourceAlphaSpace::Opaque,
			  ResourceAlphaSpace::Straight,
			  ResourceAlphaSpace::Premultiplied}) {
			if (text == Describe(candidate)) {
				out = candidate;
				return true;
			}
		}
		return false;
	}

	const char *Describe(ResourceLifetime lifetime) {
		switch (lifetime) {
		case ResourceLifetime::Transient:
			return "transient";
		case ResourceLifetime::External:
			return "external";
		case ResourceLifetime::History:
			return "history";
		}
		return "?";
	}

	bool ParseResourceLifetime(std::string_view text, ResourceLifetime &out) {
		for (const ResourceLifetime candidate :
			 {ResourceLifetime::Transient, ResourceLifetime::External, ResourceLifetime::History}) {
			if (text == Describe(candidate)) {
				out = candidate;
				return true;
			}
		}
		return false;
	}

	void ResourceDesc::Resolve(
		uint32_t viewWidth, uint32_t viewHeight, uint32_t &outWidth, uint32_t &outHeight
	) const {
		if (Width != 0 && Height != 0) {
			outWidth = Width;
			outHeight = Height;
			return;
		}

		// **Zero reads as one**, so a resource written before `Divisor` existed
		// still means "the view" rather than dividing by nothing.
		const uint32_t by = Divisor == 0 ? 1u : Divisor;
		outWidth = std::max(1u, ScaledExtent(viewWidth, ViewScale) / by);
		outHeight = std::max(1u, ScaledExtent(viewHeight, ViewScale) / by);
	}

	uint32_t ScaledExtent(uint32_t extent, float scale) {
		if (scale == 1.0f || !(scale > 0.0f)) return extent;
		return std::max(1u, static_cast<uint32_t>(std::lround(static_cast<double>(extent) * scale)));
	}

	uint64_t ResourceDesc::Bytes(uint32_t viewWidth, uint32_t viewHeight) const {
		if (Kind == ResourceKind::Camera || Kind == ResourceKind::Entities) return 0;
		uint32_t resolvedWidth = 0;
		uint32_t resolvedHeight = 0;
		Resolve(viewWidth, viewHeight, resolvedWidth, resolvedHeight);
		if (Kind == ResourceKind::Buffer && BufferStride != 0) {
			return static_cast<uint64_t>(resolvedWidth) * resolvedHeight * BufferStride;
		}

		uint64_t pixels = 0;
		uint32_t mipWidth = std::max(1u, resolvedWidth >> FirstMip);
		uint32_t mipHeight = std::max(1u, resolvedHeight >> FirstMip);
		uint32_t mipDepth = std::max(1u, Depth >> FirstMip);
		for (uint32_t mip = 0; mip < MipCount; mip++) {
			pixels += static_cast<uint64_t>(mipWidth) * mipHeight * mipDepth * Layers;
			mipWidth = std::max(1u, mipWidth / 2);
			mipHeight = std::max(1u, mipHeight / 2);
			mipDepth = std::max(1u, mipDepth / 2);
		}
		return (pixels * Samples * BitsPerPixel(Format) + 7) / 8;
	}

	namespace {
		// Where a resource is written, and by which sort of node.
		struct Producer {
			bool Written = false;
			bool ByShared = false;
			bool ByPerView = false;
			bool ByWorld = false;
			bool ByFrame = false;
		};
	}

	const char *Describe(GraphStatus status) {
		switch (status) {
		case GraphStatus::Ok:
			return "ok";
		case GraphStatus::DuplicateNode:
			return "two nodes share a name";
		case GraphStatus::WritesNothing:
			return "a node neither reads nor writes";
		case GraphStatus::UnknownResource:
			return "a node names a resource this graph does not hold";
		case GraphStatus::ReadAccessDenied:
			return "a node reads a write-only resource";
		case GraphStatus::WriteAccessDenied:
			return "a node writes a read-only resource";
		case GraphStatus::ReadsBeforeWrite:
			return "a node reads something nothing earlier wrote";
		case GraphStatus::SharedBetweenViews:
			return "a shared node sits between two per-view nodes";
		case GraphStatus::SharedWriteConflict:
			return "a per-view node writes what a shared node writes";
		case GraphStatus::FrameReadsWorld:
			return "frame setup reads a resource written per world";
		case GraphStatus::FrameWorldWriteConflict:
			return "frame and world nodes write the same resource";
		}
		return "unknown";
	}

	ResourceId RenderGraph::AddResource(const ResourceDesc &desc) try {
		// A buffer states its rows as a size, and is held to a byte limit instead.
		const bool image = desc.Kind != ResourceKind::Buffer && desc.Kind != ResourceKind::Camera &&
						   desc.Kind != ResourceKind::Entities;
		const bool tooLong = image && desc.Width != 0 && desc.Height != 0 &&
							 std::max(desc.Width, desc.Height) > MAXIMUM_IMAGE_EXTENT;
		if (Resources.size() >= MAXIMUM_RESOURCES || !desc.Name.IsValid() || desc.Samples == 0 ||
			desc.Depth == 0 || desc.Layers == 0 || desc.MipCount == 0 || desc.FirstMip > 31 ||
			desc.MipCount > 32 - desc.FirstMip || tooLong) {
			return {};
		}

		// **A duplicate name is refused rather than merged.** Two declarations of
		// `depth` with different sizes is a graph whose behaviour depends on
		// which one a node happened to be handed, and merging them would pick
		// one silently.
		for (const ResourceDesc &existing : Resources) {
			if (existing.Name == desc.Name) {
				// The caller gets an invalid id and usually reports only the
				// name it asked for, so the reason it was refused is here.
				ENGINE_WARN("resource '{}' is already declared; refusing the second one", desc.Name.Text());
				return {};
			}
		}

		ResourceDesc stored = desc;
		stored.External = stored.External || stored.Lifetime != ResourceLifetime::Transient;
		Resources.push_back(std::move(stored));
		return ResourceId{static_cast<uint32_t>(Resources.size())};
	} catch (const std::bad_alloc &) {
		return {};
	} catch (const std::length_error &) {
		return {};
	}

	namespace {
		bool AdmitsNode(const Node &node, size_t count) {
			return node.Name.IsValid() && count < RenderGraph::MAXIMUM_NODES &&
				   node.Reads.size() <= RenderGraph::MAXIMUM_RESOURCE_USES &&
				   node.Writes.size() <= RenderGraph::MAXIMUM_RESOURCE_USES &&
				   node.ReadPorts.size() <= RenderGraph::MAXIMUM_RESOURCE_USES &&
				   node.WritePorts.size() <= RenderGraph::MAXIMUM_RESOURCE_USES;
		}
	}
	NodeId RenderGraph::AddNode(const Node &node) try {
		if (!AdmitsNode(node, Nodes.size())) return {};
		Nodes.push_back(node);
		return NodeId{static_cast<uint32_t>(Nodes.size())};
	} catch (const std::bad_alloc &) {
		return {};
	} catch (const std::length_error &) {
		return {};
	}

	NodeId RenderGraph::AddNode(Node &&node) try {
		if (!AdmitsNode(node, Nodes.size())) return {};
		Nodes.push_back(std::move(node));
		return NodeId{static_cast<uint32_t>(Nodes.size())};
	} catch (const std::bad_alloc &) {
		return {};
	} catch (const std::length_error &) {
		return {};
	}

	bool RenderGraph::SetEnabled(NodeId node, bool enabled) {
		if (!node.IsValid() || node.Value > Nodes.size()) {
			return false;
		}
		Nodes[node.Value - 1].Enabled = enabled;
		return true;
	}

	bool RenderGraph::SetFormat(ResourceId resource, ResourceFormat format) {
		if (!resource.IsValid() || resource.Value > Resources.size()) {
			return false;
		}
		Resources[resource.Value - 1].Format = format;
		return true;
	}

	bool RenderGraph::SetViewScale(ResourceId resource, float scale) {
		if (!resource.IsValid() || resource.Value > Resources.size()) {
			return false;
		}
		Resources[resource.Value - 1].ViewScale = scale;
		return true;
	}

	const Node *RenderGraph::Find(NodeId node) const {
		if (!node.IsValid() || node.Value > Nodes.size()) {
			return nullptr;
		}
		return &Nodes[node.Value - 1];
	}

	const std::string *Node::Parameter(core::Name key) const {
		for (const NodeParameter &parameter : Parameters) {
			if (parameter.Key == key) {
				return &parameter.Value;
			}
		}
		return nullptr;
	}

	float Node::Number(core::Name key, float fallback) const {
		const std::string *text = Parameter(key);
		if (text == nullptr) {
			return fallback;
		}

		// **`strtof` and not `stof`.** The second throws on a half-typed number,
		// and a half-typed number in an editor is a state somebody is passing
		// through rather than a pipeline to reject.
		char *end = nullptr;
		const float value = std::strtof(text->c_str(), &end);
		return end == text->c_str() ? fallback : value;
	}

	uint32_t Node::Integer(core::Name key, uint32_t fallback) const {
		const std::string *text = Parameter(key);
		if (text == nullptr) {
			return fallback;
		}

		// Base zero, so `0x1f` and `31` both read - a tag mask is written in hex
		// far more often than in decimal.
		char *end = nullptr;
		const unsigned long value = std::strtoul(text->c_str(), &end, 0);
		return end == text->c_str() ? fallback : static_cast<uint32_t>(value);
	}

	const ResourceDesc *RenderGraph::FindResourceDesc(ResourceId resource) const {
		if (!resource.IsValid() || resource.Value > Resources.size()) {
			return nullptr;
		}
		return &Resources[resource.Value - 1];
	}

	GraphStatus RenderGraph::Validate(core::Name &offender) const {
		std::array<uint32_t, MAXIMUM_NODES> seen{};
		size_t seenCount = 0;

		for (const Node &node : Nodes) {
			const uint32_t name = node.Name.Id();
			const auto end = seen.begin() + static_cast<ptrdiff_t>(seenCount);
			const auto position = std::lower_bound(seen.begin(), end, name);
			if (position != end && *position == name) {
				offender = node.Name;
				return GraphStatus::DuplicateNode;
			}
			std::move_backward(position, end, end + 1);
			*position = name;
			++seenCount;

			// **Checked whether or not it is enabled.** A disabled node is still
			// part of the graph an author is editing, and reporting its faults
			// only once it is switched back on is a diagnostic arriving at the
			// least convenient moment.
			// **A sink is not a pointless node.** `viewer` and `capture` write
			// nothing by definition - their whole purpose is to consume, and
			// what they produce is a panel or a file, which is outside the
			// graph. Refusing every node with no writes made both of them
			// catalogue entries that could never be placed, which nothing
			// noticed until one was.
			//
			// What is still a fault is a node that neither reads nor writes:
			// that one cannot affect the frame and cannot be observed either.
			if (node.Writes.empty() && node.Reads.empty()) {
				offender = node.Name;
				return GraphStatus::WritesNothing;
			}

			for (const ResourceId resource : node.Reads) {
				const ResourceDesc *desc = FindResourceDesc(resource);
				if (desc == nullptr) {
					offender = node.Name;
					return GraphStatus::UnknownResource;
				}
				if (desc->Access == ResourceAccess::Write) {
					offender = desc->Name;
					return GraphStatus::ReadAccessDenied;
				}
			}
			for (const ResourceId resource : node.Writes) {
				const ResourceDesc *desc = FindResourceDesc(resource);
				if (desc == nullptr) {
					offender = node.Name;
					return GraphStatus::UnknownResource;
				}
				if (desc->Access == ResourceAccess::Read) {
					offender = desc->Name;
					return GraphStatus::WriteAccessDenied;
				}
			}
		}

		// **The partition conflict, and it is checked over the enabled set.**
		// Unlike the faults above this one is about what will actually run: two
		// nodes that never run together cannot fight over a resource.
		std::unordered_map<uint32_t, Producer> producers;
		for (const Node &node : Nodes) {
			if (!node.Enabled) {
				continue;
			}
			for (const ResourceId resource : node.Writes) {
				Producer &producer = producers[resource.Value];
				producer.Written = true;
				producer.ByWorld = producer.ByWorld || node.Scope == NodeScope::World;
				producer.ByFrame = producer.ByFrame || node.Scope == NodeScope::Frame;
				(RunsPerView(node.Scope) ? producer.ByPerView : producer.ByShared) = true;
			}
		}

		for (const auto &[value, producer] : producers) {
			if (producer.ByWorld && producer.ByFrame) {
				const ResourceDesc *desc = FindResourceDesc(ResourceId{value});
				offender = desc != nullptr ? desc->Name : core::Name{};
				return GraphStatus::FrameWorldWriteConflict;
			}
			if (producer.ByShared && producer.ByPerView) {
				const ResourceDesc *desc = FindResourceDesc(ResourceId{value});
				offender = desc != nullptr ? desc->Name : core::Name{};
				return GraphStatus::SharedWriteConflict;
			}
		}

		for (const Node &node : Nodes) {
			if (!node.Enabled) {
				continue;
			}
			if (node.Scope == NodeScope::View) {
				break;
			}
			if (node.Scope != NodeScope::Frame) {
				continue;
			}
			for (const ResourceId resource : node.Reads) {
				const auto producer = producers.find(resource.Value);
				if (producer != producers.end() && producer->second.ByWorld) {
					offender = node.Name;
					return GraphStatus::FrameReadsWorld;
				}
			}
		}

		return GraphStatus::Ok;
	}

	GraphStatus RenderGraph::Compile(CompiledGraph &out, core::Name &offender) const {
		const GraphStatus status = Validate(offender);
		if (status != GraphStatus::Ok) {
			return status;
		}

		// **Declaration order is the execution order, and the reads and writes
		// check it rather than derive it.** A general dependency sort cannot
		// recover the authored order of read-modify-write passes.
		//
		// It is also the only model that survives a read-modify-write chain.
		// `opaque` writes colour, `transparent` draws onto it, `overlay` onto
		// that, `interface` onto that - every one of them both reads and writes
		// the same resource, so a producer-to-consumer graph over them is a
		// four-node cycle. That is not a graph to untangle; it is an *authored*
		// order, and no amount of dependency analysis can recover that overlay
		// goes under interface rather than over it.
		//
		// **The shared block runs before the per-view block**, so the effective
		// order is every enabled shared node in declaration order followed by
		// every enabled per-view node in declaration order. That is what the
		// check below walks.
		CompiledGraph candidate;

		// **Which end a shared node lands at is decided by position alone.**
		// Before the first per-view node it is set-up, after the last it is
		// presentation, and there is no third field to keep in step with the
		// order it is already written in.
		bool seenPerView = false;
		for (size_t index = 0; index < Nodes.size(); index++) {
			if (!Nodes[index].Enabled) {
				continue;
			}

			const NodeId id{static_cast<uint32_t>(index + 1)};
			if (RunsPerView(Nodes[index].Scope)) {
				seenPerView = true;
				candidate.PerView.push_back(id);
			} else {
				(seenPerView ? candidate.Final : candidate.Shared).push_back(id);
			}
		}

		// A shared node that landed in `Final` with per-view nodes still to come
		// after it is the arrangement three blocks cannot express. Caught here
		// rather than in `Validate` because it is a property of the *enabled*
		// set: switching a per-view node off can make a graph legal.
		//
		// Not logged: the status and offender are the report, and the editor
		// compiles an edited graph every frame, so a warning here would repeat
		// every frame for as long as the graph stays that way.
		if (!candidate.Final.empty()) {
			const NodeId lastPerView = candidate.PerView.back();
			for (const NodeId id : candidate.Final) {
				if (id.Value < lastPerView.Value) {
					offender = Find(id)->Name;
					return GraphStatus::SharedBetweenViews;
				}
			}
		}

		std::unordered_set<uint32_t> written;
		for (size_t index = 0; index < Resources.size(); index++) {
			if (Resources[index].External) {
				written.insert(static_cast<uint32_t>(index + 1));
			}
		}
		const auto walk = [&](const std::vector<NodeId> &block) {
			for (const NodeId id : block) {
				const Node *node = Find(id);

				// Reads are checked before this node's own writes are recorded,
				// which is what makes a self read-modify-write an error unless
				// something earlier produced the resource - `transparent` is
				// legal because `opaque` wrote colour, and would not be first.
				for (const ResourceId resource : node->Reads) {
					if (!written.contains(resource.Value)) {
						offender = node->Name;
						return false;
					}
				}
				for (const ResourceId resource : node->Writes) {
					written.insert(resource.Value);
				}
			}
			return true;
		};

		if (!walk(candidate.Shared) || !walk(candidate.PerView) || !walk(candidate.Final)) {
			return GraphStatus::ReadsBeforeWrite;
		}

		out = std::move(candidate);
		return GraphStatus::Ok;
	}

}

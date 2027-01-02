// Compiles one authored render graph into its immutable execution package.

#include "pipeline/PipelineCompiler.hpp"

#include "pipeline/RenderNodeExecutor.hpp"

#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/Precision.hpp>
#include <engine/render/SurfaceView.hpp>
#include <engine/render/portal/DoorwayPictures.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace engine::render {

	// The document may not ask for more than the renderer draws.
	static_assert(graph::MAX_RECURSION_DEPTH[size_t(graph::RecursionSource::Mirror)] == MAX_SURFACE_DEPTH);
	static_assert(graph::MAX_RECURSION_DEPTH[size_t(graph::RecursionSource::Portal)] == MAX_PORTAL_DEPTH);
	static_assert(
		graph::MAX_RECURSION_DEPTH[size_t(graph::RecursionSource::Doorway)] == MAX_DOORWAY_PICTURES
	);

	const char *DescribePipelineAdmission(PipelineAdmissionStage stage) {
		switch (stage) {
		case PipelineAdmissionStage::Graph:
			return "graph";
		case PipelineAdmissionStage::Schedule:
			return "schedule";
		case PipelineAdmissionStage::Backend:
			return "backend";
		case PipelineAdmissionStage::Validation:
			return "pipeline validation";
		case PipelineAdmissionStage::Capability:
			return "device capability";
		}
		return "pipeline validation";
	}

	std::string FormatPipelineFailure(const PipelineFailure &failure) {
		return std::string("refused during ") + DescribePipelineAdmission(failure.Stage) + ": " +
			   failure.Reason + " at '" + std::string(failure.Offender.Text()) + "'";
	}

	const graph::PortSpec *
	WrittenPort(const graph::Node &node, const graph::NodeKindSpec &spec, size_t output) {
		const core::Name name = output < node.WritePorts.size() ? node.WritePorts[output] : core::Name{};
		if (!name.IsValid()) return output < spec.Outputs.size() ? &spec.Outputs[output] : nullptr;
		for (const graph::PortSpec &port : spec.Outputs)
			if (port.Name == name) return &port;
		return nullptr;
	}

	namespace {

		bool DependsOnKind(
			const graph::RenderGraph &pipeline,
			graph::NodeId consumer,
			core::Name required,
			std::unordered_set<uint32_t> &visited
		) {
			if (!consumer.IsValid() || !visited.insert(consumer.Value).second) return false;
			const graph::Node *node = pipeline.Find(consumer);
			if (node == nullptr || !node->Enabled) return false;
			if (node->Kind == required) return true;

			for (const graph::ResourceId resource : node->Reads) {
				graph::NodeId producer;
				for (uint32_t value = 1; value < consumer.Value; value++) {
					const graph::Node *candidate = pipeline.Find(graph::NodeId{value});
					if (candidate != nullptr && candidate->Enabled &&
						std::find(candidate->Writes.begin(), candidate->Writes.end(), resource) !=
							candidate->Writes.end()) {
						producer = graph::NodeId{value};
					}
				}
				if (DependsOnKind(pipeline, producer, required, visited)) return true;
			}
			return false;
		}

		bool DependsOnKind(const graph::RenderGraph &pipeline, graph::NodeId consumer, core::Name required) {
			std::unordered_set<uint32_t> visited;
			return DependsOnKind(pipeline, consumer, required, visited);
		}

		// Whether an enabled node asks for a precision on a resource it writes.
		bool AsksForPrecision(const graph::RenderGraph &pipeline, graph::ResourceId resource) {
			for (uint32_t value = 1; value <= pipeline.Count(); ++value) {
				const graph::Node &node = *pipeline.Find(graph::NodeId{value});
				const graph::NodeKindSpec *spec = graph::FindNodeKind(node.Kind);
				if (!node.Enabled || spec == nullptr) continue;
				for (size_t output = 0; output < node.Writes.size(); ++output) {
					if (node.Writes[output] != resource) continue;
					const graph::PortSpec *port = WrittenPort(node, *spec, output);
					if (port == nullptr) continue;
					const std::string *asked = node.Parameter(
						core::Name(
							std::string(graph::PRECISION_PORT_SETTING) + std::string(port->Name.Text())
						)
					);
					if (asked == nullptr) asked = node.Parameter(core::Name(graph::PRECISION_SETTING));
					if (asked != nullptr && *asked != graph::PRECISION_AUTO) return true;
				}
			}
			return false;
		}

		template <size_t Size> bool KindIn(core::Name kind, const std::array<std::string_view, Size> &kinds) {
			return std::find(kinds.begin(), kinds.end(), kind.Text()) != kinds.end();
		}

		// Settles what every image is stored as, and how passes use it.
		//
		// A document may declare a resource in a format the pass behind it cannot
		// write: the renderer makes those images itself, or draws them in the
		// swapchain's format. Such a declaration becomes the format really used, so
		// the profile counts the bytes that exist.
		std::vector<ImageUse> SettleImages(graph::RenderGraph &pipeline) {
			static constexpr std::array made{
				std::string_view("gbuffer"),
				std::string_view("terrain"),
				std::string_view("foliage"),
				std::string_view("impostors"),
				std::string_view("particle-meshes"),
				std::string_view("depth-linearise"),
				std::string_view("depth-validity"),
				std::string_view("depth-peel"),
				std::string_view("camera-motion"),
				std::string_view("ssao"),
				std::string_view("ssao-upsample"),
				std::string_view("deferred-lighting"),
				std::string_view("sky"),
				std::string_view("fog"),
				std::string_view("surface-capture")
			};
			static constexpr std::array pictures{
				std::string_view("tonemap"),
				std::string_view("present"),
				std::string_view("interface"),
				std::string_view("overlay"),
				std::string_view("last-frame")
			};
			// Passes that add to the image they read, so what its values mean
			// carries over.
			static constexpr std::array carries{
				std::string_view("transparent"),
				std::string_view("mirror-overlay"),
				std::string_view("wormholes"),
				std::string_view("shader-lenses"),
				std::string_view("dof"),
				std::string_view("god-rays"),
				std::string_view("exposure-grade"),
				std::string_view("hsv"),
				std::string_view("mix"),
				std::string_view("transform-crop"),
				std::string_view("blur")
			};
			std::vector<ImageUse> images(pipeline.ResourceCount());
			std::vector<uint8_t> written(pipeline.ResourceCount(), 0);
			for (uint32_t value = 1; value <= pipeline.Count(); ++value) {
				const graph::Node &node = *pipeline.Find(graph::NodeId{value});
				const graph::NodeKindSpec *spec = graph::FindNodeKind(node.Kind);
				for (size_t output = 0; output < node.Writes.size(); ++output) {
					const graph::ResourceId resource = node.Writes[output];
					const graph::ResourceDesc *desc = pipeline.FindResourceDesc(resource);
					if (desc == nullptr) continue;
					ImageUse &use = images[resource.Value - 1];
					const graph::PortSpec *port =
						spec != nullptr ? WrittenPort(node, *spec, output) : nullptr;
					use.Drawn |= node.Kind == core::Name("skybox-compute") ||
								 node.Kind == core::Name("weather-reconstruct") ||
								 (desc->Kind == graph::ResourceKind::Storage && port != nullptr &&
								  port->Kind == graph::ResourceKind::Colour);
					if (std::exchange(written[resource.Value - 1], 1) != 0) continue;

					graph::Precision width{};
					const bool measured = graph::PrecisionOf(desc->Format, width);
					use.Asked = measured && AsksForPrecision(pipeline, resource);
					use.Presented = KindIn(node.Kind, pictures);
					if (use.Presented) {
						use.Asked = use.Asked && width != graph::Precision::UNorm8;
						if (!use.Asked && graph::BitsPerPixel(desc->Format) != 32)
							pipeline.SetFormat(resource, graph::ResourceFormat::RGBA8_SRGB);
					} else if (port != nullptr && KindIn(node.Kind, made)) {
						graph::ResourceFormat format{};
						std::string reason;
						// Three channels are stored in four, so float11 serves a four
						// channel port whose alpha nobody reads.
						const auto stored = [](graph::ResourceFormat held) {
							const uint32_t channels = graph::ChannelCount(held);
							return channels == 3 ? 4 : channels;
						};
						if (!measured || stored(desc->Format) != stored(port->Format) ||
							!graph::CheckPrecision(*port, width, format, reason))
							pipeline.SetFormat(resource, port->Format);
					}

					if (!use.Asked || port == nullptr || !HoldsLight(desc->Format)) continue;
					use.Encoded = !HoldsLight(port->Format);
					if (!KindIn(node.Kind, carries) || node.Reads.empty()) continue;
					const graph::ResourceId source = node.Reads.front();
					const graph::ResourceDesc *read = pipeline.FindResourceDesc(source);
					if (read != nullptr)
						use.Encoded = !HoldsLight(read->Format) || images[source.Value - 1].Encoded;
				}
			}
			return images;
		}

		// Whether something looks at the motion a `velocity` node finds. An upscale
		// that keeps no history is wired to it and does not.
		bool ReadsVelocity(const graph::RenderGraph &pipeline, const UpscalePlan &plan) {
			std::vector<uint8_t> motion(pipeline.ResourceCount() + 1, 0);
			for (uint32_t value = 1; value <= pipeline.Count(); ++value) {
				const graph::Node &node = *pipeline.Find(graph::NodeId{value});
				if (node.Enabled && node.Kind == core::Name("velocity"))
					for (const graph::ResourceId written : node.Writes)
						motion[written.Value] = 1;
			}
			for (uint32_t value = 1; value <= pipeline.Count(); ++value) {
				const graph::Node &node = *pipeline.Find(graph::NodeId{value});
				if (!node.Enabled || (value == plan.Node.Value && !plan.Temporal)) continue;
				for (const graph::ResourceId read : node.Reads)
					if (motion[read.Value] != 0) return true;
			}
			return false;
		}

		// Reads the `upscale` node and holds every image drawn before it at its scale.
		//
		// An image is after the node when the node writes it or when something that
		// reads such an image writes it. What is left and written by a view node is
		// the scene. The previous frame's picture is a copy of the finished view, so
		// it keeps the view's size.
		UpscalePlan SettleViewScale(graph::RenderGraph &pipeline) {
			UpscalePlan plan;
			for (uint32_t value = 1; value <= pipeline.Count(); ++value) {
				const graph::Node &node = *pipeline.Find(graph::NodeId{value});
				if (node.Enabled && node.Kind == core::Name("upscale")) plan.Node = graph::NodeId{value};
				if (node.Enabled &&
					(node.Kind == core::Name("ray-trace") || node.Kind == core::Name("path-trace")))
					// As far as the node itself takes the setting.
					plan.Settle = std::max(
						plan.Settle, 2 * std::clamp(node.Integer(core::Name("history"), 32), 1u, 256u)
					);
				if (node.Enabled && node.Kind == core::Name("deferred-lighting") &&
					std::ranges::find(node.ReadPorts, core::Name("ray-visibility")) == node.ReadPorts.end())
					plan.SunTraced = false;
			}
			const std::string *method =
				plan.Node.IsValid() ? pipeline.Find(plan.Node)->Parameter(core::Name("method")) : nullptr;
			if (method != nullptr) ParseUpscaleMethod(*method, plan.Method);
			plan.Temporal = plan.Node.IsValid() && IsTemporal(plan.Method);
			plan.Velocity = ReadsVelocity(pipeline, plan);
			plan.History = plan.Temporal || plan.Velocity;
			if (!plan.Node.IsValid()) return plan;
			const graph::Node &upscale = *pipeline.Find(plan.Node);
			const float scale = upscale.Number(core::Name("scale"), 0.667f);
			if (plan.Method != UpscaleMethod::None && std::isfinite(scale))
				plan.Scale = std::clamp(scale, static_cast<float>(graph::MINIMUM_VIEW_SCALE), 1.0f);
			// The network doubles each side and does nothing else.
			if (plan.Method == UpscaleMethod::Neural) plan.Scale = 0.5f;
			// A scene drawn whole is still apart from what follows the node, which may show it at
			// another size. The largest number under one says so and shortens no side.
			const float held = std::min(plan.Scale, std::nextafter(1.0f, 0.0f));

			std::vector<uint8_t> after(pipeline.ResourceCount() + 1, 0);
			for (const graph::ResourceId written : upscale.Writes)
				after[written.Value] = 1;
			std::vector<uint8_t> scene(after.size(), 0);
			for (bool changed = true; changed;) {
				changed = false;
				for (uint32_t value = 1; value <= pipeline.Count(); ++value) {
					const graph::Node &node = *pipeline.Find(graph::NodeId{value});
					if (!node.Enabled || value == plan.Node.Value) continue;
					const bool follows =
						std::any_of(node.Reads.begin(), node.Reads.end(), [&](graph::ResourceId read) {
							return after[read.Value] != 0;
						});
					const bool draws = !follows && node.Scope == graph::NodeScope::View &&
									   node.Kind != core::Name("last-frame");
					for (const graph::ResourceId written : node.Writes) {
						if (follows && after[written.Value] == 0) {
							after[written.Value] = 1;
							changed = true;
						}
						if (draws) scene[written.Value] = 1;
					}
				}
			}
			for (uint32_t value = 1; value <= pipeline.ResourceCount(); ++value)
				if (scene[value] != 0 && after[value] == 0)
					pipeline.SetViewScale(graph::ResourceId{value}, held);
			return plan;
		}

		// Why an `upscale` node cannot run, or empty when it can.
		std::string RefuseUpscale(const graph::Node &node) {
			const std::string *named = node.Parameter(core::Name("method"));
			UpscaleMethod method = UpscaleMethod::Temporal;
			if (named != nullptr && !ParseUpscaleMethod(*named, method))
				return "\"" + *named + "\" is not an upscaling method";
			if (const std::string reason = WhyUpscalerUnavailable(method); !reason.empty()) return reason;
			for (const graph::ResourceId written : node.Writes)
				if (std::find(node.Reads.begin(), node.Reads.end(), written) != node.Reads.end())
					return "an upscale writes a larger image than it reads, so it needs an output of its own";
			const auto reads = [&](const char *port) {
				return std::find(node.ReadPorts.begin(), node.ReadPorts.end(), core::Name(port)) !=
					   node.ReadPorts.end();
			};
			if (IsTemporal(method) && !(reads("depth") && reads("velocity")))
				return std::string("the ") + Describe(method) + " method needs depth and velocity";
			return {};
		}

		// What a pass does to an output besides drawing over it.
		enum class OutputUse : uint8_t { Draw, Blend, Store };

		OutputUse UseOfOutput(const graph::Node &node, const graph::ResourceDesc &target) {
			static constexpr std::array blends{
				std::string_view("adornments"),
				std::string_view("authored-passes"),
				std::string_view("bounced-light"),
				std::string_view("decals"),
				std::string_view("deferred-lighting"),
				std::string_view("forward"),
				std::string_view("highlights"),
				std::string_view("interface"),
				std::string_view("mirror-overlay"),
				std::string_view("overlay"),
				std::string_view("raster"),
				std::string_view("screen-space-reflections"),
				std::string_view("spatial-overlay"),
				std::string_view("surface-capture"),
				std::string_view("transparent"),
				std::string_view("transparent-layer"),
				std::string_view("water-surface"),
				std::string_view("water-underwater")
			};
			if (target.Kind == graph::ResourceKind::Storage) return OutputUse::Store;
			return KindIn(node.Kind, blends) ? OutputUse::Blend : OutputUse::Draw;
		}

		bool DeviceServes(const DeviceCaps &caps, graph::ResourceFormat format, OutputUse use) {
			const auto holds = [format](const std::vector<graph::ResourceFormat> &formats) {
				return std::find(formats.begin(), formats.end(), format) != formats.end();
			};
			return holds(caps.Formats) && !(use == OutputUse::Blend && holds(caps.Unblendable)) &&
				   !(use == OutputUse::Store && holds(caps.Unstorable));
		}

		// Whether the device cannot hold an output in the format its resource has.
		// An output at its port's own format is covered by the node's `Needs`.
		//
		// @param reason Filled on refusal with the output, the format and the words
		//               this device can serve instead.
		bool DeviceRefusesOutput(
			const graph::RenderGraph &pipeline,
			const graph::Node &node,
			const graph::NodeKindSpec &spec,
			const DeviceCaps &caps,
			std::string &reason
		) {
			for (size_t output = 0; output < node.Writes.size(); ++output) {
				const graph::ResourceDesc &target = *pipeline.FindResourceDesc(node.Writes[output]);
				const graph::PortSpec *port = WrittenPort(node, spec, output);
				graph::Precision width{};
				if (port == nullptr || target.Format == port->Format ||
					!graph::PrecisionOf(target.Format, width))
					continue;
				const std::vector<graph::Precision> legal = graph::LegalPrecisions(*port);
				// A resource that is not an image, or one its node sizes and formats.
				if (legal.empty()) continue;
				const OutputUse use = UseOfOutput(node, target);
				if (DeviceServes(caps, target.Format, use)) continue;

				reason = std::string("the device cannot ") +
						 (use == OutputUse::Blend	? "blend into "
						  : use == OutputUse::Store ? "store into "
													: "draw into ") +
						 graph::Describe(target.Format) + ", the format of output \"" +
						 std::string(port->Name.Text()) + '"';
				std::vector<const char *> words;
				for (const graph::Precision word : legal) {
					graph::ResourceFormat format{};
					std::string ignored;
					if (graph::CheckPrecision(*port, word, format, ignored) &&
						DeviceServes(caps, format, use))
						words.push_back(graph::Describe(word));
				}
				for (size_t index = 0; index < words.size(); ++index)
					reason += std::string(
								  index == 0				  ? "; set its precision to "
								  : index + 1 == words.size() ? " or "
															  : ", "
							  ) +
							  words[index];
				return true;
			}
			return false;
		}

		bool ValidatePipeline(
			const graph::RenderGraph &pipeline,
			graph::CompiledGraph &compiled,
			graph::ExecutionSchedule &schedule,
			core::Name &offender,
			std::string &reason,
			PipelineAdmissionStage &stage,
			const DeviceCaps *caps = nullptr,
			std::span<const core::Name> customKinds = {}
		) {
			// BackendTable registers the catalogue metadata that CompileSchedule uses
			// to classify node queues.
			NodeTable available = BackendTable([](const graph::RunContext &) { return true; });
			for (const core::Name kind : customKinds) {
				available.Set(kind, [](const graph::RunContext &) { return true; });
			}

			const graph::GraphStatus graphStatus = pipeline.Compile(compiled, offender);
			if (graphStatus != graph::GraphStatus::Ok) {
				stage = PipelineAdmissionStage::Graph;
				reason = graph::Describe(graphStatus);
				return false;
			}
			const graph::ScheduleStatus status = graph::CompileSchedule(pipeline, schedule, offender);
			if (status != graph::ScheduleStatus::Ok) {
				stage = PipelineAdmissionStage::Schedule;
				reason = graph::Describe(status);
				return false;
			}

			// Resource edges, not canvas or declaration position, own execution.
			// SDL records each dependency wave serially, preserving the schedule on a
			// backend that exposes one portable command stream.
			const std::vector<graph::NodeId> setup = compiled.Shared;
			compiled.Shared.clear();
			compiled.PerView.clear();
			compiled.Final.clear();
			for (const graph::ExecutionWave &wave : schedule.Waves) {
				for (const graph::ScheduledNode &scheduled : wave.Nodes) {
					const graph::Node *node = pipeline.Find(scheduled.Node);
					if (node == nullptr) {
						stage = PipelineAdmissionStage::Schedule;
						offender = {};
						reason = "the compiled schedule names no node";
						return false;
					}
					switch (node->Scope) {
					case graph::NodeScope::World:
						compiled.Shared.push_back(scheduled.Node);
						break;
					case graph::NodeScope::View:
						compiled.PerView.push_back(scheduled.Node);
						break;
					case graph::NodeScope::Frame:
						if (std::find(setup.begin(), setup.end(), scheduled.Node) != setup.end()) {
							compiled.Shared.push_back(scheduled.Node);
						} else {
							compiled.Final.push_back(scheduled.Node);
						}
						break;
					}
				}
			}

			const std::vector<core::Name> missing = available.Missing(pipeline);
			if (!missing.empty()) {
				stage = PipelineAdmissionStage::Backend;
				offender = missing.front();
				reason = "the renderer has no backend node for this kind";
				return false;
			}

			std::unordered_set<uint32_t> seen;
			for (const graph::ExecutionWave &wave : schedule.Waves) {
				for (const graph::ScheduledNode &scheduled : wave.Nodes) {
					const graph::Node *node = pipeline.Find(scheduled.Node);
					if (node == nullptr) {
						stage = PipelineAdmissionStage::Schedule;
						offender = {};
						reason = "the compiled schedule names no node";
						return false;
					}

					const graph::NodeKindSpec *spec = graph::NodeCatalogue::Find(node->Kind);
					if (spec == nullptr) {
						offender = node->Name;
						reason = "the render catalogue has no declaration for this kind";
						return false;
					}
					if (node->Kind == core::Name("shadow") &&
						!DependsOnKind(pipeline, scheduled.Node, core::Name("mesh-residency"))) {
						offender = node->Name;
						reason = "shadow work has no graph dependency on mesh-residency";
						return false;
					}
					if (node->Kind == core::Name("delta-upload") &&
						!DependsOnKind(pipeline, scheduled.Node, core::Name("mesh-residency"))) {
						offender = node->Name;
						reason = "delta-upload has no graph dependency on mesh-residency";
						return false;
					}
					const bool consumesInstanceUploads =
						node->Kind == core::Name("select-lod") || node->Kind == core::Name("local-shadows") ||
						node->Kind == core::Name("surface-capture") || node->Kind == core::Name("gbuffer") ||
						node->Kind == core::Name("depth-peel") || node->Kind == core::Name("decals") ||
						node->Kind == core::Name("forward") || node->Kind == core::Name("mirror-overlay") ||
						node->Kind == core::Name("transparent") || node->Kind == core::Name("highlights") ||
						node->Kind == core::Name("transparent-layer") || node->Kind == core::Name("velocity");
					if (consumesInstanceUploads &&
						!DependsOnKind(pipeline, scheduled.Node, core::Name("delta-upload"))) {
						offender = node->Name;
						reason = "draw work has no graph dependency on delta-upload";
						return false;
					}
					if (node->Kind == core::Name("raster") || node->Kind == core::Name("dispatch")) {
						const std::string *attachment = node->Parameter(core::Name("attachment"));
						if (attachment != nullptr && *attachment == "visual" &&
							(node->Reads.size() != 1 || node->Writes.size() != 1)) {
							offender = node->Name;
							reason = "a visual attachment needs one source and one target for inactive "
									 "pass-through";
							return false;
						}
					}
					if (node->Kind == core::Name("upscale")) {
						if (std::string refused = RefuseUpscale(*node); !refused.empty()) {
							offender = node->Name;
							reason = std::move(refused);
							return false;
						}
					}
					graph::NodeRequirements needs = spec->Needs;
					if (node->Kind == core::Name("ambient-correct")) {
						size_t shadowInputs = 0;
						for (const char *port :
							 {"directional-response", "room-depth", "room-normal", "shadow"})
							shadowInputs +=
								std::find(node->ReadPorts.begin(), node->ReadPorts.end(), core::Name(port)) !=
								node->ReadPorts.end();
						if (shadowInputs != 0 && shadowInputs != 4) {
							offender = node->Name;
							reason = "directional correction requires response, room depth, room normal and "
									 "shadow together";
							return false;
						}
					}
					if (node->Kind == core::Name("deferred-lighting")) {
						for (size_t output = 0; output < node->Writes.size(); ++output) {
							const auto later = node->Writes.begin() + static_cast<std::ptrdiff_t>(output + 1);
							if (std::find(later, node->Writes.end(), node->Writes[output]) !=
								node->Writes.end()) {
								offender = node->Name;
								reason = "deferred-lighting outputs require distinct resources";
								return false;
							}
						}
						const auto hasOutput = [&](const char *name) {
							return std::find(
									   node->WritePorts.begin(), node->WritePorts.end(), core::Name(name)
								   ) != node->WritePorts.end();
						};
						const bool baseline = hasOutput("lighting-baseline");
						size_t rays = 0;
						for (const char *port : {"ray-visibility", "ray-bounce", "ray-reflections"})
							rays +=
								std::find(node->ReadPorts.begin(), node->ReadPorts.end(), core::Name(port)) !=
								node->ReadPorts.end();
						if (rays != 0 && (rays != 3 || baseline)) {
							offender = node->Name;
							reason = baseline ? "ray traced lighting has no capture outputs"
											  : "ray traced lighting needs all three images of a ray-trace";
							return false;
						}
						if (hasOutput("directional-response") && !baseline) {
							offender = node->Name;
							reason = "directional-response requires lighting-baseline";
							return false;
						}
						for (size_t output = 0; output < node->Writes.size(); ++output)
							if (output < node->WritePorts.size() &&
								node->WritePorts[output] == core::Name("lighting-baseline"))
								needs.Formats.push_back(
									pipeline.FindResourceDesc(node->Writes[output])->Format
								);
					}
					if (node->Kind == core::Name("pack-channels")) {
						const std::array ports{"r", "g", "b", "a"};
						if (node->Reads.size() != ports.size() || node->Writes.size() != 1 ||
							node->ReadPorts.size() != ports.size() ||
							node->WritePorts != std::vector{core::Name("packed")}) {
							offender = node->Name;
							reason = "pack-channels needs r, g, b and a inputs plus one packed output";
							return false;
						}
						const auto sampleable = [](graph::ResourceFormat format) {
							return graph::NumericClassOf(format) == graph::NumericClass::Float &&
								   !graph::IsBlockCompressed(format);
						};
						for (size_t index = 0; index < ports.size(); ++index) {
							if (node->ReadPorts[index] != core::Name(ports[index]) ||
								std::find(node->Reads.begin(), node->Reads.end(), node->Writes.front()) !=
									node->Reads.end()) {
								offender = node->Name;
								reason = "pack-channels input cannot alias its output";
								return false;
							}
							const graph::ResourceDesc *source = pipeline.FindResourceDesc(node->Reads[index]);
							const std::string *component =
								node->Parameter(core::Name(std::string(ports[index]) + "-component"));
							if (component != nullptr &&
								(component->size() != 1 || (*component)[0] < '0' || (*component)[0] > '3')) {
								offender = node->Name;
								reason = "pack-channels component must be an integer from 0 through 3";
								return false;
							}
							const uint32_t selected =
								component == nullptr ? 0 : uint32_t((*component)[0] - '0');
							if (source == nullptr || !sampleable(source->Format) ||
								selected >= graph::ChannelCount(source->Format)) {
								offender = node->Name;
								reason = "pack-channels selector exceeds source components or source is not "
										 "float sampled";
								return false;
							}
						}
						const graph::ResourceDesc *target = pipeline.FindResourceDesc(node->Writes.front());
						if (target == nullptr || target->Format != graph::ResourceFormat::RGBA32F) {
							offender = node->Name;
							reason = "pack-channels output must be RGBA32F";
							return false;
						}
						needs.Formats.push_back(graph::ResourceFormat::RGBA32F);
					}
					if (node->Kind == core::Name("blit")) {
						if (node->Reads.size() != 1 || node->Writes.size() != 1) {
							offender = node->Name;
							reason = "blit needs exactly one source and one target";
							return false;
						}
						graph::ResourceFormat targetFormat = graph::ResourceFormat::RGBA16F;
						if (const std::string *format = node->Parameter(core::Name("format"));
							format != nullptr && !graph::ParseResourceFormat(*format, targetFormat)) {
							offender = node->Name;
							reason = "blit target format is not recognised";
							return false;
						}
						const graph::ResourceDesc *target = pipeline.FindResourceDesc(node->Writes.front());
						if (target == nullptr || target->Format != targetFormat) {
							offender = node->Name;
							reason = "blit target resource does not use its selected format";
							return false;
						}
						needs.Formats = {targetFormat};
					}
					if (caps != nullptr) {
						if (DeviceRefusesOutput(pipeline, *node, *spec, *caps, reason)) {
							stage = PipelineAdmissionStage::Capability;
							offender = node->Name;
							return false;
						}
						const CapabilityCheck capability = CheckCapabilities(*caps, needs);
						if (!capability.Accepted()) {
							stage = PipelineAdmissionStage::Capability;
							offender = node->Name;
							reason = Describe(capability.Status);
							if (capability.Status == CapabilityStatus::MissingFormat) {
								reason += ": ";
								reason += graph::Describe(capability.Format);
							}
							return false;
						}
					}
					const std::string *background = node->Parameter(core::Name("background"));
					const bool separateDepth = node->Kind == core::Name("depth-linearise") &&
											   background != nullptr && *background == "zero";
					if (seen.contains(node->Kind.Id()) && !spec->Repeatable && !separateDepth) {
						offender = node->Name;
						reason = "this render node kind may appear only once";
						return false;
					}
					if (node->Scope != spec->Scope && !spec->FlexibleScope) {
						offender = node->Name;
						reason = "this backend node cannot run at the authored scope";
						return false;
					}
					// Zero-background exports own graph targets; lighting depth remains a singleton.
					if (!separateDepth) {
						seen.insert(node->Kind.Id());
					}
					if (const std::string *queue = node->Parameter(core::Name("queue"));
						queue != nullptr && *queue != "auto" && *queue != graph::Describe(spec->Queue) &&
						!(*queue == "transfer" && spec->TransferOnlyFallback)) {
						offender = node->Name;
						reason = "this backend node requires the " +
								 std::string(graph::Describe(spec->Queue)) + " queue";
						return false;
					}
					if (const std::string *culling = node->Parameter(core::Name("culling"));
						culling != nullptr) {
						if (*culling != "inherit" && node->Kind != core::Name("cull-frustum")) {
							offender = node->Name;
							reason = "culling belongs on an entity filter node, not this backend node";
							return false;
						}
						// Occlusion is accepted since the backend grew its depth
						// pyramid and indirect draw path, but it composes behind
						// the gbuffer pass: that pass's early phase is what
						// seeds the pyramid the cull tests against, so a
						// document without it authored a cull nothing can feed.
						if (*culling == "occlusion") {
							bool depthWriter = false;
							for (uint32_t value = 1; value <= pipeline.Count() && !depthWriter; value++) {
								const graph::Node *writer = pipeline.Find(graph::NodeId{value});
								depthWriter = writer != nullptr && writer->Enabled &&
											  writer->Kind == core::Name("gbuffer");
							}
							if (!depthWriter) {
								offender = node->Name;
								reason = "occlusion culling needs the gbuffer pass to seed its "
										 "depth pyramid";
								return false;
							}
						}
					}
				}
			}
			return true;
		}

		std::vector<graph::NodeId>
		EntityNodesOf(const graph::RenderGraph &pipeline, const graph::CompiledGraph &compiled) {
			std::vector<graph::NodeId> nodes;
			nodes.reserve(compiled.PerView.size());
			for (const graph::NodeId id : compiled.PerView) {
				const graph::Node *node = pipeline.Find(id);
				if (node == nullptr) {
					continue;
				}
				const bool producesEntityFlow =
					std::any_of(node->Writes.begin(), node->Writes.end(), [&](graph::ResourceId resource) {
						const graph::ResourceDesc *desc = pipeline.FindResourceDesc(resource);
						return desc != nullptr && (desc->Kind == graph::ResourceKind::Entities ||
												   desc->Kind == graph::ResourceKind::Camera);
					});
				if (producesEntityFlow) {
					nodes.push_back(id);
				}
			}
			return nodes;
		}

		struct RetainedNodePlan {
			std::vector<uint8_t> Nodes;
			uint16_t Families = 0;
		};

		uint16_t RetainedFamiliesOf(const graph::RenderGraph &pipeline, std::span<const uint8_t> retained) {
			static constexpr std::array uploadKinds{
				std::string_view("world"),
				std::string_view("camera"),
				std::string_view("entities"),
				std::string_view("cull-frustum"),
				std::string_view("cull-distance"),
				std::string_view("filter-tag"),
				std::string_view("order-draw"),
				std::string_view("mesh-residency"),
				std::string_view("delta-upload"),
				std::string_view("select-lod")
			};
			static constexpr std::array shadowKinds{
				std::string_view("shadow"),
				std::string_view("local-shadows"),
				std::string_view("rain-exposure"),
				std::string_view("surface-wetness")
			};
			static constexpr std::array mirrorKinds{std::string_view("mirror-overlay")};
			static constexpr std::array surfaceKinds{std::string_view("surface-capture")};
			static constexpr std::array authoredKinds{
				std::string_view("raster"),
				std::string_view("fxaa"),
				std::string_view("taa"),
				std::string_view("smaa-edges"),
				std::string_view("smaa-blend"),
				std::string_view("smaa-resolve"),
				std::string_view("exposure-grade"),
				std::string_view("hsv"),
				std::string_view("mix"),
				std::string_view("transform-crop"),
				std::string_view("blur"),
				std::string_view("dispatch"),
				std::string_view("tessellate"),
				std::string_view("global-illumination"),
				std::string_view("raytrace"),
				std::string_view("pathtrace"),
				std::string_view("reference-trace")
			};
			static constexpr std::array shadingKinds{
				std::string_view("ambient-response"),
				std::string_view("ambient-merge"),
				std::string_view("ambient-correct"),
				std::string_view("colour-compose"),
				std::string_view("depth-compose"),
				std::string_view("last-frame"),
				std::string_view("blit"),
				std::string_view("depth-linearise"),
				std::string_view("depth-validity"),
				std::string_view("camera-motion"),
				std::string_view("velocity"),
				std::string_view("upscale"),
				std::string_view("ray-trace"),
				std::string_view("path-trace"),
				std::string_view("hzb"),
				std::string_view("ssao"),
				std::string_view("ssao-upsample"),
				std::string_view("deferred-lighting"),
				std::string_view("bounced-light"),
				std::string_view("screen-space-reflections"),
				std::string_view("authored-passes"),
				std::string_view("water-simulate"),
				std::string_view("water-surface"),
				std::string_view("water-motion"),
				std::string_view("water-underwater"),
				std::string_view("skybox-compute"),
				std::string_view("clouds-compute"),
				std::string_view("weather-residency"),
				std::string_view("weather-field"),
				std::string_view("weather-summary"),
				std::string_view("weather-history"),
				std::string_view("weather-integrate"),
				std::string_view("weather-reconstruct"),
				std::string_view("sky"),
				std::string_view("fog"),
				std::string_view("wormholes"),
				std::string_view("shader-lenses"),
				std::string_view("bloom"),
				std::string_view("dof"),
				std::string_view("god-rays"),
				std::string_view("tonemap"),
				std::string_view("adornments")
			};
			static constexpr std::array geometryKinds{
				std::string_view("tessellate"),
				std::string_view("tessellated-draw"),
				std::string_view("forward"),
				std::string_view("gbuffer"),
				std::string_view("terrain"),
				std::string_view("foliage"),
				std::string_view("impostors"),
				std::string_view("particle-meshes"),
				std::string_view("depth-peel"),
				std::string_view("decals"),
				std::string_view("transparent-layer"),
				std::string_view("transparent"),
				std::string_view("highlights")
			};

			uint16_t families = 0;
			for (uint32_t value = 1; value <= pipeline.Count(); ++value) {
				if (value > retained.size() || retained[value - 1] == 0) continue;
				const graph::Node *node = pipeline.Find(graph::NodeId{value});
				if (node == nullptr) continue;
				if (KindIn(node->Kind, uploadKinds)) families |= RetainedUpload;
				if (KindIn(node->Kind, shadowKinds)) families |= RetainedShadow;
				if (KindIn(node->Kind, mirrorKinds)) families |= RetainedMirror;
				if (KindIn(node->Kind, surfaceKinds)) families |= RetainedSurface;
				if (KindIn(node->Kind, authoredKinds)) families |= RetainedAuthored;
				if (KindIn(node->Kind, shadingKinds)) families |= RetainedShading;
				if (KindIn(node->Kind, geometryKinds)) families |= RetainedGeometry;
			}
			return families;
		}

		RetainedNodePlan
		RetainedNodesOf(const graph::RenderGraph &pipeline, std::span<const core::Name> customKinds) {
			std::vector<uint8_t> retained(pipeline.Count(), 0);
			std::vector<uint8_t> liveResources(pipeline.ResourceCount() + 1, 0);

			bool changed = true;
			while (changed) {
				changed = false;
				for (uint32_t value = 1; value <= pipeline.Count(); ++value) {
					const graph::Node *node = pipeline.Find(graph::NodeId{value});
					if (node == nullptr || !node->Enabled || retained[value - 1] != 0) continue;
					const graph::NodeKindSpec *kind = graph::NodeCatalogue::Find(node->Kind);
					const bool output = kind != nullptr && kind->Category == graph::NodeCategory::Output;
					const bool custom =
						std::find(customKinds.begin(), customKinds.end(), node->Kind) != customKinds.end();
					// Path tracing advances its accumulation even when the scene is unchanged.
					// Other history resources are caches and do not make their writers temporal.
					const bool temporal =
						node->Kind == core::Name("pathtrace") || node->Kind == core::Name("reference-trace");
					const bool consumesLive =
						std::any_of(node->Reads.begin(), node->Reads.end(), [&](graph::ResourceId resource) {
							return resource.Value < liveResources.size() &&
								   liveResources[resource.Value] != 0;
						});
					if (!output && !custom && !temporal && !consumesLive) continue;
					retained[value - 1] = 1;
					changed = true;
					for (const graph::ResourceId resource : node->Writes) {
						if (resource.Value < liveResources.size()) liveResources[resource.Value] = 1;
					}
				}
			}
			return {retained, RetainedFamiliesOf(pipeline, retained)};
		}

	}

	PipelineCompilation CompilePipeline(
		core::Name name,
		const graph::RenderGraph &authored,
		const DeviceCaps *caps,
		std::span<const core::Name> customKinds
	) {
		graph::RenderGraph pipeline = authored;
		std::vector<ImageUse> images = SettleImages(pipeline);
		const UpscalePlan upscale = SettleViewScale(pipeline);
		graph::CompiledGraph compiled;
		graph::ExecutionSchedule schedule;
		PipelineCompilation result;
		if (!ValidatePipeline(
				pipeline,
				compiled,
				schedule,
				result.Failure.Offender,
				result.Failure.Reason,
				result.Failure.Stage,
				caps,
				customKinds
			)) {
			return result;
		}

		graph::RenderStageProjection projection;
		const auto projectionStatus =
			graph::ProjectRenderStage(pipeline, compiled, schedule, projection, result.Failure.Offender);
		if (projectionStatus != graph::EngineGraphStatus::Ok) {
			result.Failure.Stage = PipelineAdmissionStage::Schedule;
			result.Failure.Reason = graph::Describe(projectionStatus);
			return result;
		}

		RetainedNodePlan retained = RetainedNodesOf(pipeline, customKinds);
		std::vector<graph::NodeId> entityNodes = EntityNodesOf(pipeline, compiled);
		const bool snaps = std::ranges::any_of(entityNodes, [&](graph::NodeId id) {
			const graph::Node *node = pipeline.Find(id);
			const std::string *snap =
				node->Kind == core::Name("camera") ? node->Parameter(core::Name("snap")) : nullptr;
			return snap != nullptr && *snap == "yes";
		});
		const std::vector<graph::NodeId> ordered = [&] {
			std::vector<graph::NodeId> nodes = compiled.Shared;
			nodes.insert(nodes.end(), compiled.PerView.begin(), compiled.PerView.end());
			nodes.insert(nodes.end(), compiled.Final.begin(), compiled.Final.end());
			return nodes;
		}();
		auto identities = detail::BuildIdentityContracts(pipeline, ordered);
		std::vector<graph::ResourceId> identitySources;
		for (const auto &identity : identities)
			identitySources.push_back(identity.Source);
		graph::ResourceAliasPlan aliases = graph::BuildResourceAliases(pipeline, compiled, identitySources);
		std::vector<graph::PlannedCommandBuffer> buffers = graph::PlanCommandBuffers(schedule);
		detail::EnabledNodeIndex nodeLookup;
		nodeLookup.Rebuild(pipeline);
		const bool readsLastFrame = ReadsLastFrame(pipeline);
		const graph::FrameRecursion recursion = graph::RecursionOf(pipeline);
		result.Package = InstalledPipeline{
			.Name = name,
			.Graph = std::move(pipeline),
			.Compiled = std::move(compiled),
			.Projection = std::move(projection),
			.EntityNodes = std::move(entityNodes),
			.SnapsToPixels = snaps,
			.RetainedNodes = std::move(retained.Nodes),
			.RetainedFamilies = retained.Families,
			.Schedule = std::move(schedule),
			.Aliases = std::move(aliases),
			.Identities = std::move(identities),
			.IdentitySources = std::move(identitySources),
			.Buffers = std::move(buffers),
			.Roles = {},
			.Images = std::move(images),
			.Formats = {},
			.Upscale = upscale,
			.ReadsLastFrame = readsLastFrame,
			.NodeLookup = std::move(nodeLookup),
			.PlanDiagnostics = {},
			.ResourceScopes = {},
			.TargetNamesByName = {},
			.Recursion = recursion,
		};
		IndexResources(*result.Package);
		return result;
	}

	bool ReadsLastFrame(const graph::RenderGraph &pipeline) {
		std::vector<uint8_t> kept(pipeline.ResourceCount() + 1, 0);
		for (uint32_t value = 1; value <= pipeline.Count(); ++value) {
			const graph::Node &node = *pipeline.Find(graph::NodeId{value});
			if (node.Kind != core::Name("last-frame")) continue;
			for (const graph::ResourceId written : node.Writes)
				kept[written.Value] = 1;
		}
		for (uint32_t value = 1; value <= pipeline.Count(); ++value) {
			const graph::Node &node = *pipeline.Find(graph::NodeId{value});
			if (node.Enabled && std::ranges::any_of(node.Reads, [&](graph::ResourceId read) {
					return kept[read.Value] != 0;
				}))
				return true;
		}
		return false;
	}

	graph::NodeScope WriterScope(const graph::RenderGraph &graph, graph::ResourceId resource) {
		graph::NodeScope found = graph::NodeScope::Frame;
		for (uint32_t value = 1; value <= graph.Count(); value++) {
			const graph::Node *node = graph.Find(graph::NodeId{value});
			if (node == nullptr ||
				std::find(node->Writes.begin(), node->Writes.end(), resource) == node->Writes.end()) {
				continue;
			}
			if (node->Scope == graph::NodeScope::View) {
				return graph::NodeScope::View;
			}
			if (node->Scope == graph::NodeScope::World) {
				found = graph::NodeScope::World;
			}
		}
		return found;
	}

	core::Name AllocationName(
		const graph::RenderGraph &graph, const graph::ResourceAliasPlan &aliases, core::Name resource
	) {
		for (uint32_t value = 1; value <= graph.ResourceCount(); value++) {
			const graph::ResourceId id{value};
			const graph::ResourceDesc *desc = graph.FindResourceDesc(id);
			if (desc == nullptr || desc->Name != resource) {
				continue;
			}
			const graph::ResourceDesc *physical = graph.FindResourceDesc(aliases.AllocationOf(id));
			return physical != nullptr ? physical->Name : resource;
		}
		return resource;
	}

	void IndexResources(InstalledPipeline &pipeline) {
		const auto count = static_cast<uint32_t>(pipeline.Graph.ResourceCount());
		pipeline.ResourceScopes.assign(count, graph::NodeScope::Frame);
		pipeline.TargetNamesByName.clear();
		for (uint32_t value = 1; value <= count; value++) {
			const graph::ResourceId id{value};
			pipeline.ResourceScopes[value - 1] = WriterScope(pipeline.Graph, id);
			const graph::ResourceDesc *desc = pipeline.Graph.FindResourceDesc(id);
			if (desc == nullptr) continue;
			pipeline.TargetNamesByName.emplace_back(
				desc->Name.Id(), AllocationName(pipeline.Graph, pipeline.Aliases, desc->Name)
			);
		}
		// Stable, so a repeated name keeps its first resource's answer, which is
		// the one `AllocationName` gives.
		std::stable_sort(
			pipeline.TargetNamesByName.begin(),
			pipeline.TargetNamesByName.end(),
			[](const auto &left, const auto &right) { return left.first < right.first; }
		);
		pipeline.TargetNamesByName.erase(
			std::unique(
				pipeline.TargetNamesByName.begin(),
				pipeline.TargetNamesByName.end(),
				[](const auto &left, const auto &right) { return left.first == right.first; }
			),
			pipeline.TargetNamesByName.end()
		);
	}

}

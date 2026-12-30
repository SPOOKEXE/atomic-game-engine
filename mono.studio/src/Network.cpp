// What is moving between this editor and the origins it is configured against.
//
// **The editor had the configuration and never used it.** `ContentSources` was
// saved, loaded and edited since v0.9, and nothing in the studio ever built a
// `delivery::AssetClient` from it - so a publisher key could be wrong, an origin
// could be down and an address could be a host name that never resolves, and the
// preferences page would look exactly the same either way. This file is the half
// that makes the settings do something and then says what happened.
//
// **A model over counters, and no clock of its own.** `cdn::Dashboard` is the
// same shape on the origin's side and for the same reasons - everything here is
// arithmetic over `DeliveryCounters`, `UploadCounters` and a ring of one-second
// samples, and every sample is stamped with a time passed in. What it does *not*
// share with the dashboard is a text model: an origin's operator is looking at a
// terminal and this is an imgui table, so the layout is drawn directly and the
// thing worth sharing was the arithmetic rather than the lines.
//
// **The rate is measured and not derived.** "Bytes over the run divided by how
// long the editor has been open" is a number that only falls, and is useless the
// moment somebody wants to know whether a download is moving *now*. So the
// samples are a ring of the last few seconds and the rate is what crossed inside
// it - which is the same decision `Dashboard`'s minute buckets make, at the
// resolution an interactive panel is read at.

#include "AssetProfiler.hpp"
#include "EditorState.hpp"
#include "NetworkTotals.hpp"
#include "ProfilerFlame.hpp"

#include <engine/assets/CompressedAnimation.hpp>
#include <engine/assets/ContentForm.hpp>
#include <engine/assets/ContentPolicy.hpp>
#include <engine/assets/DeliveryProfile.hpp>
#include <engine/assets/LocalStore.hpp>
#include <engine/assets/Manifest.hpp>
#include <engine/assets/Material.hpp>
#include <engine/assets/Mesh.hpp>
#include <engine/assets/Packaged.hpp>
#include <engine/assets/Shader.hpp>
#include <engine/assets/Texture.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/delivery/Client.hpp>
#include <engine/delivery/Uploader.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/CollisionContent.hpp>
#include <engine/gui/PlayerGui.hpp>
#include <engine/imagegraph/Content.hpp>
#include <engine/imagegraph/Reference.hpp>
#include <engine/render/compute/ImageGraph.hpp>
#include <engine/render/compute/ImageGraphMeshes.hpp>
#include <engine/render/presentation/Animation.hpp>
#include <engine/render/resources/EditableImages.hpp>
#include <engine/render/resources/ShaderBake.hpp>
#include <engine/render/resources/ShaderLibrary.hpp>
#include <engine/replication/LinkHistory.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/content/MeshCatalogue.hpp>
#include <engine/scene/content/PublishedCatalogue.hpp>
#include <engine/scene/content/TextureCatalogue.hpp>
#include <engine/scene/editable/ImageGraph.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/ui/Theme.hpp>

#include <algorithm>
#include <client/ContentDemand.hpp>
#include <client/DebugPanel.hpp>
#include <client/LiveImageGraphs.hpp>
#include <client/NetworkPanel.hpp>
#include <filesystem>
#include <fstream>
#include <functional>
#include <imgui.h>
#include <studio/Editor.hpp>
#include <studio/PlayLink.hpp>
#include <studio/Widgets.hpp>
#include <system_error>
#include <unordered_map>

namespace studio {

	namespace {
		// How many new fetches an editor starts in one pump.
		//
		// **Four, because a request pulls a bundle and a bundle is decompressed
		// on this thread.** `delivery/Client.hpp` forbids a background thread, so
		// the only lever is how much is asked for at once - and a place naming
		// five hundred assets has to become five hundred assets arriving over a
		// second, not one frame that never returns.
		constexpr size_t REQUESTS_PER_PUMP = 4;
		// A byte count somebody can read at a glance.
		//
		// **Powers of 1024 under decimal names**, matching `cdn::ReadableRate` and
		// every tool an operator already has open. Being right about the prefix
		// and alone in it helps nobody comparing this against `df`.
		std::string ReadableRate(uint64_t bytes) {
			static const char *UNITS[] = {"B", "KB", "MB", "GB", "TB"};

			double scaled = static_cast<double>(bytes);
			size_t unit = 0;
			while (scaled >= 1024.0 && unit + 1 < std::size(UNITS)) {
				scaled /= 1024.0;
				unit++;
			}

			char text[32];
			std::snprintf(text, sizeof(text), unit == 0 ? "%.0f %s" : "%.1f %s", scaled, UNITS[unit]);
			return text;
		}

		std::string PerSecond(double bytes) {
			return ReadableRate(static_cast<uint64_t>(std::max(0.0, bytes))) + "/s";
		}

		// One labelled number in the two-column table both halves use.
		void NetworkRow(const char *label, const std::string &value, const char *note = nullptr) {
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(label);
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(value.c_str());
			if (note != nullptr && ImGui::IsItemHovered()) {
				ImGui::SetTooltip("%s", note);
			}
		}

		bool IsDeliverySpan(const engine::core::FrameSpan &span) {
			if (span.Category == engine::core::ProfileCategory::Network) return true;
			return span.Category == engine::core::ProfileCategory::Assets &&
				   (span.Name.starts_with("delivery::") || span.Name.starts_with("delivery.") ||
					span.Name.starts_with("content."));
		}

		void CaptureNetwork(std::vector<DiagnosticSpan> &into) {
			const auto &spans = engine::core::FrameGraph::Spans();
			into.clear();
			into.reserve(spans.size());
			std::vector<uint32_t> kept(spans.size(), engine::core::FrameGraph::NO_PARENT);
			for (size_t index = 0; index < spans.size(); ++index) {
				const engine::core::FrameSpan &source = spans[index];
				if (!IsDeliverySpan(source)) continue;
				uint32_t parent = source.Parent;
				while (parent < index && kept[parent] == engine::core::FrameGraph::NO_PARENT)
					parent = spans[parent].Parent;
				const uint32_t retainedParent =
					parent < index ? kept[parent] : engine::core::FrameGraph::NO_PARENT;
				into.push_back(
					DiagnosticSpan{
						.Name = std::string(source.Name),
						.Depth = retainedParent == engine::core::FrameGraph::NO_PARENT
									 ? 0
									 : into[retainedParent].Depth + 1,
						.Parent = retainedParent,
						.StartMilliseconds = source.StartMilliseconds,
						.Milliseconds = source.Milliseconds,
						.SelfMilliseconds = source.SelfMilliseconds,
						.IdleMilliseconds = source.IdleMilliseconds,
						.Category = source.Category,
						.Owner = source.Owner,
						.Reported = source.Reported
					}
				);
				kept[index] = static_cast<uint32_t>(into.size() - 1);
			}
		}

		void DrawNetworkFlame(const std::vector<DiagnosticSpan> &spans, float capturedFrame) {
			if (spans.empty()) {
				ImGui::TextDisabled("no network or delivery spans recorded yet");
				return;
			}
			const float frame = std::max(capturedFrame, 0.001f);
			std::vector<DiagnosticSpan> measured;
			MeasuredProfilerSpans(spans, measured);
			std::vector<uint32_t> rows;
			const uint32_t rowCount = LayoutDiagnosticRows(measured, rows);
			const ImVec2 origin = ImGui::GetCursorScreenPos();
			const float width = ImGui::GetContentRegionAvail().x;
			constexpr float HEIGHT = 20.0f;
			ImDrawList *draw = ImGui::GetWindowDrawList();
			for (size_t index = 0; index < measured.size(); ++index) {
				const DiagnosticSpan &span = measured[index];
				const float left = origin.x + std::clamp(span.StartMilliseconds / frame, 0.0f, 1.0f) * width;
				const float right =
					origin.x +
					std::clamp((span.StartMilliseconds + span.Milliseconds) / frame, 0.0f, 1.0f) * width;
				const float top = origin.y + static_cast<float>(rows[index]) * HEIGHT;
				const ImVec2 min(left, top);
				const ImVec2 max(std::max(left + 1.0f, right), top + HEIGHT - 2.0f);
				draw->AddRectFilled(min, max, IM_COL32(72, 150, 230, 220));
				draw->PushClipRect(min, max, true);
				draw->AddText(ImVec2(left + 3.0f, top + 2.0f), IM_COL32_WHITE, span.Name.c_str());
				draw->PopClipRect();
				if (ImGui::IsMouseHoveringRect(min, max))
					ImGui::SetTooltip("%s\n%.3f ms measured", span.Name.c_str(), span.Milliseconds);
			}
			ImGui::Dummy(ImVec2(width, static_cast<float>(rowCount) * HEIGHT));
			// Workers ran beside these bars, so their time has no place among them.
			const auto workers = std::ranges::count(spans, true, &DiagnosticSpan::Reported);
			if (workers > 0) ImGui::TextDisabled("%d worker rows are in Stages", static_cast<int>(workers));
		}

		// One stage a row, with what it costs each time apart from what it cost so far.
		void DrawStages(const StageTotals &totals) {
			ImGui::TextDisabled(
				"%llu frames, %.1f s. \"each run\" is the mean of one run: replication runs once a tick.",
				static_cast<unsigned long long>(totals.Frames()),
				totals.Seconds()
			);
			if (!ImGui::BeginTable(
					"network stages", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit
				))
				return;
			ImGui::TableSetupColumn("stage", ImGuiTableColumnFlags_WidthStretch);
			ImGui::TableSetupColumn("each run ms");
			ImGui::TableSetupColumn("this frame ms");
			ImGui::TableSetupColumn("self ms");
			ImGui::TableSetupColumn("runs");
			ImGui::TableSetupColumn("total ms");
			ImGui::TableHeadersRow();
			for (const StageRow *row : totals.Rows()) {
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				const float indent = 12.0f * static_cast<float>(row->Depth);
				if (indent > 0.0f) ImGui::Indent(indent);
				ImGui::TextUnformatted(row->Name.c_str());
				if (indent > 0.0f) ImGui::Unindent(indent);
				if (row->Reported) {
					ImGui::SameLine();
					ImGui::TextDisabled("worker");
					ImGui::SetItemTooltip(
						"Thread time inside the stage above. Workers run side by side, so these can add up "
						"to more than it."
					);
				}
				ImGui::TableNextColumn();
				ImGui::Text("%.3f", row->MillisecondsPerRun());
				ImGui::TableNextColumn();
				ImGui::Text("%.3f", row->FrameMilliseconds);
				ImGui::SetItemTooltip("%.3f ms of it idle", row->FrameIdleMilliseconds);
				ImGui::TableNextColumn();
				ImGui::Text("%.3f", row->FrameSelfMilliseconds);
				ImGui::TableNextColumn();
				ImGui::Text("%llu", static_cast<unsigned long long>(row->Runs));
				ImGui::TableNextColumn();
				ImGui::Text("%.1f", row->TotalMilliseconds);
			}
			ImGui::EndTable();
		}
	}

	void NetworkSamples::Observe(double nowSeconds, uint64_t down, uint64_t up) {
		if (Filled == 0) {
			// **The first observation seeds and does not measure.** A ring whose
			// first sample counted every byte since the process started would
			// show one enormous spike on the frame the panel is first opened,
			// which is exactly when somebody is deciding whether to believe it.
			At = 0;
			Filled = 1;
			Points[0] = Sample{.Seconds = nowSeconds, .Down = down, .Up = up};
			return;
		}

		const Sample &last = Points[At];
		if (nowSeconds - last.Seconds < INTERVAL) {
			return;
		}

		At = (At + 1) % CAPACITY;
		Points[At] = Sample{.Seconds = nowSeconds, .Down = down, .Up = up};
		Filled = std::min<size_t>(Filled + 1, CAPACITY);
	}

	NetworkRates NetworkSamples::Rates() const {
		if (Filled < 2) {
			return {};
		}

		// The oldest sample still in the ring against the newest. Not the last
		// two: a pair one interval apart is one frame's noise, and what the
		// panel is being read for is whether a transfer is moving.
		const size_t oldest = (At + CAPACITY - (Filled - 1)) % CAPACITY;
		const Sample &first = Points[oldest];
		const Sample &last = Points[At];

		const double elapsed = last.Seconds - first.Seconds;
		if (elapsed <= 0.0) {
			return {};
		}

		NetworkRates rates;
		rates.DownPerSecond = static_cast<double>(last.Down - first.Down) / elapsed;
		rates.UpPerSecond = static_cast<double>(last.Up - first.Up) / elapsed;
		rates.WindowSeconds = elapsed;
		return rates;
	}

	void Editor::RebuildContentClients() {
		// **Both are rebuilt together and from one settings block**, because
		// they read one list: a role edited in the preferences page changes
		// which of them a row belongs to, and rebuilding one would leave the
		// other holding the previous answer.
		const engine::delivery::DeliverySettings settings = Content.ToSettings();

		if (ExportInProgress()) {
			CancelExport();
			Say("asset export cancelled because content sources changed", engine::core::LogLevel::Warning);
		}

		ContentClient.reset();
		ContentUploads.reset();
		ContentSamples = NetworkSamples{};

		// **Everything the old client's answers and measurements were recorded in goes with it.**
		// `ContentAsked` is what stops a name being requested twice, and it was
		// keyed to a client that no longer exists - so saving the Content page
		// mid-session left every asset already named permanently unfetchable
		// against the new sources, which reads as the new origin being empty.
		// `ContentPending` and `ContentIssued` hold request ids belonging to the
		// dead client and would be asked about a live one. `mono.client` clears
		// its own set for this reason when it rebuilds; the editor did not.
		ContentAsked.clear();
		State->ContentPlanetMaps.Refused.clear();
		ContentScannedAtRevision.clear();
		GraphScannedAtRevision.clear();
		ContentPending.clear();
		ContentIssued.clear();
		State->ContentDecoding.EachName([this](engine::core::Name name) {
			State->ContentDecoding.Forget(name);
		});
		ForgetContentPulls();
		State->ContentMissing = {};
		ContentRequested = false;
		ContentReportedTotal = 0;

		if (settings.IsValid()) {
			ContentClient = engine::delivery::MakeAssetClient(settings);
		} else {
			// Said once, here, rather than as a failed fetch later. The two
			// reasons are worth separating because they are fixed on different
			// pages: no key is a trust problem and no source is an address one.
			ContentStatus =
				Content.PublisherKey.empty()
					? "no publisher key - nothing can be fetched, because nothing could be verified"
					: "no usable read source - check the addresses and that a row is enabled";
			// What ships with the program needs neither.
			engine::delivery::DeliverySettings shipped;
			shipped.Packaged = settings.Packaged;
			ContentClient = engine::delivery::MakeAssetClient(shipped);
		}

		// **The assets panel's tabs are the same list read a different way**, so
		// they are rebuilt with the clients rather than waiting for somebody to
		// reopen the panel. An origin added on the Content page and no tab for
		// it reads as the row not having been saved.
		//
		// **Rebuilt without asking the origins**, unlike `RefreshStoreContents`.
		// This runs at start-up and on every save of the Content page, and
		// `MakeOriginLister` waits for an answer with a ceiling on the wait - a
		// mistyped address with a key beside it would then be a stall on a path
		// nobody chose. The tab says it has not been asked, and Refresh asks.
		AssetTabs = BuildCatalogue(Content);
		AssetTabsRevision++;

		// **Built even when delivery is not.** An uploader verifies nothing, so
		// it does not need a publisher key - and an editor being used to *seed*
		// an origin is exactly the case where no manifest has been signed yet
		// and `DeliverySettings::IsValid` is false.
		ContentUploads = engine::delivery::MakeUploader(settings);
	}

	engine::delivery::AssetClient *Editor::SourcedContentClient() const {
		return ContentClient && !ContentClient->Settings().Sources.empty() ? ContentClient.get() : nullptr;
	}

	void Editor::PumpAssetExport() {
		if (!ActiveExportRequest) {
			return;
		}

		PumpAssetGrounding(ExportAssetGrounding, SourcedContentClient());
		if (ExportAssetGrounding.State == AssetGroundingState::WaitingForCatalogue) {
			ActiveExportPhase = ExportPhase::ValidateCatalogue;
		} else if (ExportAssetGrounding.State == AssetGroundingState::Fetching) {
			ActiveExportPhase = ExportPhase::FetchAssets;
		} else if (ExportAssetGrounding.State == AssetGroundingState::CopyingRaw) {
			ActiveExportPhase = ExportPhase::CopyRawFiles;
		}
		if (ExportAssetGrounding.State == AssetGroundingState::Complete) {
			ActiveExportPhase = ExportPhase::ValidateCdnSources;
			FinishAssetExport();
		} else if (ExportAssetGrounding.State == AssetGroundingState::Failed) {
			Say("asset export failed: " + ExportAssetGrounding.Error, engine::core::LogLevel::Error);
			CancelExport();
			ActiveExportPhase = ExportPhase::Failed;
		}
	}

	void Editor::PumpContent(double frameSeconds) {
		ContentSeconds += frameSeconds;

		// **Content timing scopes rather than one, because "content costs 0.1 ms in an idle
		// editor" is not an answer.** The things under here are a delivery
		// client polling a socket, a demand scan over every world's instances, a
		// decode-and-upload of whatever arrived and an upload queue - and in an editor with
		// nothing downloading they cost very different amounts for very
		// different reasons. One bar labelled `content` could only say that the
		// total was small and non-zero, which is exactly the reading that
		// prompts somebody to go looking and find nothing.
		//
		// `content.deliver` was three of those at once, and the reading it gave
		// on an idle frame was almost entirely the demand scan rather than the
		// client it was named after. The names now match `mono.client`'s, so a
		// figure from one program means the same thing in the other.
		// Whether or not there is a client by now: the meshes are registered already.
		CollectContentShapes();
		if (ContentClient) {
			{
				ENGINE_PROFILE_CAT("content.deliver", engine::core::ProfileCategory::Assets);
				ContentClient->Pump();
			}
			DrainContent();
		}
		// Script-authored graphs and packaged assets need no origin, so they are found
		// even before (or without) a content catalogue.
		if (!ContentRequested) CollectOriginFreeContent();
		(void)RefreshLiveImageGraphs();
		PumpAssetExport();
		PumpAssetImports();
		PumpPlanets();

		if (ContentUploads) {
			ENGINE_PROFILE_CAT("content.upload", engine::core::ProfileCategory::Assets);
			ContentUploads->Pump();
			for (const engine::delivery::UploadOutcome &outcome : ContentUploads->Take()) {
				if (!outcome.Delivered) {
					// **Failures are logged and successes are not.** A tree of
					// three hundred files would otherwise be three hundred log
					// lines nobody reads; the counters say how it went and the
					// log says what went wrong.
					ENGINE_WARN(
						"upload: {} → {}: {}",
						outcome.File.filename().string(),
						outcome.Destination,
						outcome.Detail
					);
				}
			}

			if (ContentUploads->Remaining() == 0 && UploadQueued > 0) {
				const engine::delivery::UploadCounters &counters = ContentUploads->Counters();
				ContentStatus = std::to_string(counters.Stored) + " stored, " +
								std::to_string(counters.Skipped) + " already there, " +
								std::to_string(counters.Refused + counters.Failed) + " failed";
				ENGINE_INFO("upload: {}", ContentStatus);
				UploadQueued = 0;
			}
		}

		uint64_t down = 0;
		if (ContentClient) {
			down = ContentClient->Counters().TransferredBytes;
		}
		const uint64_t up = ContentUploads ? ContentUploads->Counters().SentBytes : 0;
		ContentSamples.Observe(ContentSeconds, down, up);
	}

	void Editor::EachOpenWorld(const std::function<void(engine::ecs::Store &)> &body) {
		// **Every world, not only the one on screen.** An editor has several
		// open - a server's beside a client's during Play - and a mesh
		// registered into the renderer is registered for all of them, so a
		// catalogue filled for one would leave `TrianglesCount` answering zero
		// in the others for no reason anybody could see.
		// `EachWorld` rather than `Worlds`, which returns the list by value: this
		// runs several times a frame between content work, and each call was a
		// heap allocation for a list it walked once.
		Universe->EachWorld([this, &body](engine::world::WorldId world) {
			Universe->Enter(world, [&body](engine::ecs::Store &store) { body(store); });
		});
	}

	void Editor::DrainContent() {
		// **The editor fetches content, which it did not before at all.** Its
		// delivery client existed and nothing ever asked it for anything, so a
		// `MeshPart` in a viewport drew the fallback cube however good its
		// `MeshId` was - the renderer had never been handed a mesh. This is
		// `Client::PumpContent`'s policy, one program over.
		if (!ContentRequested && ContentClient->Ready()) {
			ContentRequested = true;
			ENGINE_INFO("assets: catalogue ready - content is fetched as the worlds name it");

			// **The list of what there is, handed to the worlds once.** Not the
			// content - the *names*. A scene has no other way to find out what a
			// store published: since v0.10 nothing is fetched by kind, so
			// `ContentService:GetMeshes()` reports only what something already
			// asked for, and a scene reading it can never be the thing that asks.
			//
			// Cheap, and worth saying how cheap: a few hundred strings, once,
			// against the 6.9 GB that asking by kind used to pull through
			// `Pump`. Naming one of these is still what fetches it.
			PublishManifestNames();
		}

		if (ContentRequested) {
			// **Named apart from the delivery client**, because they answer
			// different questions and only one of them is "is anything
			// arriving". An idle editor's `content.deliver` reading was almost
			// entirely this: a walk of every world for the names its instances
			// carry, recomputing a bit-identical answer at the frame rate. One
			// bar covering both could only say the total was small and non-zero,
			// which is exactly the reading that sends somebody looking in the
			// delivery client and finding nothing.
			ENGINE_PROFILE_CAT("content.demand", engine::core::ProfileCategory::Assets);
			{
				ENGINE_PROFILE_CAT("content.demand.catalogue", engine::core::ProfileCategory::Assets);
				OfferPublishedNames();
			}
			{
				ENGINE_PROFILE_CAT("content.demand.references", engine::core::ProfileCategory::Assets);
				RequestShownContent();
			}
		}

		// **How much decoding and uploading one frame will do**, and the same
		// allowance the client's own intake uses. Content arrives in bursts - a
		// scene names forty meshes at once and the origin answers them together
		// - and this loop used to drain every completed request in the frame
		// that noticed them, which is a third of a second in one frame and an
		// editor that stops responding while somebody's model set lands.
		//
		// `IntakeBudget` says why it is bytes rather than a count, why what does
		// not fit is deferred rather than dropped, and why the first arrival of
		// a frame is admitted however large it is.
		// **The decode-and-upload half, named apart from the fetch.** Everything
		// below reads bytes that have already arrived and turns them into
		// meshes, textures and collision shapes - which is where a burst of
		// arrivals actually costs a frame, and it is not the delivery client.
		// The same split the client makes, so the two programs' frame graphs can
		// be read against each other.
		ENGINE_PROFILE_CAT("content.intake", engine::core::ProfileCategory::Assets);

		ContentBudget.Begin();
		State->RegisterBudget.Begin();
		State->ContentDecoding.Collect(State->RegisterBudget, [this](client::DecodedContent &asset) {
			RegisterDecoded(asset);
		});

		size_t kept = 0;
		for (const engine::delivery::RequestId id : ContentPending) {
			if (ContentClient->StateOf(id) == engine::delivery::RequestState::Pending) {
				ContentPending[kept++] = id;
				continue;
			}

			// **Held rather than dropped.** An arrival this frame cannot take is
			// still an arrival; putting it back in the pending list is what
			// makes the budget a delay instead of a loss.
			if (!ContentBudget.Admits() || State->ContentDecoding.Full()) {
				ContentBudget.Defer();
				ContentPending[kept++] = id;
				continue;
			}

			// **Read before the take, because a take is what destroys it.** A
			// failed request answers no asset and therefore no name, and the
			// name is what has to be unmarked - the half `D00107` warned about,
			// where unmarking only on arrival leaves a misspelled sheet expected
			// for ever and the marker never appears for the one case it exists
			// for.
			const engine::core::Name asked(ContentClient->NameOf(id));

			std::optional<engine::delivery::Asset> asset = ContentClient->Take(id);

			// **On the request finishing, not on it succeeding**, and above
			// every `continue` below so no branch can forget. An arrival needs
			// no call - `AddTexture` clears it - but doing it here as well costs
			// a hash and removes the question. What is still to be decoded stays
			// expected, and `RegisterDecoded` unmarks it.
			const bool decodes = asset && client::ContentDecoder::Decodes(asset->Kind, asset->Name);
			if (!decodes) Renderer.StopExpectingTexture(asked);

			if (!asset) {
				// The client keeps a failed request until it is told to forget it,
				// and every pump walks over what it keeps.
				(void)ContentClient->Cancel(id);
				State->ContentMissing.Note(asked.Text());
				if (engine::assets::FormOfName(asked.Text()) == engine::assets::ContentForm::Planet)
					engine::scene::RefusePlanetMap(State->ContentPlanetMaps, asked);
				continue;
			}

			const engine::core::Name name(asset->Name);
			RecordContentAssetPull(name, asset->Kind, asset->Bytes.size());
			if (ContentResident.Contains(name, asset->Kind, asset->Root)) {
				Renderer.StopExpectingTexture(name);
				continue;
			}
			ContentBudget.Spend(asset->Bytes.size());
			if (decodes) {
				// In the format Studio opens its audio device in.
				State->ContentDecoding.Start(*std::move(asset), {});
				continue;
			}
			engine::core::ByteReader reader(asset->Bytes);

			if (asset->Kind == engine::assets::AssetKind::ImageGraph) {
				engine::imagegraph::Diagnostic diagnostic;
				const std::string_view encoded(
					reinterpret_cast<const char *>(asset->Bytes.data()), asset->Bytes.size()
				);
				if (ImageGraphContent.Admit(asset->Name, asset->Root.ToHex(), encoded, diagnostic)) {
					ContentResident.Remember(name, asset->Kind, asset->Root);
				} else if (!diagnostic.Message.empty()) {
					RecordContentAssetFailure(name);
					ENGINE_WARN("content: graph {} refused: {}", asset->Name, diagnostic.Message);
				}
			} else if (asset->Kind == engine::assets::AssetKind::Shader) {
				// **Only what a runtime can read.** GLSL routes to this kind too
				// - what somebody publishes is what they wrote - and
				// `IsRuntimeReadable` is what says it has not been baked yet.
				// A baked module is registered as a graph shader under its asset
				// name, so a `raster` or `dispatch` node whose `shader`
				// parameter names it uses it. Material fragments keep their own
				// `AddShader` route; this store keys every variant by stage.
				if (engine::assets::IsRuntimeReadable(asset->Name)) {
					engine::assets::ShaderData shader;
					std::string failure;
					// A material graph's bake serves every world the editor has open.
					const auto add = [&] {
						if (shader.ShaderAbi != engine::render::BAKED_SURFACE_ABI)
							return Renderer.AddGraphShader(name, shader, failure);
						failure = Shaders.InstallBaked(name, shader).value_or(std::string{});
						return failure.empty();
					};
					if (!engine::assets::Shader::Read(reader, shader) || !add()) {
						ENGINE_WARN(
							"content: shader '{}' not registered: {}",
							asset->Name,
							failure.empty() ? "unreadable" : failure
						);
						RecordContentAssetFailure(name);
						continue;
					}
					ContentShaders++;
				}
				RecordContentAssetFootprint(name, asset->Bytes.size(), 0, 0);
				ContentResident.Remember(name, asset->Kind, asset->Root);
			} else if (asset->Kind == engine::assets::AssetKind::Animation) {
				engine::assets::PlayableClip animation;
				if (!engine::assets::PlayableClip::Read(reader, animation)) {
					RecordContentAssetFailure(name);
					continue;
				}
				EachOpenWorld([&name, &animation](engine::ecs::Store &store) {
					(void)engine::render::RecordAnimation(store, name, animation);
				});
				ContentAnimationFacts[name.Id()] = animation;
				ContentAnimations++;
				RecordContentAssetFootprint(name, asset->Bytes.size(), 0, 0);
				ContentResident.Remember(name, asset->Kind, asset->Root);
			} else if (asset->Kind == engine::assets::AssetKind::Video) {
				const size_t bytes = asset->Bytes.size();
				State->Videos.Open(name, std::move(asset->Bytes), {});
				RecordContentAssetFootprint(name, bytes, 0, 0);
				ContentResident.Remember(name, asset->Kind, asset->Root);
			} else if (asset->Kind == engine::assets::AssetKind::Material) {
				engine::assets::MaterialData material;
				if (!engine::assets::Material::Read(reader, material)) {
					RecordContentAssetFailure(name);
					continue;
				}
				// **All seven, built once and recorded together.** A material is
				// one thing; recording its colour and forgetting its normals
				// would draw a part textured and flat, which reads as the normal
				// map being broken rather than absent.
				const engine::scene::MaterialMaps maps = MaterialMapsOf(material);
				EachOpenWorld([&name, &maps](engine::ecs::Store &store) {
					engine::scene::RecordMaterial(store, name, maps);
				});
				ContentMaterials++;
				RecordContentAssetFootprint(name, asset->Bytes.size(), 0, 0);
				ContentResident.Remember(name, asset->Kind, asset->Root);
			}
		}
		ContentPending.resize(kept);

		// Asked of every world, as one may have opened since a file failed.
		const std::vector<engine::core::Name> &never = State->ContentPlanetMaps.Refused;
		if (const bool sources = !ContentClient->Exhausted(); !never.empty() || !sources)
			EachOpenWorld([&](engine::ecs::Store &store) {
				client::RefusePlanetMaps(store, never, sources);
			});

		// Appended after the walk, never during it - a mesh names its own
		// sheets while this vector is being drained, and pushing to a container
		// being iterated is what cost the client a whole debugging round.
		ContentPending.insert(ContentPending.end(), ContentIssued.begin(), ContentIssued.end());
		ContentIssued.clear();

		// **Said whenever the queue empties on a different total than last time,
		// where it used to be said exactly once.** An editor is not a client: a
		// client names its content at load and then stops, so one line at the end
		// of the first drain described the whole session. An editor's whole job is
		// to name content *later* - somebody picks a mesh, and that is the moment
		// they want to know whether it arrived.
		//
		// The once-only version reported `0 mesh(es)` on the frame the catalogue
		// opened and then never spoke again, so every asset chosen after start-up
		// loaded in silence. When the picker beside it was also dropping every
		// choice, the two failures were indistinguishable from one: nothing
		// changed on screen and nothing was written down.
		//
		// **Gated on the counts rather than on the queue**, so a pump that drains
		// nothing new says nothing - otherwise this would be a line per frame for
		// the life of the editor.
		const size_t total = ContentMeshes + ContentTextures + ContentMaterials + ContentAnimations;
		if (ContentPending.empty() && State->ContentDecoding.Waiting() == 0 &&
			total != ContentReportedTotal) {
			ContentReportedTotal = total;
			ENGINE_INFO(
				"assets: {} mesh(es), {} texture(s), {} material(s) and {} animation(s) registered",
				ContentMeshes,
				ContentTextures,
				ContentMaterials,
				ContentAnimations
			);
		}
	}

	void Editor::CollectContentShapes() {
		// All of a frame's at once: each change makes a world's physics look at every
		// collider that names a mesh.
		engine::scene::CollisionShapes arrived;
		const size_t baked =
			State->ContentCollision.Collect([&](const engine::scene::CollisionShapes &shapes) {
				engine::game::MergeCollisionShapes(arrived, shapes);
			});
		if (baked == 0) return;
		ENGINE_PROFILE_CAT("collision register", engine::core::ProfileCategory::Assets);
		// **Kept as well as given out, because a world can arrive after a mesh does** -
		// the argument `ContentMeshFacts` makes, and `PrepareWorld` is where it is spent.
		// They all share the one bake.
		engine::game::MergeCollisionShapes(ContentShapes, arrived);
		EachOpenWorld([&arrived](engine::ecs::Store &store) {
			engine::game::MergeCollisionShapes(store, arrived);
		});
	}

	void Editor::RegisterDecoded(client::DecodedContent &asset) {
		const engine::core::Name name = asset.Name;
		// Whether it was read or not: a sheet nobody can read is a missing one.
		Renderer.StopExpectingTexture(name);
		if (!asset.Refusal.empty()) {
			ENGINE_WARN("content: {} {}", name.Text(), asset.Refusal);
			RecordContentAssetFailure(name);
			if (engine::assets::FormOfName(name.Text()) == engine::assets::ContentForm::Planet)
				engine::scene::RefusePlanetMap(State->ContentPlanetMaps, name);
			return;
		}
		// Two requests for one asset may be decoded side by side.
		if (ContentResident.Contains(name, asset.Kind, asset.Root)) return;

		if (asset.Kind == engine::assets::AssetKind::Mesh) {
			ENGINE_PROFILE_CAT("mesh register", engine::core::ProfileCategory::Assets);
			const engine::assets::MeshData &mesh = *asset.Mesh;
			// A mesh's own sheets, at the one point their names are
			// readable - they live inside the mesh file, so the demand pass
			// cannot see them.
			for (const engine::assets::Submesh &submesh : mesh.Submeshes) {
				if (!submesh.Texture.empty()) {
					(void)RequestContentAsset(engine::core::Name(submesh.Texture));
				}
			}
			{
				ENGINE_PROFILE_CAT("mesh upload", engine::core::ProfileCategory::Render);
				if (!Renderer.AddMesh(name, mesh)) {
					RecordContentAssetFailure(name);
					return;
				}
			}
			const AssetFootprint footprint = MeshFootprint(mesh);
			RecordContentAssetFootprint(
				name, footprint.DecodedBytes, footprint.CpuResidentBytes, footprint.GpuResidentBytes
			);
			VisualResourceRevision++;
			ContentMeshes++;
			ContentScannedAtRevision.clear();
			GraphScannedAtRevision.clear();
			ContentResident.Remember(name, asset.Kind, asset.Root);

			// The hull and the soup, baked once on the pool for every world. See
			// `game::ArrivingCollision` for what a collider is until then. Nothing
			// collides with a level of detail.
			if (engine::assets::IsAuthored(name.Text())) State->ContentCollision.Bake(name, asset.Mesh);

			// **Kept, because a world can arrive after a mesh does.**
			// `PrepareWorldIn` gives a newly created or restored world these
			// facts before its scripts or property panel read them.
			const auto &facts = ContentMeshFacts[name.Id()] = std::move(asset.Facts);
			EachOpenWorld([&name, &facts](engine::ecs::Store &store) {
				engine::script::RecordMeshFacts(store, name, facts);
			});
		} else if (asset.Kind == engine::assets::AssetKind::Texture) {
			ENGINE_PROFILE_CAT("texture register", engine::core::ProfileCategory::Assets);
			const engine::assets::TextureData &image = asset.Texture;
			if (!Renderer.AddTexture(name, image)) {
				RecordContentAssetFailure(name);
				return;
			}
			const engine::scene::FlipbookFacts facts{
				.Side = image.FlipbookSide,
				.Frames = image.FlipbookFrames,
				.FrameRate = image.FlipbookFrameRate,
				.FrameDurations = image.FlipbookFrameDurations,
				.CumulativeEnds = {},
			};
			ContentTextureFacts[name.Id()] = facts;
			EachOpenWorld([&](engine::ecs::Store &store) {
				(void)engine::scene::RecordTexture(store, name, facts);
			});
			const AssetFootprint footprint = TextureFootprint(image);
			RecordContentAssetFootprint(
				name, footprint.DecodedBytes, footprint.CpuResidentBytes, footprint.GpuResidentBytes
			);
			VisualResourceRevision++;
			ContentTextures++;
			ContentResident.Remember(name, asset.Kind, asset.Root);
		} else if (asset.Kind == engine::assets::AssetKind::Audio) {
			const size_t held = asset.Samples->Data().size_bytes();
			if (held == 0 || !State->Sounds.Catalogue.Add(name, asset.Samples)) {
				RecordContentAssetFailure(name);
				ENGINE_WARN("content: {} is not kept - no room for its samples", name.Text());
				return;
			}
			RecordContentAssetFootprint(name, held, held, 0);
			ContentResident.Remember(name, asset.Kind, asset.Root);
		} else if (asset.Planet != nullptr) {
			// Kept for the worlds that open later, which share the one map.
			KeepPlanetMap(name, asset.Planet);
			const size_t held = asset.Planet->Cells().size_bytes();
			RecordContentAssetFootprint(name, held, held, 0);
			ContentResident.Remember(name, asset.Kind, asset.Root);
		}
	}

	void Editor::PublishManifestNames() {
		const engine::assets::Manifest *catalogue = ContentClient ? ContentClient->Catalogue() : nullptr;
		if (catalogue == nullptr) {
			return;
		}

		// **Runtime-readable only.** A `.pmx` and a `.amesh` are both
		// `AssetKind::Mesh` and only the second is something the runtime decodes,
		// so offering both would put names in a scene's list that can be named,
		// fetched and then refused - a cell drawing the fallback cube with a
		// perfectly good string behind it. `assets::IsRuntimeReadable` is the same
		// filter the asset picker applies, and a second opinion here would be a
		// script disagreeing with the editor about what works.
		PublishedMeshNames.clear();
		for (const engine::assets::AssetEntry *entry : catalogue->OfKind(engine::assets::AssetKind::Mesh)) {
			if (entry != nullptr && engine::assets::IsRuntimeReadable(entry->Name) &&
				engine::assets::IsAuthored(entry->Name)) {
				PublishedMeshNames.emplace_back(entry->Name);
			}
		}

		ENGINE_INFO("assets: {} published mesh(es) offered to the worlds", PublishedMeshNames.size());
		OfferPublishedNames();
	}

	void Editor::OfferPublishedNames() {
		if (PublishedMeshNames.empty()) {
			return;
		}

		// **Every pump, not once when the catalogue opened.** Worlds appear after
		// that moment and routinely: pressing Play mints a server world and a
		// client replica, and both run scripts. Offering once left those two with
		// an empty list, so the mesh grid placed its six built-ins during editing
		// and stayed at six through the whole play session - which reads exactly
		// like a store with nothing in it.
		//
		// **Guarded on the count, so the common case is a comparison.** The list
		// only ever changes on a republish, and copying a few hundred names into
		// every world every pump would be work proportional to the store on a
		// path that runs at the frame rate.
		EachOpenWorld([this](engine::ecs::Store &store) {
			const auto *held = store.Resource<engine::scene::PublishedCatalogue>();
			if (held != nullptr && held->Meshes.size() == PublishedMeshNames.size()) {
				return;
			}
			(void)engine::scene::RecordPublishedMeshes(store, PublishedMeshNames);
		});
	}

	void Editor::RequestShownContent() {
		// **Bounded per pump, which is the whole of what "asynchronously" can
		// mean here.** `delivery/Client.hpp` forbids a background thread - a
		// completion arriving at a moment scheduling chose would be a desync -
		// so `Pump` does its work on this thread, and the unit it fetches is a
		// *bundle*. Issuing five hundred requests at once therefore asks for
		// five hundred bundles' worth of decompression before the next frame.
		//
		// Issuing a few per pump turns the same load into content appearing over
		// a second or two, which is what an editor opening a large place should
		// look like. Unissued names stay in the member queue; rescanning an
		// unchanged world to reconstruct that queue was the idle cost this gate
		// removes.
		std::vector<engine::core::Name> &wanted = WantedContent;
		{
			ENGINE_PROFILE_CAT("content.demand.scan", engine::core::ProfileCategory::Assets);
			Universe->EachWorld([this, &wanted](engine::world::WorldId world) {
				Universe->Enter(world, [this, world, &wanted](engine::ecs::Store &store) {
					const uint64_t revision = client::WantedContentRevision(store);
					const auto scanned = ContentScannedAtRevision.find(world.Index);
					if (scanned != ContentScannedAtRevision.end() && scanned->second == revision) {
						return;
					}
					ContentScannedAtRevision[world.Index] = revision;
					std::vector<engine::core::Name> references;
					client::CollectWantedContent(store, references);
					auto &graphs = ImageGraphReferences[world.Index];
					graphs.clear();
					for (const auto name : references) {
						if (engine::imagegraph::IsReference(name.Text()))
							graphs.push_back(name);
						else
							wanted.push_back(name);
					}
				});
			});
		}

		size_t issued = 0;
		size_t kept = 0;
		{
			ENGINE_PROFILE_CAT("content.demand.issue", engine::core::ProfileCategory::Assets);
			for (const engine::core::Name &name : wanted) {
				if (issued >= REQUESTS_PER_PUMP) {
					wanted[kept++] = name;
					continue;
				}
				if (RequestContentAsset(name)) {
					issued++;
				}
			}
		}
		wanted.resize(kept);
	}

	void Editor::CollectOriginFreeContent() {
		ENGINE_PROFILE_CAT("content.demand.origin-free", engine::core::ProfileCategory::Assets);
		Universe->EachWorld([this](engine::world::WorldId world) {
			Universe->Enter(world, [this, world](engine::ecs::Store &store) {
				const uint64_t revision = client::WantedContentRevision(store);
				const auto scanned = GraphScannedAtRevision.find(world.Index);
				if (scanned != GraphScannedAtRevision.end() && scanned->second == revision) return;
				GraphScannedAtRevision[world.Index] = revision;
				std::vector<engine::core::Name> references;
				client::CollectWantedContent(store, references);
				auto &graphs = ImageGraphReferences[world.Index];
				graphs.clear();
				for (const auto name : references) {
					const std::string_view text = name.Text();
					if (engine::imagegraph::IsReference(text)) graphs.push_back(name);
					// Not counted per pump as the full scan does: the client bounds
					// how much of the folder one pump reads.
					if (engine::assets::IsPackagedName(text)) (void)RequestContentAsset(name);
				}
			});
		});
	}

	bool Editor::RequestContentAsset(const engine::core::Name &asset) {
		// The already-asked probe first: a changed world sends every name it carries
		// through here, almost all were seen before, and `Name::Text()` takes a lock.
		if (!asset.IsValid() || ContentAsked.contains(asset.Id())) return false;
		// What a world makes itself is nowhere to be fetched. Noted, so that the next
		// look at it is the probe alone.
		if (client::IsMadeHere(asset.Text())) {
			ContentAsked.insert(asset.Id());
			return false;
		}
		if (engine::imagegraph::IsReference(asset.Text())) {
			engine::imagegraph::Reference reference;
			if (!engine::imagegraph::ParseReference(asset.Text(), reference) ||
				reference.Kind != engine::imagegraph::ReferenceKind::Asset)
				return false;
			return RequestContentAsset(engine::core::Name(reference.Name));
		}
		if (!ContentClient || !ContentAsked.insert(asset.Id()).second) {
			return false;
		}

		// **The same door the shipped client has**, and it is here rather than
		// only there because a rule that holds in a game binary and not in the
		// editor is one an author meets for the first time after shipping.
		if (const engine::assets::ContentForm form = engine::assets::FormOfName(asset.Text());
			!engine::assets::ContentPolicy::Process(engine::assets::ContentVerb::Handle).Allows(form)) {
			ContentStatus = "not asking for " + std::string(asset.Text()) + " - " +
							engine::assets::Describe(form) + " content is turned off";
			ENGINE_INFO("content: {}", ContentStatus);
			if (form == engine::assets::ContentForm::Planet)
				engine::scene::RefusePlanetMap(State->ContentPlanetMaps, asset);
			return false;
		}

		ContentIssued.push_back(ContentClient->Request(asset.Text()));

		// **Marked before the answer, which is the whole point.** Until this
		// request finishes, a part naming this sheet draws as the default
		// material rather than as the purple marker - so a scene load looks like
		// untextured parts becoming textured instead of a purple shimmer. See
		// `render::ChooseTexture`; the unmark is in `DrainContent`, on the
		// request finishing rather than on it succeeding.
		Renderer.ExpectTexture(asset);
		return true;
	}

	const engine::imagegraph::Document *Editor::FindLiveImageGraph(engine::core::Name asset) const {
		const auto *record = ImageGraphContent.Find(asset.Text());
		return record ? &record->Authored : nullptr;
	}

	bool Editor::RefreshLiveImageGraphs(std::span<const WorldId> drawn) {
		using namespace engine;
		bool changed = false;
		std::vector<client::ImageGraphWorld> worlds;
		Universe->EachWorld([&](world::WorldId world) {
			const auto owner = Universe->NameOf(world);
			// Upload local pixels before graph evaluation observes their revisions.
			if (drawn.empty() && (ModeOf(world) != RunMode::Play || ClientSettings.EnableEditableImages))
				Universe->Enter(world, [&](ecs::Store &store) {
					changed = EditableImages.Refresh(store, Renderer, owner) > 0 || changed;
				});
			// Every world reads one content store, so a graph file is shared by all.
			worlds.push_back(
				{.World = world,
				 .Owner = owner,
				 .References = ImageGraphReferences[world.Index],
				 .Resting = std::ranges::find(drawn, world) == drawn.end()}
			);
		});
		std::erase_if(ImageGraphReferences, [&](const auto &entry) {
			return std::ranges::none_of(worlds, [&](const auto &world) {
				return world.World.Index == entry.first;
			});
		});
		const std::function<void(core::Name, core::Name)> request = [this](core::Name asset, core::Name) {
			(void)RequestContentAsset(asset);
		};
		changed = LiveGraphs.Refresh(
					  {.Worlds = *Universe,
					   .Renderer = Renderer,
					   .Meshes = ImageGraphMeshes,
					   .Content = ImageGraphContent,
					   .Request = request,
					   .SkipTemplates = true},
					  worlds
				  ) ||
				  changed;
		if (changed) ++VisualResourceRevision;
		return changed;
	}

	void Editor::UploadStore() {
		if (!ContentUploads) {
			ContentStatus = "no write source - give a row the write role and an ingest key";
			return;
		}

		// **`raw/` and not `processed/`.** What an origin's inbox wants is
		// content, and `processed/` is a *published* store - chunks under hash
		// names plus a signed manifest, which would arrive as several thousand
		// unrecognisable files. The far end publishes what it receives; sending
		// it something already published would be publishing twice.
		const engine::assets::LocalPaths paths = engine::assets::DefaultLocalPaths();

		std::error_code failure;
		if (!std::filesystem::is_directory(paths.Raw, failure)) {
			ContentStatus = "nothing to upload - the content store is empty";
			return;
		}

		size_t queued = 0;
		for (std::filesystem::recursive_directory_iterator walk(
				 paths.Raw, std::filesystem::directory_options::skip_permission_denied, failure
			 );
			 walk != std::filesystem::recursive_directory_iterator();
			 walk.increment(failure)) {
			if (failure) {
				break;
			}
			if (walk->is_regular_file(failure) && ContentUploads->Add(walk->path())) {
				queued++;
			}
		}

		UploadQueued = queued;
		ContentStatus = std::to_string(queued) + " file(s) queued to " +
						std::to_string(ContentUploads->Destinations().size()) + " destination(s)";
		ENGINE_INFO("upload: {}", ContentStatus);
	}

	void Editor::DownloadAsset(const std::string &name) {
		if (SourcedContentClient() == nullptr) {
			ContentStatus = "delivery is not configured - see the Content page in Preferences";
			return;
		}
		if (name.empty()) {
			return;
		}

		const engine::delivery::RequestId id = ContentClient->Request(name);
		if (!id.IsValid()) {
			ContentStatus = "could not ask for " + name;
			return;
		}

		Downloads.push_back(PendingDownload{.Name = name, .Id = id});
		ContentStatus = "asked for " + name;
	}

	void Editor::CollectDownloads() {
		if (!ContentClient) {
			Downloads.clear();
			return;
		}

		for (size_t index = 0; index < Downloads.size();) {
			PendingDownload &pending = Downloads[index];
			const engine::delivery::RequestState state = ContentClient->StateOf(pending.Id);

			if (state == engine::delivery::RequestState::Pending) {
				index++;
				continue;
			}

			if (state == engine::delivery::RequestState::Ready) {
				std::optional<engine::delivery::Asset> asset = ContentClient->Take(pending.Id);
				if (asset) {
					// **Into the local store, under the hash of what arrived.**
					// A download that landed somewhere else would be a second
					// place content lives, and the whole reason the store is
					// content-addressed is that there is one.
					const engine::assets::LocalPaths paths = engine::assets::DefaultLocalPaths();
					if (engine::assets::EnsureLocalStore(paths)) {
						const std::filesystem::path stored =
							paths.Raw /
							(asset->Root.ToHex() + std::filesystem::path(asset->Name).extension().string());
						std::ofstream out(stored, std::ios::binary | std::ios::trunc);
						out.write(
							reinterpret_cast<const char *>(asset->Bytes.data()),
							static_cast<std::streamsize>(asset->Bytes.size())
						);
						ContentStatus = out.good() ? pending.Name + " - " +
														 ReadableRate(asset->Bytes.size()) + " into the store"
												   : pending.Name + " - could not be written";
					}
				}
			} else {
				ContentStatus = pending.Name + " - every source was tried and none answered";
				(void)ContentClient->Cancel(pending.Id);
				State->ContentMissing.Note(pending.Name);
			}

			Downloads.erase(Downloads.begin() + static_cast<ptrdiff_t>(index));
		}
	}

	void Editor::DrawNetwork() {
		if (!ShowNetwork) {
			return;
		}

		if (!BeginPanel("Network", &ShowNetwork)) {
			ImGui::End();
			return;
		}

		CollectDownloads();

		const NetworkRates rates = ContentSamples.Rates();

		// --- what is moving right now -----------------------------------------
		//
		// First, and emphasised, because it is the one row somebody opens this
		// panel to see. Everything below it is a total, and a total cannot say
		// whether a transfer is progressing.
		ImGui::SeparatorText("Right now");

		std::vector<const engine::replication::LinkHistory *> links;
		for (const WorldRun &run : Runs)
			for (const std::unique_ptr<PlayLink> &link : run.Links)
				if (link != nullptr) links.push_back(&link->History());
		const NetworkRates play = PlayTraffic(links);

		// Two wires that have nothing to do with each other: a play's clients are in this
		// process, and content comes from an origin.
		if (ImGui::BeginTable("##rates", 3, ImGuiTableFlags_SizingStretchSame)) {
			ImGui::TableSetupColumn("");
			ImGui::TableSetupColumn("down");
			ImGui::TableSetupColumn("up");
			ImGui::TableHeadersRow();
			const auto row = [](const std::string &label, const NetworkRates &rate, const char *note) {
				const bool measured = rate.WindowSeconds > 0.0;
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(label.c_str());
				ImGui::SetItemTooltip("%s", note);
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(measured ? PerSecond(rate.DownPerSecond).c_str() : "-");
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(measured ? PerSecond(rate.UpPerSecond).c_str() : "-");
			};
			row("Play, " + std::to_string(links.size()) + " client(s)",
				play,
				"Replication between the server and the clients of this play, over the last second. They are "
				"in this process, so without a simulated network these are the messages' own bytes.");
			row("Content",
				rates,
				"Compressed bytes from read origins and to write origins, over the last few seconds. Content "
				"already in the cache crosses no wire.");
			ImGui::EndTable();
		}

		const MissingContent &missing = State->ContentMissing;
		if (ImGui::BeginTable("##requests", 2, ImGuiTableFlags_SizingStretchProp)) {
			ImGui::TableSetupColumn("##what", ImGuiTableColumnFlags_WidthStretch, 0.45f);
			ImGui::TableSetupColumn("##value", ImGuiTableColumnFlags_WidthStretch, 0.55f);
			if (ContentClient) {
				const engine::delivery::RequestDiagnostics diagnostics = ContentClient->Diagnostics();
				NetworkRow(
					"Content waiting",
					std::to_string(diagnostics.Pending) + " request(s), " +
						std::to_string(diagnostics.TransportActive) + " on the wire",
					"requests waiting on a manifest, source, local read, or verification"
				);
				NetworkRow(
					"Content to take in",
					std::to_string(diagnostics.Ready) + " request(s)",
					"here and verified, waiting for a frame with time to decode them"
				);
				NetworkRow(
					"Content not found",
					std::to_string(missing.Count) + " name(s)",
					"names a world uses that no source has"
				);
			}
			if (ContentUploads) {
				NetworkRow("Uploads queued", std::to_string(ContentUploads->Remaining()));
			}
			ImGui::EndTable();
		}
		if (missing.Count > 0 && ImGui::TreeNode("##missing", "Names not found")) {
			for (const std::string &name : missing.Names)
				ImGui::BulletText("%s", name.c_str());
			if (missing.Count > missing.Names.size())
				ImGui::TextDisabled(
					"and %llu more", static_cast<unsigned long long>(missing.Count - missing.Names.size())
				);
			ImGui::TreePop();
		}

		ImGui::SeparatorText("Network profiler");
		StageTotals &stages = State->NetworkStages;
		const auto capture = [&] {
			CaptureNetwork(NetworkProfiler.Spans);
			NetworkProfiler.FrameMilliseconds = engine::core::FrameGraph::FrameMilliseconds();
			NetworkProfiler.UnmarkedMilliseconds = engine::core::FrameGraph::UnmarkedMilliseconds();
			NetworkProfiler.Dropped = engine::core::FrameGraph::Dropped();
			stages.Observe(NetworkProfiler.Spans, NetworkProfiler.FrameMilliseconds);
		};
		if (!NetworkProfiler.Paused) capture();
		if (ImGui::Button(NetworkProfiler.Paused ? "Resume capture" : "Pause capture"))
			NetworkProfiler.Paused = !NetworkProfiler.Paused;
		ImGui::SameLine();
		if (ImGui::Button("Snapshot timings")) {
			stages.Clear();
			capture();
			NetworkProfiler.Paused = true;
		}
		ImGui::SetItemTooltip("Holds this one frame, with no totals from before it");
		ImGui::SameLine();
		if (ImGui::Button("Reset totals")) stages.Clear();
		ImGui::TextDisabled(
			"frame %.3f ms, unmarked %.3f ms, %zu dropped",
			NetworkProfiler.FrameMilliseconds,
			NetworkProfiler.UnmarkedMilliseconds,
			NetworkProfiler.Dropped
		);
		if (ImGui::BeginTabBar("network profile", ImGuiTabBarFlags_DrawSelectedOverline)) {
			if (ImGui::BeginTabItem("Stages")) {
				DrawStages(stages);
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Flame graph")) {
				DrawNetworkFlame(NetworkProfiler.Spans, NetworkProfiler.FrameMilliseconds);
				ImGui::EndTabItem();
			}
			ImGui::EndTabBar();
		}

		// --- play clients -----------------------------------------------------
		//
		// The network they are all on, then one inspector for each.
		ImGui::SeparatorText("Play network");
		client::NetworkPanelSample shown;
		client::DescribeNetwork(shown, Settings.Network, true);
		const client::NetworkPanelChoice choice =
			client::DrawNetworkConditions("play network", shown, Settings.Network.Extra);
		if (choice.Change) SimulateNetwork(*choice.Change);
		if (choice.InterruptSeconds > 0.0) InterruptNetwork(choice.InterruptSeconds);
		for (const WorldRun &run : Runs) {
			for (const std::unique_ptr<PlayLink> &link : run.Links) {
				if (link == nullptr) continue;
				const LinkReport &report = link->Report();
				const std::string name = Universe != nullptr
											 ? std::string(Universe->NameOf(link->ReplicaWorld()).Text())
											 : "client";
				const std::string title = name + "  " + client::FormatBytes(report.TotalBytes) + " in " +
										  std::to_string(report.TotalMessages) + " messages###traffic-" +
										  name;
				if (ImGui::CollapsingHeader(title.c_str()))
					client::DrawNetworkInspector(name.c_str(), client::NetworkPanelSampleOf(link->History()));
			}
		}

		// --- downloading ------------------------------------------------------

		ImGui::SeparatorText("Downloading");

		if (SourcedContentClient() == nullptr) {
			ImGui::TextColored(
				ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled),
				"not configured - Preferences > Content needs a publisher key and a readable source"
			);
		} else {
			const engine::delivery::DeliveryCounters &counters = ContentClient->Counters();

			if (ImGui::BeginTable("##down", 2, ImGuiTableFlags_SizingStretchProp)) {
				ImGui::TableSetupColumn("##what", ImGuiTableColumnFlags_WidthStretch, 0.45f);
				ImGui::TableSetupColumn("##value", ImGuiTableColumnFlags_WidthStretch, 0.55f);

				NetworkRow("Manifest", ContentClient->Ready() ? "verified" : "waiting");
				NetworkRow(
					"Cache hits",
					std::to_string(counters.CacheHits),
					"assets served without touching a source"
				);
				NetworkRow("Cache misses", std::to_string(counters.CacheMisses));
				NetworkRow("Bundles", std::to_string(counters.Bundles));
				NetworkRow(
					"Transferred", ReadableRate(counters.TransferredBytes), "as it travelled - compressed"
				);
				NetworkRow("Expanded", ReadableRate(counters.ExpandedBytes), "what those became");

				// **The pair is what answers 'did this travel compressed'**, and
				// it is a question about the wire - so it is measured at it
				// rather than inferred from a setting. See `DeliveryCounters`.
				if (counters.TransferredBytes > 0) {
					char ratio[32];
					std::snprintf(
						ratio,
						sizeof(ratio),
						"%.2fx",
						static_cast<double>(counters.ExpandedBytes) /
							static_cast<double>(counters.TransferredBytes)
					);
					NetworkRow("Compression", ratio);
				}

				NetworkRow(
					"Source failures",
					std::to_string(counters.SourceFailures),
					"times a source was passed over"
				);

				ImGui::EndTable();
			}

			// **Verification failures get their own line and a colour**, because
			// they are not an operational event. A source that is down is
			// ordinary; a source serving bytes that do not match a signed root
			// is corruption or an attack, and burying it in a table of totals is
			// how it gets missed.
			if (counters.VerificationFailures > 0) {
				ImGui::TextColored(
					ImVec4(0.95f, 0.45f, 0.35f, 1.0f),
					"%llu payload(s) did not verify against the signed manifest",
					static_cast<unsigned long long>(counters.VerificationFailures)
				);
			}

			ImGui::SetNextItemWidth(-90.0f);
			ImGui::InputTextWithHint(
				"##fetch", "an asset name from the manifest", DownloadName, sizeof(DownloadName)
			);
			ImGui::SameLine();
			ImGui::BeginDisabled(DownloadName[0] == '\0');
			if (ImGui::Button("Fetch", ImVec2(80.0f, 0.0f))) {
				DownloadAsset(DownloadName);
			}
			ImGui::EndDisabled();

			for (const PendingDownload &pending : Downloads) {
				ImGui::BulletText("%s - waiting", pending.Name.c_str());
			}
		}

		// --- uploading --------------------------------------------------------

		ImGui::SeparatorText("Uploading");

		if (!ContentUploads) {
			ImGui::TextColored(
				ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled),
				"no write source - give a row the write role and an ingest key in Preferences > Content"
			);
		} else {
			const engine::delivery::UploadCounters &counters = ContentUploads->Counters();

			if (ImGui::BeginTable("##up", 2, ImGuiTableFlags_SizingStretchProp)) {
				ImGui::TableSetupColumn("##what", ImGuiTableColumnFlags_WidthStretch, 0.45f);
				ImGui::TableSetupColumn("##value", ImGuiTableColumnFlags_WidthStretch, 0.55f);

				NetworkRow("Destinations", std::to_string(ContentUploads->Destinations().size()));
				NetworkRow("Stored", std::to_string(counters.Stored));
				NetworkRow(
					"Already there",
					std::to_string(counters.Skipped),
					"the probe that makes a re-upload cheap"
				);
				NetworkRow("Sent", ReadableRate(counters.SentBytes));
				NetworkRow(
					"Refused",
					std::to_string(counters.Refused),
					"wrong key, or an origin that takes no writes"
				);
				NetworkRow("Failed", std::to_string(counters.Failed));
				ImGui::EndTable();
			}

			for (const engine::delivery::Source &target : ContentUploads->Destinations()) {
				ImGui::BulletText("%s - %s", target.Name.c_str(), target.Location.c_str());
			}

			ImGui::BeginDisabled(ContentUploads->Remaining() > 0);
			if (ImGui::Button("Upload the content store")) {
				UploadStore();
			}
			ImGui::EndDisabled();

			if (ContentUploads->Remaining() > 0 && UploadQueued > 0) {
				const size_t done = UploadQueued > ContentUploads->Remaining()
										? UploadQueued - ContentUploads->Remaining()
										: 0;
				ImGui::SameLine();
				ImGui::Text("%zu / %zu", done, UploadQueued);
			}
		}

		if (!ContentStatus.empty()) {
			ImGui::Separator();
			ImGui::TextWrapped("%s", ContentStatus.c_str());
		}

		ImGui::End();
	}
}

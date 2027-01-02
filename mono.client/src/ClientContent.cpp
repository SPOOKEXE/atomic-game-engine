#include "ContentSequence.hpp"
#include "FrameObservation.hpp"

#include <engine/assets/CompressedAnimation.hpp>
#include <engine/assets/ContentForm.hpp>
#include <engine/assets/DeliveryProfile.hpp>
#include <engine/assets/Manifest.hpp>
#include <engine/assets/Material.hpp>
#include <engine/assets/Packaged.hpp>
#include <engine/assets/Shader.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Paths.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/game/CollisionContent.hpp>
#include <engine/imagegraph/Reference.hpp>
#include <engine/render/presentation/Animation.hpp>
#include <engine/render/resources/AutomaticMeshLod.hpp>
#include <engine/render/resources/ShaderBake.hpp>
#include <engine/scene/Audio.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/content/MeshCatalogue.hpp>
#include <engine/scene/content/PublishedCatalogue.hpp>
#include <engine/scene/content/TextureCatalogue.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/script/MeshSource.hpp>

#include <algorithm>
#include <chrono>
#include <client/Client.hpp>
#include <client/ContentDemand.hpp>
#include <unordered_set>

namespace client {
	static uint64_t ContentRequestKey(engine::core::Name owner, engine::core::Name asset) {
		return (uint64_t(owner.Id()) << 32) | asset.Id();
	}

	void Client::RefreshContentBindings() {
		ContentBindings.clear();
		Universe_->EachWorld([&](engine::world::WorldId world) {
			if (Universe_->IsRemote(world)) return;
			const auto owner = Universe_->NameOf(world);
			ContentBindings.push_back({owner, owner});
			Universe_->Enter(world, [&](engine::ecs::Store &store) {
				const auto *replica = store.Resource<engine::world::Replica>();
				if (replica && replica->Of.IsValid() && replica->Of != owner)
					ContentBindings.push_back({replica->Of, owner});
			});
		});
		if (!PortalImages) return;
		Universe_->EachWorld([&](engine::world::WorldId world) {
			if (!Universe_->IsRemote(world))
				PortalImages->SetContentOwner(world, Universe_->NameOf(world), ContentBindings);
		});
	}

	void Client::PumpContent() {
		RefreshContentBindings();
		ContentBudget.Begin();
		RegisterBudget.Begin();
		ContentWorlds.assign(Simulated.begin(), Simulated.end());
		if (ReportedJoin) ContentWorlds.push_back(Replicated);
		PumpContent(*ContentState, ContentWorlds);
		if (PortalPrevious) PumpContent(*PortalPrevious->Content, std::span(&PortalPrevious->World, 1));
		if (PortalNext && PortalNext->Content && PortalNext->World.IsValid())
			PumpContent(*PortalNext->Content, std::span(&PortalNext->World, 1));
		for (const auto &copy : PortalCopies)
			if (copy->Content && copy->World.IsValid())
				PumpContent(*copy->Content, std::span(&copy->World, 1));
	}

	engine::assets::DeliveryProfile Client::ChosenContentProfile() const {
		if (Settings.ContentProfile == "auto") {
#if defined(__ANDROID__) || (defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE)
			return engine::assets::DeliveryProfile::Mobile;
#else
			return engine::assets::DeliveryProfile::Desktop;
#endif
		}
		if (const auto profile = engine::assets::DeliveryProfileOf(Settings.ContentProfile)) return *profile;
		ENGINE_WARN("content: '{}' is no content profile, so plain assets are used", Settings.ContentProfile);
		return engine::assets::DeliveryProfile::Base;
	}

	void Client::BuildPackagedClient(ContentSession &content) {
		engine::delivery::DeliverySettings settings;
		settings.Profile = ChosenContentProfile();
		settings.Packaged = engine::assets::PackagedRoot();
		InstallContentClient(content, engine::delivery::MakeAssetClient(settings));
		content.PackagedOnly = true;
	}

	bool Client::BuildContentClient(ContentSession &content) {
		engine::delivery::DeliverySettings settings;
		settings.CachePath = Settings.ContentCache;
		settings.AllowedHosts = Settings.ContentAllowedHosts;
		settings.StreamVideos = true;
		settings.Profile = ChosenContentProfile();
		settings.Packaged = engine::assets::PackagedRoot();
		// **A key pinned here is kept and a server's is only ever a fallback.** A
		// pinned client refuses rather than downgrades, which is the same position
		// `ConnectorSettings::ServerIdentity` takes one module along. The
		// development defaults are not a pin and give way to a server's key.
		const ContentTrust trust = ChooseContentTrust(
			Settings.ContentSources,
			Settings.ContentPublisherKey,
			Settings.ContentDevelopmentDefaults,
			content.PublisherKey
		);
		settings.Sources = MergeContentSources(
			trust.Configured,
			content.OfferedSources,
			content.Relay ? std::string_view(content.RelayName) : std::string_view()
		);

		if (settings.Sources.empty()) {
			// Nobody named anything and there is no link. The origin on this
			// machine is the historical default and stays it.
			settings.Sources = engine::delivery::DeliverySettings::Default(Settings.ContentCache).Sources;
		}

		if (const auto key = engine::assets::PublicKey::FromHex(trust.PublisherKey)) {
			settings.Publisher = *key;
		} else {
			ENGINE_ERROR("content delivery needs --publisher-key, 64 hex characters");
			ENGINE_ERROR("a client that accepted an unsigned manifest would have no trust boundary");
			return false;
		}

		std::unique_ptr<engine::delivery::AssetClient> built =
			engine::delivery::MakeAssetClient(settings, content.Relay.get());
		if (!built) {
			return false;
		}
		if (!content.Grant.empty()) {
			built->UseGrant(content.Grant);
		}

		InstallContentClient(content, std::move(built));
		ENGINE_INFO(
			"content: {} source(s), first is '{}'", settings.Usable().size(), settings.Usable().front().Name
		);
		return true;
	}

	void Client::InstallContentClient(
		ContentSession &content, std::unique_ptr<engine::delivery::AssetClient> built
	) {
		content.Client = std::move(built);
		content.PackagedOnly = false;
		content.Procedural = std::make_unique<ProceduralContent>();

		// **Everything asked for is asked for again.** A rebuilt client holds none
		// of the previous one's requests, and the demand walk only asks for what
		// it has not asked for - so a set left behind would leave every texture
		// this client already wanted permanently unrequested.
		content.Requested = false;
		content.Reported = false;
		content.Pending.clear();
		content.Issued.clear();
		content.Decoding.EachName([&](engine::core::Name name) { content.Decoding.Forget(name); });
		content.Asked.clear();
		content.NoMaps.clear();
		content.ScannedAtRevision.clear();
		content.GraphScannedAtRevision.clear();
		for (auto &[world, view] : content.Cells)
			view->Streamer.ForgetFetches();
	}

	void Client::EachContentSession(const std::function<void(ContentSession &)> &visit) {
		visit(*ContentState);
		if (PortalPrevious && PortalPrevious->Content) visit(*PortalPrevious->Content);
		if (PortalNext && PortalNext->Content) visit(*PortalNext->Content);
		for (const auto &copy : PortalCopies)
			if (copy->Content) visit(*copy->Content);
	}

	void Client::ForgetRequest(engine::core::Name name) {
		EachContentSession([&](ContentSession &content) {
			for (const auto owner : content.Owners)
				content.Asked.erase(ContentRequestKey(owner, name));
		});
	}

	void Client::ReleaseUnnamedSounds() {
		std::vector<engine::core::Name> named;
		Universe_->EachWorld([&](engine::world::WorldId world) {
			if (Universe_->IsRemote(world)) return;
			Universe_->Enter(world, [&](engine::ecs::Store &store) { CollectWantedContent(store, named); });
		});
		std::unordered_set<uint32_t> kept;
		for (const engine::core::Name name : named)
			kept.insert(name.Id());

		// Only what a session asked for, so that asking again brings it back.
		std::unordered_set<uint32_t> asked;
		EachContentSession([&](const ContentSession &content) {
			for (const uint64_t key : content.Asked)
				asked.insert(static_cast<uint32_t>(key));
		});
		for (const uint32_t id : asked) {
			const engine::core::Name name = engine::core::Name::FromId(id);
			if (!kept.contains(id) && Audible.Remove(name)) ForgetRequest(name);
		}
	}

	void
	Client::AdoptContentDirectory(ContentSession &content, const engine::game::ContentDirectory &directory) {
		// Whose directory this is: a portal's neighbour speaks for itself.
		const engine::net::Endpoint server =
			engine::net::Endpoint::Parse(content.RelayName).value_or(ConnectedServer);
		const OfferedContent accepted = AcceptOfferedContent(directory, Settings.ContentAllowedHosts, server);
		if (accepted.RefusedByAllowList != 0) {
			ENGINE_WARN(
				"content: this client's allow-list refused {} origin(s) the server named",
				accepted.RefusedByAllowList
			);
		}
		if (accepted.RefusedAsPrivate != 0) {
			ENGINE_WARN(
				"content: the server named {} origin(s) inside this network and they were refused; name the "
				"host in this client's allow-list if that is intended",
				accepted.RefusedAsPrivate
			);
		}
		if (accepted.UnresolvedNames != 0) {
			// **One warning rather than a stream of failures.** `Endpoint::Parse`
			// refuses a host *name* on purpose - resolving one blocks on a network
			// service and nothing on the fetch path may block - so a server that
			// named one has a configuration problem, and saying it once at the
			// door is where it is useful.
			ENGINE_WARN(
				"content: the server named {} origin(s) by host name rather than address - a name has to be "
				"resolved before it gets here, so they were skipped",
				accepted.UnresolvedNames
			);
		}

		// A rebuild walks the cache and asks for everything again, so a server
		// that repeats itself must not buy one, and one that never settles stops
		// being listened to.
		const bool same =
			content.Directories != 0 && content.Client != nullptr &&
			content.PublisherKey == directory.PublisherKey &&
			std::equal(
				content.OfferedSources.begin(),
				content.OfferedSources.end(),
				accepted.Permitted.begin(),
				accepted.Permitted.end(),
				[](const engine::delivery::Source &held, const engine::delivery::Source &offered) {
					return held.Name == offered.Name && held.Kind == offered.Kind &&
						   held.Location == offered.Location;
				}
			);
		if (same) {
			if (content.Grant != directory.Grant) {
				content.Grant = directory.Grant;
				content.Client->UseGrant(content.Grant);
			}
			return;
		}
		if (content.Directories >= MAXIMUM_CONTENT_DIRECTORIES) {
			ENGINE_WARN_EVERY(
				5.0, "content: the server keeps moving its content - keeping what it said first"
			);
			return;
		}
		++content.Directories;

		content.OfferedSources = accepted.Permitted;
		content.PublisherKey = directory.PublisherKey;
		content.Grant = directory.Grant;

		if (!BuildContentClient(content)) {
			ENGINE_WARN("content: what the server named could not be used");
		}
	}

	void Client::PumpContent(ContentSession &content, std::span<const engine::world::WorldId> worlds) {
		if (!content.Client) BuildPackagedClient(content);
		std::vector<engine::world::WorldId> addedWorlds;
		for (const auto world : worlds) {
			const auto owner = Universe_->NameOf(world);
			if (std::find(content.Owners.begin(), content.Owners.end(), owner) == content.Owners.end())
				addedWorlds.push_back(world);
		}
		if (content.Client) {
			for (const auto owner : content.Owners) {
				if (std::any_of(worlds.begin(), worlds.end(), [&](auto world) {
						return Universe_->NameOf(world) == owner;
					}))
					continue;
				for (const auto id : content.Pending)
					Renderer.StopExpectingTexture(engine::core::Name(content.Client->NameOf(id)), owner);
				for (const auto id : content.Issued)
					Renderer.StopExpectingTexture(engine::core::Name(content.Client->NameOf(id)), owner);
				content.Decoding.EachName([&](engine::core::Name name) {
					Renderer.StopExpectingTexture(name, owner);
				});
				std::erase_if(content.Asked, [owner](uint64_t key) { return key >> 32 == owner.Id(); });
			}
		}
		content.Owners.clear();
		for (const auto world : worlds)
			content.Owners.push_back(Universe_->NameOf(world));
		if (!addedWorlds.empty()) {
			// New worlds request their own missing names without replaying existing worlds.
			for (const auto world : addedWorlds) {
				content.ScannedAtRevision.erase(world.Index);
				content.GraphScannedAtRevision.erase(world.Index);
			}
			if (content.Requested) OfferPublishedContent(content, addedWorlds);
			if (content.Client) {
				const auto keep = [&](engine::core::Name name) {
					for (const auto owner : content.Owners) {
						content.Asked.insert(ContentRequestKey(owner, name));
						Renderer.ExpectTexture(name, owner);
					}
				};
				for (const auto id : content.Pending)
					keep(engine::core::Name(content.Client->NameOf(id)));
				for (const auto id : content.Issued)
					keep(engine::core::Name(content.Client->NameOf(id)));
				content.Decoding.EachName(keep);
			}
		}
		StreamCells(content, worlds);
		// **Named in pieces rather than as one bar, because "content costs
		// 3 seconds" is not an answer.** The three things under here are a
		// delivery client resolving and verifying bundles, a demand scan over
		// the worlds, and a decode-and-upload of whatever finished - and they
		// stall for entirely different reasons. The whole of this used to have
		// no span at all, so the frame a game finished loading in read as a
		// three-second hole between `pump events` and `simulation`, which is
		// exactly the shape a missing span has and exactly how it was reported.
		ENGINE_PROFILE_CAT("content", engine::core::ProfileCategory::Assets);

		if (!content.Requested && content.Client->Ready()) {
			content.Requested = true;

			// **Nothing is requested by kind, which is what v0.10 ended.** The
			// unit that travels is a *bundle*, so asking for every mesh and
			// every material asks for essentially every bundle in the store -
			// and `AssetClient::Pump` resolves, verifies and decompresses all of
			// it synchronously, because the contract forbids a background
			// thread. On this repository's own store that was 6.9 GB through one
			// function on the frame the client started.
			//
			// `client/ContentDemand.hpp` carries both failures this replaces.
			ENGINE_INFO("content: catalogue ready - assets are fetched as the world names them");

			// **The manifest's mesh names, handed to the world once.** Names, not
			// content - a few hundred strings against the 6.9 GB above. It is the
			// only way a scene can find out what there is to name, because the
			// catalogue it can otherwise read holds what has already been asked
			// for. `scene/PublishedCatalogue.hpp` carries the whole argument, and
			// naming one of these is still what fetches it.
			OfferPublishedContent(content, worlds);
		}

		// Transform and clock updates leave the content-reference revision unchanged.

		// Without a source there is no catalogue to wait for. What is not packaged
		// fails at once, and is asked for again when a source is named.
		if (content.Requested || content.PackagedOnly) {
			ENGINE_PROFILE_CAT("content.demand", engine::core::ProfileCategory::Assets);
			{
				ENGINE_PROFILE_CAT("content.demand.references", engine::core::ProfileCategory::Assets);
				RequestWantedContent(content, worlds);
			}
		} else
			RequestOriginFreeContent(content, worlds);

		{
			// Apply completions between frames, outside render passes.
			ENGINE_PROFILE_CAT("content.deliver", engine::core::ProfileCategory::Assets);
			content.Client->Pump();
		}

		// **How much decoding and uploading one frame will do**, and the same
		// allowance the studio's own intake uses for the same reason: content
		// arrives in bursts, and draining every completed request in the frame
		// that noticed them is a frame that takes a third of a second when
		// somebody walks into a room full of new models. `IntakeBudget` says why
		// it is bytes rather than a count and why the first arrival is always
		// admitted.

		ENGINE_PROFILE_CAT("content.intake", engine::core::ProfileCategory::Assets);
		if (!content.PackagedOnly) {
			content.Procedural->BeginFrame();
			for (const engine::world::WorldId id : worlds)
				Universe_->Enter(id, [&](engine::ecs::Store &store) {
					content.Procedural->PumpWorld(store, *content.Client, ContentBudget);
				});
			content.Procedural->EndFrame(*content.Client);
		}

		// All of a frame's shapes at once: each change makes a world's physics look at
		// every collider that names a mesh.
		engine::scene::CollisionShapes arrived;
		const size_t baked = content.Collision.Collect([&](const engine::scene::CollisionShapes &shapes) {
			engine::game::MergeCollisionShapes(arrived, shapes);
		});
		if (baked > 0)
			for (const engine::world::WorldId id : worlds)
				Universe_->Enter(id, [&arrived](engine::ecs::Store &store) {
					engine::game::MergeCollisionShapes(store, arrived);
				});

		content.Decoding.Collect(RegisterBudget, [&](DecodedContent &asset) {
			RegisterDecoded(content, worlds, asset);
		});

		size_t kept = 0;
		for (const engine::delivery::RequestId id : content.Pending) {
			const engine::delivery::RequestState state = content.Client->StateOf(id);
			if (state == engine::delivery::RequestState::Pending) {
				content.Pending[kept++] = id;
				continue;
			}

			// Held rather than dropped: an arrival this frame cannot take is
			// still an arrival, and putting it back is what makes the budget a
			// delay instead of a loss.
			if (!ContentBudget.Admits() || content.Decoding.Full()) {
				ContentBudget.Defer();
				content.Pending[kept++] = id;
				continue;
			}

			// **Read before the take, because a take is what destroys it.** A
			// failed request answers no asset and therefore no name, and the
			// name is what has to be unmarked - see `render::ChooseTexture`.
			const engine::core::Name asked(content.Client->NameOf(id));

			std::optional<engine::delivery::Asset> asset = content.Client->Take(id);

			// **On the request finishing, not on it succeeding**, and above
			// every `continue` below so no branch can forget. Unmarking only on
			// arrival would leave a misspelled sheet expected for ever, which is
			// precisely the case the purple marker exists for. What is still to be
			// decoded stays expected, and `RegisterDecoded` unmarks it.
			const bool decodes = asset && ContentDecoder::Decodes(asset->Kind, asset->Name);
			if (!decodes)
				for (const auto owner : content.Owners)
					Renderer.StopExpectingTexture(asked, owner);

			if (!asset) {
				// Failed, or already taken. Either way there is nothing more to
				// wait for; `delivery` has already counted it. A failed request is
				// kept until somebody says so, and every pump walks over it.
				(void)content.Client->Cancel(id);
				if (engine::assets::FormOfName(asked.Text()) == engine::assets::ContentForm::Planet)
					content.NoMaps.push_back(asked);
				continue;
			}

			ContentBudget.Spend(asset->Bytes.size());
			if (decodes) {
				// The device's format when there is one, and the graph's default when
				// there is not. A machine with no output still registers its sounds,
				// so a headless run exercises everything but the last hop.
				content.Decoding.Start(
					*std::move(asset),
					{.Format = Sound ? Sound->Format() : engine::audio::AudioFormat{},
					 .DropOversizedMips = true}
				);
				continue;
			}

			// **The name is published as-is, extension included.** A
			// `SurfaceAppearance` naming `characters/skin.atex` and a manifest
			// carrying `characters/skin.atex` have to be the same string or the
			// lookup misses - and the one place that could diverge is here.
			const engine::core::Name name(asset->Name);
			engine::core::ByteReader reader(asset->Bytes);

			if (asset->Kind == engine::assets::AssetKind::ImageGraph) {
				engine::imagegraph::Diagnostic diagnostic;
				const std::string_view encoded(
					reinterpret_cast<const char *>(asset->Bytes.data()), asset->Bytes.size()
				);
				if (!content.GraphContent.Admit(asset->Name, asset->Root.ToHex(), encoded, diagnostic) &&
					!diagnostic.Message.empty())
					ENGINE_WARN("content: graph {} refused: {}", asset->Name, diagnostic.Message);
			} else if (asset->Kind == engine::assets::AssetKind::Material) {
				engine::assets::MaterialData material;
				// The one decode on this path with no span of its own.
				ENGINE_PROFILE_CAT("material decode", engine::core::ProfileCategory::Engine);
				if (!engine::assets::Material::Read(reader, material)) {
					ENGINE_WARN("content: {} is not a material this engine reads", asset->Name);
					continue;
				}

				// **World data, not renderer state**, exactly as the triangle
				// count and the flipbook layout above are - and for the sharper
				// version of the same reason: the renderer never sees a material
				// at all. `ResolveMaterials` turns one into a texture name on a
				// part, in `shared`, so a headless server resolves the same
				// materials the client does.
				// **All seven, built once and recorded together.** A material is
				// one thing; recording its colour and forgetting its normals
				// would draw a part textured and flat, which reads as the normal
				// map being broken rather than absent.
				engine::scene::MaterialMaps maps{
					.Colour = engine::core::Name(material.ColourMap),
					.Normal = engine::core::Name(material.NormalMap),
					.Roughness = engine::core::Name(material.RoughnessMap),
					.Occlusion = engine::core::Name(material.OcclusionMap),
					.Height = engine::core::Name(material.HeightMap),
					.Metalness = engine::core::Name(material.MetalnessMap),
					.Emissive = engine::core::Name(material.EmissiveMap),
					.PackedPbr = engine::core::Name(material.PackedPbrMap),
					.RoughnessChannel = material.RoughnessChannel,
					.OcclusionChannel = material.OcclusionChannel,
					.HeightChannel = material.HeightChannel,
					.MetalnessChannel = material.MetalnessChannel,
					.SpecularFactor = material.SpecularFactor,
					.TransmissionFactor = material.TransmissionFactor,
					.IndexOfRefraction = material.IndexOfRefraction,
					.Thickness = material.Thickness,
					.Scatter = engine::core::Name(material.ScatterMap),
					.Scattering = material.Scattering,
					.Sparkle = material.Sparkle,
					.SparkleGrains = material.SparkleGrains,
					.Shader = engine::core::Name(material.Shader),
					.Texture0 = engine::core::Name(material.Texture0),
					.Texture1 = engine::core::Name(material.Texture1),
				};
				std::copy(
					std::begin(material.Parameters), std::end(material.Parameters), maps.Parameters.begin()
				);
				maps.ParameterMask = material.ParameterMask;

				// **Deliberately not asked for here**, unlike a mesh's sheets, and
				// the asymmetry is the point. Every material in the catalogue
				// arrives whether anything uses it or not - 295 of them on this
				// store - so fetching each one's sheet on arrival is requesting
				// every texture by kind again, one indirection later, and it
				// refuses 160 of them exactly as before.
				//
				// A material reaches a *part* through `ResolveMaterials`, which
				// writes this name into that part's `SurfaceAppearance::ColourMap`
				// - and that is a field `CollectWantedTextures` already reads. So
				// the demand path needs no special case: the next pump asks for
				// the sheets of the materials something is actually made of.
				for (const engine::world::WorldId world : worlds) {
					Universe_->Enter(world, [&name, &maps](engine::ecs::Store &store) {
						engine::scene::RecordMaterial(store, name, maps);
					});
				}
				ContentMaterials++;
			} else if (asset->Kind == engine::assets::AssetKind::Shader) {
				engine::assets::ShaderData shader;
				if (!engine::assets::Shader::Read(reader, shader) || reader.Remaining() != 0) {
					ENGINE_WARN("content: {} is not a cooked shader this engine reads", asset->Name);
					continue;
				}
				// A material graph's bake serves the shaders its text still matches.
				if (shader.ShaderAbi == engine::render::BAKED_SURFACE_ABI) {
					for (const auto owner : content.Owners)
						if (const auto error = Shaders.InstallBaked(name, shader, owner))
							ENGINE_WARN("content: baked shaders {} refused: {}", asset->Name, *error);
					continue;
				}
				// Material names select the declared material variant, never collection order.
				for (const auto owner : content.Owners) {
					if (const auto error = Shaders.InstallCooked(name, shader, "material", owner))
						ENGINE_WARN("content: shader {} refused: {}", asset->Name, *error);
				}
				// The same module is also a graph shader, so render graph nodes
				// naming it resolve the same way they do in Studio.
				std::string graphFailure;
				if (!Renderer.AddGraphShader(name, shader, graphFailure) &&
					Renderer.Backend().Device != nullptr)
					ENGINE_DEBUG("content: shader {} has no graph stage: {}", asset->Name, graphFailure);
			} else if (asset->Kind == engine::assets::AssetKind::Animation) {
				if (engine::assets::FormOfName(asset->Name) == engine::assets::ContentForm::ASeq) {
					engine::assets::TextureSequenceData sequence;
					engine::scene::FlipbookFacts facts;
					if (!ReadSequenceContent(asset->Name, asset->Bytes, sequence, facts)) {
						ENGINE_WARN("content: {} is not a supported texture sequence", asset->Name);
						continue;
					}
					bool admitted = false;
					for (const auto owner : content.Owners)
						admitted = Renderer.AddTextureSequence(name, sequence, owner) || admitted;
					VisualResourcesChanged = admitted || VisualResourcesChanged;
					if (!admitted && Renderer.Backend().Device != nullptr)
						ENGINE_WARN(
							"content: {} texture sequence exceeds native atlas limits or upload failed",
							asset->Name
						);
					for (const engine::world::WorldId world : worlds) {
						Universe_->Enter(world, [&name, &facts](engine::ecs::Store &store) {
							engine::scene::RecordTexture(store, name, facts);
						});
					}
					ContentTextures++;
					continue;
				}
				engine::assets::PlayableClip animation;
				if (!engine::assets::PlayableClip::Read(reader, animation)) {
					ENGINE_WARN("content: {} is not an animation this engine reads", asset->Name);
					continue;
				}
				const auto record = [&name, &animation](engine::ecs::Store &store) {
					(void)engine::render::RecordAnimation(store, name, animation);
				};
				for (const engine::world::WorldId world : worlds) {
					Universe_->Enter(world, record);
				}
				ContentAnimations++;
			} else if (asset->Kind == engine::assets::AssetKind::Video) {
				const engine::audio::AudioFormat format =
					Sound ? Sound->Format() : engine::audio::AudioFormat{};
				if (asset->Stream) {
					// Played out of the disk cache, so the file never sits in memory.
					Videos.Open(
						name,
						engine::video::VideoFile{
							.Bytes = asset->Stream->Bytes(),
							.Read = [stream = asset->Stream](
										uint64_t offset, std::span<std::byte> into
									) { return stream->Read(offset, into); },
						},
						format
					);
				} else {
					Videos.Open(name, std::move(asset->Bytes), format);
				}
				ContentVideos++;
			}
		}
		if (content.GraphPacing.Due(FramesDrawn, std::chrono::steady_clock::now())) {
			RefreshImageGraphs(content, worlds);
		}
		content.Pending.resize(kept);

		// Asked of every world, as one may have opened since a file failed.
		const bool sources = !content.PackagedOnly && !content.Client->Exhausted();
		if (!content.NoMaps.empty() || !sources)
			for (const engine::world::WorldId id : worlds)
				Universe_->Enter(id, [&](engine::ecs::Store &store) {
					RefusePlanetMaps(store, content.NoMaps, sources);
				});

		// Appended after the walk, never during it. See `RequestTexture`.
		content.Pending.insert(content.Pending.end(), content.Issued.begin(), content.Issued.end());
		content.Issued.clear();

		// Once the replicated world is here too: a catalogue that is ready
		// before the join has had nothing named yet, and would report zero.
		const bool worldHere = Connection == nullptr || Connection->Joined();
		if (content.Requested && content.Pending.empty() && content.Decoding.Waiting() == 0 &&
			!content.Reported && worldHere) {
			content.Reported = true;
			ENGINE_INFO(
				"content: {} mesh(es), {} texture(s), {} material(s), {} animation(s), {} sound(s) and {} "
				"video(s) "
				"registered",
				ContentMeshes,
				ContentTextures,
				ContentMaterials,
				ContentAnimations,
				ContentSounds,
				ContentVideos
			);
		}
	}

	void Client::RegisterDecoded(
		ContentSession &content, std::span<const engine::world::WorldId> worlds, DecodedContent &asset
	) {
		const engine::core::Name name = asset.Name;
		// Whether it was read or not: a sheet nobody can read is a missing one.
		for (const auto owner : content.Owners)
			Renderer.StopExpectingTexture(name, owner);
		if (!asset.Refusal.empty()) {
			ENGINE_WARN("content: {} {}", name.Text(), asset.Refusal);
			if (engine::assets::FormOfName(name.Text()) == engine::assets::ContentForm::Planet)
				content.NoMaps.push_back(name);
			return;
		}

		if (asset.Kind == engine::assets::AssetKind::Mesh) {
			const engine::assets::MeshData &mesh = *asset.Mesh;
			// **A mesh's own sheets, asked for at the one point their names
			// are readable.** `Submesh::Texture` lives in the mesh file, so
			// `CollectWantedTextures` cannot see it - an imported model's
			// twenty sheets would otherwise never be fetched at all now that
			// textures are demand-driven.
			for (const engine::assets::Submesh &submesh : mesh.Submeshes) {
				if (!submesh.Texture.empty()) {
					RequestAsset(content, engine::core::Name(submesh.Texture));
				}
			}

			// The upload, which had no span while its texture sibling did -
			// so a slow mesh looked like time `content` spent on nothing.
			ENGINE_PROFILE_CAT("mesh upload", engine::core::ProfileCategory::Render);
			bool uploaded = false;
			for (const auto owner : content.Owners)
				uploaded = Renderer.AddMesh(name, mesh, owner) || uploaded;
			if (!uploaded) return;
			VisualResourcesChanged = true;
			ContentMeshes++;
			// Newly admitted submesh references must join the next ECS demand scan.
			content.ScannedAtRevision.clear();
			content.GraphScannedAtRevision.clear();

			// **A level the publisher already cooked is fetched, not
			// built.** It arrives through this same branch under the name
			// an automatic ladder looks for.
			const auto cooked = [&](const engine::core::Name &level) {
				if (!content.Client->Knows(level.Text())) return false;
				RequestAsset(content, level);
				return true;
			};
			const auto generated =
				engine::render::BuildAutomaticMeshLods(*Universe_, worlds, name, mesh, cooked);
			if (engine::render::PublishAutomaticMeshLods(*Universe_, Renderer, content.Owners, generated) > 0)
				VisualResourcesChanged = true;

			// **The collision geometry, baked once rather than per
			// world**, on the pool, and given to every world when it is
			// ready. See `game::ArrivingCollision` for what a collider is
			// until then.
			//
			// **Through `game` rather than inline**, because a headless
			// server bakes the same two shapes out of the store it
			// serves: a second copy of the conversion here is how the
			// two would come to disagree about a hull, which reads as a
			// client and a server disagreeing about where a player is
			// standing.
			//
			// Nothing collides with a level of detail.
			if (engine::assets::IsAuthored(name.Text())) content.Collision.Bake(name, asset.Mesh);

			for (const engine::world::WorldId id : worlds) {
				Universe_->Enter(id, [&](engine::ecs::Store &store) {
					engine::script::RecordMeshFacts(store, name, asset.Facts);
				});
			}
		} else if (asset.Kind == engine::assets::AssetKind::Texture) {
			const engine::assets::TextureData &image = asset.Texture;
			{
				ENGINE_PROFILE_CAT("texture upload", engine::core::ProfileCategory::Assets);
				bool uploaded = false;
				for (const auto owner : content.Owners)
					uploaded = Renderer.AddTexture(name, image, owner) || uploaded;
				if (uploaded) {
					VisualResourcesChanged = true;
					ContentTextures++;
				}
			}

			// **Flipbook layout is world data, not renderer state**, exactly
			// as the triangle count above is. A 4x4 animation sheet and a 4x4
			// tile atlas are the same pixels, so the grid, the frame count
			// and the authored rate are what tell an emitter how to play one
			// - and without them every scene using a GIF would have to state
			// numbers the file already holds. See `scene::TextureCatalogue`.
			//
			// Recorded whether or not the upload succeeded: a headless run
			// has no device and still knows what it read.
			if (!image.IsFlipbook()) return;
			const engine::scene::FlipbookFacts facts{
				.Side = image.FlipbookSide,
				.Frames = image.FlipbookFrames,
				.FrameRate = image.FlipbookFrameRate,
				.FrameDurations = image.FlipbookFrameDurations,
				.CumulativeEnds = {},
			};
			for (const engine::world::WorldId id : worlds) {
				Universe_->Enter(id, [&name, &facts](engine::ecs::Store &store) {
					engine::scene::RecordTexture(store, name, facts);
				});
			}
		} else if (asset.Kind == engine::assets::AssetKind::Audio) {
			const engine::audio::SoundRef &ready = asset.Samples;
			if (!Audible.Fits(ready->Data().size_bytes())) ReleaseUnnamedSounds();
			if (ready->Empty() || !Audible.Add(name, ready)) {
				// Not asked for again. The game still names more sound than
				// this client will hold, so a retry would decode it for
				// nothing on every scan.
				ENGINE_WARN("content: {} is not kept - no room for its samples", name.Text());
				return;
			}
			ContentSounds++;
			ENGINE_INFO(
				"content: {} decoded ({:.1f}s, {} Hz, {} channel(s))",
				name.Text(),
				ready->Seconds(),
				ready->Format().SampleRate,
				ready->Format().Channels
			);
		} else if (asset.Planet != nullptr) {
			KeepPlanetMap(content, worlds, name, asset.Planet);
		}
	}

	void Client::KeepPlanetMap(
		ContentSession &content,
		std::span<const engine::world::WorldId> worlds,
		engine::core::Name name,
		const std::shared_ptr<const engine::scene::PlanetMap> &map
	) {
		// What the maps of a session may hold. A server names them, so it does not say how many.
		constexpr size_t PLANET_BYTES = size_t(1) << 30;
		std::unordered_set<uint32_t> named{name.Id()};
		for (const engine::world::WorldId id : worlds)
			Universe_->Enter(id, [&](engine::ecs::Store &store) {
				store.Each<const engine::scene::TerrainPlanet>(
					[&](engine::ecs::Entity, const engine::scene::TerrainPlanet &planet) {
						named.insert(planet.Map.Id());
					}
				);
			});
		// A map is 200 MB, so one that no planet names any more goes, and is asked for again
		// when one does.
		std::vector<engine::core::Name> dropped;
		for (const engine::world::WorldId id : worlds)
			Universe_->Enter(id, [&](engine::ecs::Store &store) {
				size_t held = map->Cells().size_bytes();
				if (const auto *maps = store.Resource<engine::scene::PlanetMaps>()) {
					for (const auto &row : maps->Rows) {
						if (!named.contains(row.Name.Id()))
							dropped.push_back(row.Name);
						else if (row.Name != name)
							held += row.Map->Cells().size_bytes();
					}
				}
				for (const engine::core::Name gone : dropped)
					engine::scene::SetPlanetMap(store, gone, nullptr);
				if (held > PLANET_BYTES) {
					ENGINE_WARN("content: {} is not kept - no room for its map", name.Text());
					engine::scene::RefusePlanetMap(store, name);
				} else {
					engine::scene::SetPlanetMap(store, name, map);
				}
			});
		std::erase(content.NoMaps, name);
		for (const engine::core::Name gone : dropped)
			for (const auto owner : content.Owners)
				content.Asked.erase(ContentRequestKey(owner, gone));
	}

	void
	Client::OfferPublishedContent(ContentSession &content, std::span<const engine::world::WorldId> worlds) {
		// **Named, because it lands in `content`'s self time and is not small.**
		// It walks every entry of the delivery catalogue - nearly two thousand
		// on a filled store - and enters every world to ask what each wants, on
		// a path that runs whenever content has been requested. Unprofiled, that
		// is a chunk of `content` with nothing in it to say what it was.
		ENGINE_PROFILE_CAT("offer published content", engine::core::ProfileCategory::Engine);
		ENGINE_DELTA("client.content.offer");

		const engine::assets::Manifest *catalogue = content.Client ? content.Client->Catalogue() : nullptr;
		if (catalogue == nullptr) {
			return;
		}

		// **Runtime-readable only.** A `.pmx` and a `.amesh` are both
		// `AssetKind::Mesh` and only the second is one this process decodes, so
		// offering both would hand a scene names it can set, fetch and then fail
		// to draw - a part on the fallback cube with a perfectly good string
		// behind it.
		//
		// **And forms this deployment turned off, for the same reason one step
		// further out.** A name a scene can set and this process will refuse to
		// fetch is the same untextured part with a perfectly good string behind
		// it, arrived at by a different route.
		const engine::assets::ContentPolicy &allowed =
			engine::assets::ContentPolicy::Process(engine::assets::ContentVerb::Handle);

		std::vector<engine::core::Name> meshes;
		for (const engine::assets::AssetEntry *entry : catalogue->OfKind(engine::assets::AssetKind::Mesh)) {
			if (entry != nullptr && engine::assets::IsRuntimeReadable(entry->Name) &&
				allowed.AllowsName(entry->Name) && engine::assets::IsAuthored(entry->Name)) {
				meshes.emplace_back(entry->Name);
			}
		}

		// A catalogue belongs only to the worlds served by this content session.
		for (const engine::world::WorldId id : worlds) {
			Universe_->Enter(id, [&meshes](engine::ecs::Store &store) {
				(void)engine::scene::RecordPublishedMeshes(store, meshes);
			});
		}

		ENGINE_INFO("content: {} published mesh(es) offered to the world", meshes.size());
	}

	bool Client::ScanWantedContent(ContentSession &content, engine::world::WorldId world) {
		if (!world.IsValid()) {
			return false;
		}

		const auto owner = Universe_->NameOf(world);
		bool changed = false;
		Universe_->Enter(world, [&content, &changed, world, owner](engine::ecs::Store &store) {
			// **The gate, and it is a small fixed set of integer compares.**
			// `CollectWantedContent`
			// is several walks of the store, and this used to run all of them on
			// every world on every frame - `docs/retired/ARCH_REVIEW.md` F1, which is
			// explicit that this is work that should not happen rather than
			// work to parallelise. `WantedContentRevision` watches only columns
			// that can carry an asset name. Its monotonic component versions survive
			// `ClearChanges`, and membership epochs cover removals, so the reader
			// cannot miss a write between pumps. Particle simulation, transforms,
			// ticks, and additional cameras leave it unchanged.
			const uint64_t revision = WantedContentRevision(store);
			const auto scanned = content.ScannedAtRevision.find(world.Index);
			if (scanned != content.ScannedAtRevision.end() && scanned->second == revision) {
				return;
			}
			content.ScannedAtRevision[world.Index] = revision;

			changed = true;
			ENGINE_DELTA("client.content.scan");
			CollectWantedContent(store, content.Wanted);
			content.GraphReferences[owner.Id()].clear();
		});
		return changed;
	}

	void Client::RequestOriginFreeContent(
		ContentSession &content, std::span<const engine::world::WorldId> worlds
	) {
		ENGINE_PROFILE_CAT("content.origin-free", engine::core::ProfileCategory::Assets);
		std::vector<engine::core::Name> wanted;
		for (const engine::world::WorldId world : worlds) {
			if (!world.IsValid()) continue;
			const auto owner = Universe_->NameOf(world);
			bool changed = false;
			Universe_->Enter(world, [&](engine::ecs::Store &store) {
				const uint64_t revision = WantedContentRevision(store);
				auto &scanned = content.GraphScannedAtRevision[world.Index];
				if (scanned == revision) return;
				scanned = revision;
				changed = true;
				wanted.clear();
				ENGINE_DELTA("client.content.graphs.scan");
				CollectWantedContent(store, wanted);
			});
			if (!changed) continue;
			content.GraphReferences[owner.Id()].clear();
			// Every other name waits for the catalogue.
			for (const engine::core::Name &name : wanted)
				if (engine::imagegraph::IsReference(name.Text()) ||
					engine::assets::IsPackagedName(name.Text()))
					RequestAsset(content, name, owner);
		}
	}

	void
	Client::RequestWantedContent(ContentSession &content, std::span<const engine::world::WorldId> worlds) {
		// Reused rather than made per pump: the steady-state answer is empty and
		// an allocation per world per frame to produce nothing is the same kind
		// of waste the gate below removes.
		content.Wanted.clear();

		for (const engine::world::WorldId id : worlds) {
			content.Wanted.clear();
			HoldCellContent(content, id, ScanWantedContent(content, id));
			for (const engine::core::Name &name : content.Wanted) {
				RequestAsset(content, name, Universe_->NameOf(id));
			}
		}
	}

	void Client::RequestAsset(
		ContentSession &content, const engine::core::Name &texture, engine::core::Name requestingOwner
	) {
		if (!texture.IsValid()) return;
		if (IsMadeHere(texture.Text())) return;
		if (engine::imagegraph::IsReference(texture.Text())) {
			engine::imagegraph::Reference reference;
			if (!engine::imagegraph::ParseReference(texture.Text(), reference)) return;
			for (const auto owner : content.Owners) {
				if (requestingOwner.IsValid() && owner != requestingOwner) continue;
				auto &references = content.GraphReferences[owner.Id()];
				if (std::find(references.begin(), references.end(), texture) == references.end())
					references.push_back(texture);
			}
			if (reference.Kind == engine::imagegraph::ReferenceKind::Asset)
				RequestAsset(content, engine::core::Name(reference.Name), requestingOwner);
			return;
		}
		if (!content.Client) return;
		// Attempts are remembered per owner, including failures. A later world can
		// demand an already-seen name without making old worlds fetch it again.
		const auto alreadyAsked = [&](engine::core::Name owner) {
			return content.Asked.contains(ContentRequestKey(owner, texture));
		};
		if (requestingOwner.IsValid()
				? alreadyAsked(requestingOwner)
				: std::all_of(content.Owners.begin(), content.Owners.end(), alreadyAsked))
			return;
		for (const auto owner : content.Owners)
			content.Asked.insert(ContentRequestKey(owner, texture));
		const auto pending = [&](engine::delivery::RequestId id) {
			return content.Client->NameOf(id) == texture.Text();
		};
		if (std::any_of(content.Pending.begin(), content.Pending.end(), pending) ||
			std::any_of(content.Issued.begin(), content.Issued.end(), pending) ||
			content.Decoding.Holds(texture)) {
			for (const auto owner : content.Owners)
				Renderer.ExpectTexture(texture, owner);
			return;
		}

		// **Refused before the request and not on arrival, so the bytes never
		// cross.** A form this deployment has turned off is one nothing here
		// will decode, and fetching it anyway would spend the link on something
		// destined for a `continue`. Logged once - the insert above is what
		// makes it once - because a name that silently never arrives is exactly
		// the failure the settings layer exists to make legible.
		if (const engine::assets::ContentForm form = engine::assets::FormOfName(texture.Text());
			!engine::assets::ContentPolicy::Process(engine::assets::ContentVerb::Handle).Allows(form)) {
			ENGINE_INFO(
				"content: not asking for {} - {} content is turned off",
				texture.Text(),
				engine::assets::Describe(form)
			);
			if (form == engine::assets::ContentForm::Planet) content.NoMaps.push_back(texture);
			return;
		}

		// **Queued rather than appended, because this is called from inside the
		// walk over `content.Pending`.** A mesh names its own sheets and a
		// material names its colour map, and both are read while draining that
		// vector - pushing to it there is a range-for over a container being
		// grown, which is what it looks like: the walk lost its place and one
		// texture out of the several hundred asked for arrived.
		content.Issued.push_back(content.Client->Request(texture.Text()));

		// **Marked before the answer, which is the whole point.** Until this
		// request finishes, a part naming this sheet draws as the default
		// material rather than as the purple marker - so a scene load looks like
		// untextured parts becoming textured instead of a purple shimmer across
		// every imported model. See `render::ChooseTexture`.
		for (const auto owner : content.Owners)
			Renderer.ExpectTexture(texture, owner);
	}

	void Client::ReleaseAsset(ContentSession &content, engine::core::Name name, engine::core::Name owner) {
		if (engine::imagegraph::IsReference(name.Text())) return;
		content.Asked.erase(ContentRequestKey(owner, name));
		Renderer.StopExpectingTexture(name, owner);
		// Each kind is dropped on its own line, because `||` would stop at the first hit.
		const bool meshDropped = Renderer.DropMesh(name, owner);
		const bool textureDropped = Renderer.DropTexture(name, owner);
		const bool shaderDropped = Renderer.DropContentShader(name, owner);
		VisualResourcesChanged = meshDropped || textureDropped || shaderDropped || VisualResourcesChanged;
		if (std::any_of(content.Owners.begin(), content.Owners.end(), [&](engine::core::Name other) {
				return content.Asked.contains(ContentRequestKey(other, name));
			}))
			return;
		(void)Audible.Remove(name);
		content.Decoding.Forget(name);
		if (!content.Client) return;
		const auto abandon = [&](std::vector<engine::delivery::RequestId> &requests) {
			std::erase_if(requests, [&](engine::delivery::RequestId id) {
				return content.Client->NameOf(id) == name.Text() && content.Client->Cancel(id);
			});
		};
		abandon(content.Pending);
		abandon(content.Issued);
	}
}

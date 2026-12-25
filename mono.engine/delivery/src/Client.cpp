#include <engine/assets/ChunkStore.hpp>
#include <engine/assets/HashTree.hpp>
#include <engine/assets/Packaged.hpp>
#include <engine/assets/Signature.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/delivery/Client.hpp>
#include <engine/delivery/GroupCodec.hpp>
#include <engine/delivery/Relay.hpp>
#include <engine/net/Endpoint.hpp>
#include <engine/net/http/Client.hpp>

#include <algorithm>
#include <charconv>
#include <cstring>
#include <filesystem>
#include <system_error>
#include <unordered_set>
#include <utility>

// The fetch path, and the order of its checks.
//
// **Nothing that arrives is believed before it is verified**, and the order the
// checks run in is the design rather than an implementation detail:
//
// 1. The manifest's signature, against the publisher key in the settings.
//    Nothing else happens until this passes, because everything below is
//    checked *against* the manifest and an unverified manifest checks nothing.
// 2. A group's decompressed length, against what the signed manifest says that
//    bundle weighs. Sized from the manifest and never from the frame, or a few
//    kilobytes on the wire become a multi-gigabyte allocation.
// 3. Every asset cut out of that group, against its root.
//
// A source that fails any of them is passed over and the next one is tried.
// That is what makes a compromised or stale origin able to withhold content and
// unable to substitute it.

namespace engine::delivery {
	namespace {
		// How many bundle fetches may be in flight.
		//
		// Groups stream concurrently so a slow one does not
		// hold up the others. Bounded rather than unlimited because each is a
		// socket and a decompression buffer.
		constexpr size_t MAXIMUM_BUNDLES_IN_FLIGHT = 4;

		// How many bundles a local store may be read out of in one pump.
		//
		// **One, because a store read is not a fetch and the two cost the caller
		// entirely different things.** A wire fetch is a socket: four of them in
		// flight cost this thread almost nothing, which is what
		// `MAXIMUM_BUNDLES_IN_FLIGHT` is sized for. A `dir:` source has no wire,
		// so `Start` reads the file, verifies every member against the signed
		// manifest and writes them all to the cache before it returns - measured
		// at about 10 ms a bundle in `release` on this repository's own store.
		// Four of those is a 40 ms frame, which is the hitch a game shows while
		// it loads, and it is the frame the editor and every dev build take.
		//
		// The cost of one is that a local load takes more pumps. That is the
		// trade the whole intake path already makes: `IntakeBudget` spends
		// latency to keep a frame's work bounded, and this is the same currency
		// one layer down.
		constexpr size_t MAXIMUM_STORE_BUNDLES_PER_PUMP = 1;

		// A bundle past this is expanded and verified a piece at a time into the
		// cache, and fetched from an HTTP origin in ranges. It is what a
		// publisher fills a group to at most, so past it is one large asset.
		constexpr uint64_t STREAMED_BUNDLE_BYTES = 32ull * 1024 * 1024;

		// How much of a streamed bundle's frame one request asks for.
		constexpr uint64_t FRAME_RANGE_BYTES = 8ull * 1024 * 1024;

		// The largest answer taken off a socket when large bundles come in ranges.
		// The manifest is the longest thing still fetched whole. The transport's
		// own ceiling is for uploads, and an origin that filled it on every fetch
		// would hold gigabytes here.
		constexpr uint64_t MAXIMUM_ANSWER_BYTES = 64ull * 1024 * 1024;

		// How many expanded bytes the bundles in flight may add up to. A larger
		// one travels alone.
		constexpr uint64_t MAXIMUM_BYTES_IN_FLIGHT = 128ull * 1024 * 1024;

		// How many finished bytes may wait for the caller to take them. Past it
		// nothing more is read or fetched, so a world naming a whole catalogue
		// is a queue and not that catalogue in memory.
		constexpr uint64_t MAXIMUM_HELD_BYTES = 256ull * 1024 * 1024;

		// How much one pump reads back from the cache, all of it hashed on the
		// caller's thread. The first read is always allowed.
		constexpr uint64_t MAXIMUM_CACHE_BYTES_PER_PUMP = 32ull * 1024 * 1024;

		// How much of the packaged folder one pump reads, for the reason above. The
		// first file is always read, however large.
		constexpr size_t MAXIMUM_PACKAGED_BYTES_PER_PUMP = 8 * 1024 * 1024;

		std::string ToHex(std::span<const std::byte> bytes) {
			static constexpr char DIGITS[] = "0123456789abcdef";
			std::string hex;
			hex.reserve(bytes.size() * 2);
			for (const std::byte value : bytes) {
				hex.push_back(DIGITS[(static_cast<unsigned>(value) >> 4) & 0xF]);
				hex.push_back(DIGITS[static_cast<unsigned>(value) & 0xF]);
			}
			return hex;
		}

		// One source, resolved as far as it can be before anything is fetched.
		struct Resolved {
			Source Descriptor;
			// For a Directory source: the store, opened once.
			std::optional<assets::ChunkStore> Store;
			// For an Http source: where to reach it.
			net::Endpoint Address;
			std::string Host;

			// Who fetches for this source, and the reason it is per source
			// rather than one client for the whole list: an `Http` source is
			// fetched over a socket this module owns and a `Relay` source over
			// a link somebody else owns. Both wear `net::http::Client`, so the
			// manifest walk, the dictionary, the bundle jobs and the three
			// verification checks stay one path rather than two that agree
			// until they do not.
			//
			// Null for a `Directory`, which has no transport at all.
			net::http::Client *Fetcher = nullptr;
		};

		class Client final : public AssetClient {
		  public:
			Client(DeliverySettings settings, RelayChannel *relay) : Config(std::move(settings)) {
				if (!Config.CachePath.empty()) {
					Cached = ContentCache::Open(Config.CachePath, Config.CacheCapacityBytes);
				}

				net::http::ClientSettings transfer;
				transfer.MaximumOutstanding = MAXIMUM_BUNDLES_IN_FLIGHT + 2;
				transfer.IdlePolls = Config.IdlePolls;
				if (Cached) transfer.Limits.BodyBytes = MAXIMUM_ANSWER_BYTES;
				Transfer = net::http::MakeClient(transfer);
				if (relay != nullptr) {
					Relayed = MakeRelayClient(*relay, Config.IdlePolls);
				}

				for (const Source &source : Config.Usable()) {
					Resolved resolved;
					resolved.Descriptor = source;
					if (source.Kind == SourceKind::Directory) {
						resolved.Store = assets::ChunkStore::Open(source.Location, false);
						if (!resolved.Store) {
							// Reported once, at start-up, rather than as a
							// stream of individually plausible missing assets
							// at request rate - `ContentRoot::Mount`'s rule.
							ENGINE_WARN(
								"delivery: source '{}' is not a content store at {}",
								source.Name,
								source.Location
							);
							continue;
						}
					} else if (source.Kind == SourceKind::Relay) {
						if (!Relayed) {
							// One line rather than a refusal: the rest of the list is
							// still perfectly good, and a caller that configured a
							// relay while owning no link has a configuration problem
							// rather than a broken client.
							ENGINE_WARN(
								"delivery: source '{}' is a relay and this client carries no link",
								source.Name
							);
							continue;
						}
						resolved.Fetcher = Relayed.get();
					} else {
						const std::optional<net::Endpoint> address = net::Endpoint::Parse(source.Location);
						if (!address) {
							// `Endpoint::Parse` refuses a host *name* on
							// purpose: resolving one blocks on a network
							// service, and nothing on this path may block. A
							// name has to be resolved by whoever wrote the
							// configuration.
							ENGINE_WARN(
								"delivery: source '{}' is not an address - {} (a host name needs resolving "
								"before it gets here)",
								source.Name,
								source.Location
							);
							continue;
						}
						resolved.Address = *address;
						resolved.Host = source.Location;
						resolved.Fetcher = Transfer.get();
					}
					Sources.push_back(std::move(resolved));
				}
				// Nothing was configured, so there is nothing to report as empty.
				CatalogueExhausted = Config.Sources.empty();
			}

			void UseGrant(std::span<const std::byte> token) override {
				Grant.assign(token.begin(), token.end());
			}

			bool Exhausted() const override {
				return CatalogueExhausted && !Ready();
			}

			bool Ready() const override {
				// Both halves. A manifest without the dictionary its groups
				// were compressed against is a catalogue this client can read
				// and nothing it can expand, and reporting that as ready would
				// make the first fetch fail for a reason nobody could see.
				return Known.has_value() && CodebookSettled;
			}

			const assets::Manifest *Catalogue() const override {
				return Known ? &*Known : nullptr;
			}

			const assets::SignatureBytes *CatalogueSignature() const override {
				return Known ? &KnownSignature : nullptr;
			}

			bool Knows(std::string_view name) const override {
				if (assets::IsPackagedName(name))
					return assets::FindPackaged(Config.Packaged, name, Config.Profile).has_value();
				return Known && FindFor(std::string(name)) != nullptr;
			}

			RequestId Request(std::string_view name) override {
				Pending pending;
				pending.Name = std::string(name);
				pending.ByName = true;
				return Accept(std::move(pending));
			}

			RequestId RequestRoot(const assets::ContentHash &root) override {
				Pending pending;
				pending.Root = root;
				pending.ByName = false;
				return Accept(std::move(pending));
			}

			std::vector<RequestId> RequestKind(assets::AssetKind kind) override {
				std::vector<RequestId> issued;
				if (!Known) {
					// Empty means "not yet" rather than "none". A caller that
					// wants every texture asks again once Ready - which is the
					// honest answer, since the kinds live in the manifest.
					return issued;
				}
				for (const assets::AssetEntry *asset : Known->OfKind(kind)) {
					// Somebody who wants every texture wants each one once, in
					// the form this machine uses.
					if (!assets::IsAuthored(asset->Name) || assets::IsPackagedName(asset->Name)) continue;
					issued.push_back(Request(asset->Name));
				}
				return issued;
			}

			size_t Pump() override {
				ENGINE_PROFILE_CAT("delivery::AssetClient::Pump", core::ProfileCategory::Assets);

				size_t finished = ReadPackagedFiles();
				if (!Known) {
					AcquireCatalogue();
				}
				if (Known && !CodebookSettled) {
					AcquireDictionary();
				}
				if (Known && CodebookSettled) {
					finished += Resolve();
					DriveBundles();
					finished += Deliver();
				} else if (CatalogueExhausted) {
					// Every source was tried and none produced a manifest that
					// verified. Every outstanding request fails rather than
					// waiting for ever on something that is not coming.
					for (auto &entry : Requests) {
						if (entry.second.State == RequestState::Pending && !Packaged(entry.second)) {
							entry.second.State = RequestState::Failed;
							++finished;
						}
					}
				}
				return finished;
			}

			RequestState StateOf(RequestId id) const override {
				const auto entry = Locate(Requests, id);
				return entry == Requests.end() ? RequestState::Unknown : entry->second.State;
			}

			std::optional<Asset> Take(RequestId id) override {
				const auto entry = Locate(Requests, id);
				if (entry == Requests.end() || entry->second.State != RequestState::Ready) {
					return std::nullopt;
				}
				Asset asset = std::move(entry->second.Result);
				Requests.erase(entry);
				return asset;
			}

			std::string_view NameOf(RequestId id) const override {
				// Empty for a request by content address, which is what `ByName`
				// distinguishes: `Name` is not filled for one, and answering the
				// empty string is the honest form of "it was not asked for by
				// name".
				const auto entry = Locate(Requests, id);
				return entry == Requests.end() ? std::string_view{} : std::string_view(entry->second.Name);
			}

			bool Cancel(RequestId id) override {
				const auto entry = Locate(Requests, id);
				if (entry == Requests.end()) {
					return false;
				}
				const bool live = entry->second.State == RequestState::Pending;
				OrphanSweepNeeded = OrphanSweepNeeded || live;
				Requests.erase(entry);
				return live;
			}

			size_t Outstanding() const override {
				return Requests.size();
			}

			RequestDiagnostics Diagnostics() const override {
				RequestDiagnostics diagnostics;
				for (const auto &entry : Requests) {
					switch (entry.second.State) {
					case RequestState::Pending:
						++diagnostics.Pending;
						break;
					case RequestState::Ready:
						++diagnostics.Ready;
						break;
					case RequestState::Failed:
						++diagnostics.Failed;
						break;
					case RequestState::Unknown:
						break;
					}
				}

				const auto transportPending = [this](size_t source, net::http::FetchId fetch) {
					return fetch.IsValid() && source < Sources.size() && Sources[source].Fetcher != nullptr &&
						   Sources[source].Fetcher->StateOf(fetch) == net::http::FetchState::Pending;
				};
				// A valid handle can already be completed and waiting for this pump to
				// drain it. Count only the transport's pending state as active wire work.
				diagnostics.TransportActive = transportPending(CatalogueCursor, CatalogueFetch) ? 1 : 0;
				diagnostics.TransportActive += transportPending(CatalogueSource, CodebookFetch) ? 1 : 0;
				for (const BundleJob &job : Jobs) {
					diagnostics.TransportActive += transportPending(job.SourceIndex, job.Fetch) ? 1 : 0;
				}
				return diagnostics;
			}

			const DeliveryCounters &Counters() const override {
				return Tally;
			}

			const DeliverySettings &Settings() const override {
				return Config;
			}

		  private:
			struct Pending {
				std::string Name;
				assets::ContentHash Root;
				bool ByName = true;

				// Filled once the manifest has resolved what was asked for.
				bool Located = false;

				// The bundle carrying it, from the same `Resolve` that located
				// it.
				//
				// **A memo of one lookup, not a second copy of the manifest.**
				// `Resolve` has to ask `BundleFor` anyway to queue the job, and
				// the two loops that later ask "is anyone still waiting on this
				// bundle?" asked it again per pending request per pump - which
				// is a walk of the bundle list inside a walk of the requests,
				// inside `Pump`. The catalogue is adopted once and never
				// replaced, so what was resolved against it cannot go stale.
				//
				// Set only where `BundleFor` answered, so it means something
				// only while the request is still `Pending` and `Located` -
				// which is the only state either loop that reads it looks at.
				assets::ContentHash Carrier;

				RequestState State = RequestState::Pending;
				Asset Result;
			};

			// Verified content waiting to be handed out.
			struct Arrival {
				assets::ContentHash Root;
				std::vector<std::byte> Bytes;
				std::shared_ptr<CachedAsset> Stream;
			};

			// A bundle being cut up as its payload arrives, in member order.
			//
			// Videos go straight to the cache's disk and everything else waits
			// in memory. Nothing is published until the whole bundle verified,
			// as in `Split`.
			struct Spill {
				struct Part {
					const assets::AssetEntry *Asset = nullptr;
					std::vector<std::byte> Bytes;
					std::unique_ptr<CacheWriter> Writer;
				};

				Client &Owner;
				const assets::BundleEntry &Bundle;
				std::vector<Part> Parts;
				uint64_t PartBytes = 0;
				std::unique_ptr<GroupExpander> Expander;

				Spill(Client &owner, const assets::BundleEntry &bundle) : Owner(owner), Bundle(bundle) {}

				// @return False when a member is missing from the manifest or
				//         does not verify.
				bool Take(std::span<const std::byte> bytes) {
					while (!bytes.empty()) {
						if (Parts.empty() || PartBytes == Parts.back().Asset->TotalBytes) {
							if (!Open()) return false;
							continue;
						}
						Part &part = Parts.back();
						const auto count = static_cast<size_t>(
							std::min<uint64_t>(bytes.size(), part.Asset->TotalBytes - PartBytes)
						);
						const std::span<const std::byte> piece = bytes.first(count);
						if (part.Writer) {
							if (!part.Writer->Append(piece)) return false;
						} else {
							part.Bytes.insert(part.Bytes.end(), piece.begin(), piece.end());
						}
						PartBytes += count;
						bytes = bytes.subspan(count);
						if (PartBytes == part.Asset->TotalBytes &&
							!(part.Writer ? part.Writer->Complete()
										  : assets::VerifyAsset(*part.Asset, part.Bytes)))
							return false;
					}
					return true;
				}

				bool Open() {
					if (Parts.size() == Bundle.Assets.size()) return false;
					const assets::AssetEntry *const asset =
						Owner.Known->FindByRoot(Bundle.Assets[Parts.size()]);
					if (asset == nullptr || asset->TotalBytes == 0) return false;
					Part part{.Asset = asset, .Bytes = {}, .Writer = nullptr};
					if (Owner.Streams(*asset)) part.Writer = Owner.Cached->Begin(*asset);
					Parts.push_back(std::move(part));
					PartBytes = 0;
					return true;
				}

				bool Complete() const {
					return !Parts.empty() && Parts.size() == Bundle.Assets.size() &&
						   PartBytes == Parts.back().Asset->TotalBytes;
				}
			};

			// One bundle being fetched, shared by every request waiting on it.
			struct BundleJob {
				assets::ContentHash Bundle;

				// Which source is being tried. An index into `Sources`, so a
				// failure walks to the next one.
				size_t SourceIndex = 0;

				// `FetchId::NONE` until one is in flight, like every other
				// member here - `BundleJob{.Bundle = ...}` is how one is made,
				// so a member with no default is a member left uninitialised.
				net::http::FetchId Fetch{};
				bool Active = false;
				// Deliver follows job advancement, so a completed store job may
				// survive into the next pump after its requests are ready.
				bool CompletedFromStore = false;

				// Set while a large bundle is arriving in pieces.
				std::unique_ptr<Spill> Streamed{};

				// How much of the frame `Streamed` has been fed.
				uint64_t FrameOffset = 0;
			};

			// Handles are issued in order and appended, so the list is sorted. A
			// caller polls every request it holds each frame, and a scan here
			// made that quadratic in how many names a game mentions.
			template <typename List>
			static decltype(std::declval<List &>().begin()) Locate(List &requests, RequestId id) {
				const auto entry = std::lower_bound(
					requests.begin(), requests.end(), id.Value, [](const auto &candidate, uint64_t wanted) {
						return candidate.first < wanted;
					}
				);
				return entry != requests.end() && entry->first == id.Value ? entry : requests.end();
			}

			RequestId Accept(Pending pending) {
				const RequestId id{.Value = NextRequest++};
				Requests.emplace_back(id.Value, std::move(pending));
				return id;
			}

			// --- packaged files --------------------------------------------

			static bool Packaged(const Pending &pending) {
				return pending.ByName && assets::IsPackagedName(pending.Name);
			}

			// Answers the packaged names, before and whether or not there is a
			// catalogue. Nothing else ever answers one.
			//
			// @return How many requests finished.
			size_t ReadPackagedFiles() {
				size_t finished = 0;
				size_t read = 0;
				for (auto &entry : Requests) {
					Pending &pending = entry.second;
					if (pending.State != RequestState::Pending || !Packaged(pending)) continue;
					if (read >= MAXIMUM_PACKAGED_BYTES_PER_PUMP) break;
					++finished;
					std::optional<std::vector<std::byte>> bytes =
						assets::ReadPackaged(Config.Packaged, pending.Name, Config.Profile);
					if (!bytes) {
						pending.State = RequestState::Failed;
						if (MissingPackaged.insert(pending.Name).second)
							ENGINE_WARN("delivery: this program ships no '{}'", pending.Name);
						continue;
					}
					read += bytes->size();
					pending.Result.Name = pending.Name;
					pending.Result.Kind = assets::KindOfName(pending.Name);
					// No manifest says how a packaged file is cut, so this names the
					// bytes and is not an address in a store.
					pending.Result.Root = assets::Hasher::Of(*bytes);
					pending.Result.Bytes = std::move(*bytes);
					pending.State = RequestState::Ready;
				}
				return finished;
			}

			// --- the manifest ---------------------------------------------

			void AcquireCatalogue() {
				if (CatalogueExhausted) {
					return;
				}

				// A Directory source answers immediately; an Http one needs a
				// fetch to be in flight. Both walk the same cursor, so the
				// priority order is one list rather than two policies.
				while (CatalogueCursor < Sources.size() && !CatalogueFetch.IsValid()) {
					Resolved &source = Sources[CatalogueCursor];
					if (source.Store) {
						assets::SignatureBytes signature;
						std::optional<assets::Manifest> manifest = source.Store->ReadManifest(signature);
						if (manifest && Accepts(*manifest, signature)) {
							Adopt(std::move(*manifest), signature, CatalogueCursor);
							return;
						}
						Passed(source, manifest.has_value());
						++CatalogueCursor;
						continue;
					}

					net::http::Request request;
					request.Verb = net::http::Method::Get;
					request.Target = "/manifest";
					CatalogueFetch = source.Fetcher->Submit(source.Address, request, source.Host);
					if (!CatalogueFetch.IsValid()) {
						Passed(source, false);
						++CatalogueCursor;
						continue;
					}
					break;
				}

				if (CatalogueCursor >= Sources.size() && !CatalogueFetch.IsValid()) {
					CatalogueExhausted = true;
					// Every source being empty is a fresh install with nothing
					// published yet, which is not a failure.
					if (CatalogueFault) {
						ENGINE_ERROR("delivery: no source produced a manifest that verified");
					} else {
						ENGINE_INFO("delivery: nothing published yet - every source is empty");
					}
					return;
				}
				if (!CatalogueFetch.IsValid()) {
					return;
				}

				Resolved &source = Sources[CatalogueCursor];
				source.Fetcher->Pump();
				const net::http::FetchState state = source.Fetcher->StateOf(CatalogueFetch);
				if (state == net::http::FetchState::Pending) {
					return;
				}

				if (state == net::http::FetchState::Ready) {
					const std::optional<net::http::Response> answer = source.Fetcher->Take(CatalogueFetch);
					CatalogueFetch = {};
					if (answer && answer->Code == net::http::Status::Ok) {
						assets::SignatureBytes signature;
						std::optional<assets::Manifest> manifest = ParseSigned(answer->Body, signature);
						if (manifest && Accepts(*manifest, signature)) {
							Tally.TransferredBytes += answer->Body.size();
							Adopt(std::move(*manifest), signature, CatalogueCursor);
							return;
						}
						Passed(source, manifest.has_value());
					} else {
						// A source that answers that it has none is one nothing has
						// been published to.
						Passed(source, false, answer && answer->Code == net::http::Status::NotFound);
					}
				} else {
					source.Fetcher->Cancel(CatalogueFetch);
					CatalogueFetch = {};
					Passed(source, false);
				}
				++CatalogueCursor;
			}

			// The dictionary the catalogue's own source compresses against.
			//
			// **From the same source the manifest came from**, not from the
			// first source in the list. A dictionary is half of a prepared
			// group's cache key - `cdn::PreparedCache` - so one origin's
			// dictionary against another's groups produces bytes that will not
			// decode, and the failure would look like content corruption.
			//
			// An origin with no dictionary is ordinary: its groups are then
			// compressed without one, and `Decompress` is called the matching
			// way. So "no dictionary" settles the question rather than failing
			// it.
			void AcquireDictionary() {
				Resolved &source = Sources[CatalogueSource];

				if (source.Store) {
					if (std::optional<std::vector<std::byte>> bytes = source.Store->ReadDictionary()) {
						Codebook = Dictionary::Load(*bytes);
					}
					CodebookSettled = true;
					return;
				}

				if (!CodebookFetch.IsValid()) {
					net::http::Request request;
					request.Verb = net::http::Method::Get;
					request.Target = "/dictionary";
					CodebookFetch = source.Fetcher->Submit(source.Address, request, source.Host);
					if (!CodebookFetch.IsValid()) {
						return;
					}
				}

				source.Fetcher->Pump();
				const net::http::FetchState state = source.Fetcher->StateOf(CodebookFetch);
				if (state == net::http::FetchState::Pending) {
					return;
				}

				std::optional<net::http::Response> answer;
				if (state == net::http::FetchState::Ready) {
					answer = source.Fetcher->Take(CodebookFetch);
				} else {
					source.Fetcher->Cancel(CodebookFetch);
				}
				CodebookFetch = {};
				if (answer && answer->Code == net::http::Status::Ok && !answer->Body.empty()) {
					Tally.TransferredBytes += answer->Body.size();
					Codebook = Dictionary::Load(answer->Body);
					if (!Codebook) {
						// `Dictionary::Load` refuses anything without a trained
						// dictionary's magic. Serving something else where one
						// was expected is a misconfigured origin, and carrying
						// on without it would cost ratio silently - so it is
						// said once rather than absorbed.
						ENGINE_WARN(
							"delivery: '{}' served bytes that are not a trained dictionary",
							source.Descriptor.Name
						);
					}
				}
				CodebookSettled = true;
			}

			// Splits `signature || manifest` and parses the manifest half.
			std::optional<assets::Manifest>
			ParseSigned(const std::vector<std::byte> &body, assets::SignatureBytes &signature) {
				if (body.size() <= assets::SignatureBytes::BYTES) {
					return std::nullopt;
				}
				std::memcpy(signature.Value.data(), body.data(), assets::SignatureBytes::BYTES);
				core::ByteReader reader(
					std::span<const std::byte>(
						body.data() + assets::SignatureBytes::BYTES,
						body.size() - assets::SignatureBytes::BYTES
					)
				);
				return assets::Manifest::Read(reader);
			}

			bool Accepts(const assets::Manifest &manifest, const assets::SignatureBytes &signature) const {
				// The root covers the descriptor table as well as the bundles,
				// so this one check binds the content, its names and its kinds
				// together - see `Manifest::Root`.
				return assets::VerifyManifestRoot(manifest.Root(), signature, Config.Publisher);
			}

			// Records a source that produced no usable manifest. A local store
			// with no manifest file, or a remote one that answered that it has
			// none (`absent`), is only empty; a manifest that did not parse or
			// verify, or a remote source that did not answer, is a fault.
			void Passed(const Resolved &source, bool parsed, bool absent = false) {
				++Tally.SourceFailures;
				std::error_code missing;
				const bool empty =
					!parsed &&
					(absent || (source.Store &&
								!std::filesystem::exists(
									source.Store->Directory() / assets::ChunkStore::MANIFEST_FILE, missing
								)));
				if (!empty) {
					CatalogueFault = true;
				}
				if (parsed) {
					// Parsed and did not verify. Counted apart from a source
					// that is simply down: one is an operational event and the
					// other is corruption or an attack.
					++Tally.VerificationFailures;
					ENGINE_WARN(
						"delivery: source '{}' served a manifest that did not verify", source.Descriptor.Name
					);
				} else {
					ENGINE_INFO("delivery: source '{}' had no manifest", source.Descriptor.Name);
				}
			}

			void Adopt(assets::Manifest manifest, const assets::SignatureBytes &signature, size_t index) {
				Known = std::move(manifest);
				KnownSignature = signature;
				CatalogueSource = index;
				ENGINE_INFO(
					"delivery: catalogue from '{}' - {} assets, {} bundles",
					Sources[index].Descriptor.Name,
					Known->Assets().size(),
					Known->Bundles().size()
				);
			}

			// --- requests --------------------------------------------------

			// Turns names into roots, answers from the cache, and queues the
			// bundles that are still needed.
			// The entry this machine should be given for a name.
			const assets::AssetEntry *FindFor(const std::string &name) const {
				if (Config.Profile != assets::DeliveryProfile::Base &&
					assets::SplitVariant(name).Profile == assets::DeliveryProfile::Base) {
					if (const assets::AssetEntry *variant =
							Known->Find(assets::VariantName(Config.Profile, name)))
						return variant;
				}
				return Known->Find(name);
			}

			size_t Resolve() {
				size_t finished = 0;
				uint64_t read = 0;
				HeldBytes = 0;
				for (const auto &entry : Requests) {
					HeldBytes += entry.second.Result.Bytes.size();
				}
				for (auto &entry : Requests) {
					Pending &pending = entry.second;
					if (pending.State != RequestState::Pending || pending.Located || Packaged(pending)) {
						continue;
					}

					const assets::AssetEntry *asset =
						pending.ByName ? FindFor(pending.Name) : Known->FindByRoot(pending.Root);
					// A publisher may write a packaged name into its manifest, and that
					// name is not the publisher's to give.
					if (asset == nullptr || assets::IsPackagedName(asset->Name)) {
						// Failed here rather than refused at `Request`, so a
						// request made before the manifest arrived behaves the
						// same as one made after.
						pending.State = RequestState::Failed;
						++finished;
						continue;
					}

					const bool streams = Streams(*asset);
					if (Cached && !streams) {
						const bool spent =
							read != 0 && read + asset->TotalBytes > MAXIMUM_CACHE_BYTES_PER_PUMP;
						if (spent || HeldBytes >= MAXIMUM_HELD_BYTES) {
							// Asked again on the next pump, still unlocated.
							continue;
						}
					}

					pending.Located = true;
					pending.Root = asset->Root;
					// The plain name, because that is what a scene, a mesh and a
					// material call it. A variant is only where the bytes are.
					if (!pending.ByName) pending.Name = assets::SplitVariant(asset->Name).Name;
					pending.Result.Name = pending.Name;
					pending.Result.Kind = asset->Kind;
					pending.Result.Root = asset->Root;

					if (streams) {
						if ((pending.Result.Stream = Cached->OpenAsset(*asset))) {
							pending.State = RequestState::Ready;
							++Tally.CacheHits;
							++finished;
							continue;
						}
					} else if (Cached) {
						if (std::optional<std::vector<std::byte>> bytes = Cached->Find(*asset)) {
							read += bytes->size();
							HeldBytes += bytes->size();
							pending.Result.Bytes = std::move(*bytes);
							pending.State = RequestState::Ready;
							++Tally.CacheHits;
							++finished;
							continue;
						}
					}
					++Tally.CacheMisses;

					const assets::BundleEntry *const bundle = Known->BundleFor(asset->Root);
					if (bundle == nullptr) {
						// An asset in no bundle is unfetchable. A publisher's
						// mistake, and one worth surfacing rather than retrying
						// against every source.
						ENGINE_WARN("delivery: '{}' is in no bundle and cannot be fetched", asset->Name);
						pending.State = RequestState::Failed;
						++finished;
						continue;
					}
					if (bundle->TotalBytes > GroupCodec::MAXIMUM_PAYLOAD_BYTES) {
						// Refused before a byte of it is asked for.
						ENGINE_WARN(
							"delivery: the bundle carrying '{}' is larger than any asset", asset->Name
						);
						pending.State = RequestState::Failed;
						++finished;
						continue;
					}
					pending.Carrier = bundle->Root;
					Queue(bundle->Root);
				}
				return finished;
			}

			// Whether an asset is handed over as a stream from the cache.
			bool Streams(const assets::AssetEntry &asset) const {
				return Config.StreamVideos && Cached && asset.Kind == assets::AssetKind::Video &&
					   (Cached->Capacity() == 0 || asset.TotalBytes <= Cached->Capacity());
			}

			uint64_t WeightOf(const BundleJob &job) const {
				const assets::BundleEntry *const bundle = Known->FindBundle(job.Bundle);
				return bundle == nullptr ? 0 : bundle->TotalBytes;
			}

			void Queue(const assets::ContentHash &bundle) {
				const bool known = std::any_of(Jobs.begin(), Jobs.end(), [&bundle](const BundleJob &job) {
					return job.Bundle == bundle;
				});
				if (!known) {
					Jobs.push_back(BundleJob{.Bundle = bundle});
				}
			}

			void DriveBundles() {
				if (OrphanSweepNeeded) {
					// Resolve has already joined new requests to existing jobs.
					std::erase_if(Jobs, [&](const BundleJob &job) {
						if (AnyWaiting(job.Bundle)) return false;
						if (job.Active) Sources[job.SourceIndex].Fetcher->Cancel(job.Fetch);
						return true;
					});
					OrphanSweepNeeded = false;
				}
				// **What the cap counts is bundles admitted this pump, not
				// sockets open.** A local store has no wire: `Start` reads it,
				// verifies every member and writes them to the cache before it
				// returns, and it used to report that as "nothing in flight" - so
				// `active` never moved and the cap never bit. Every queued bundle
				// was therefore read, hashed and cached in one pump, which on a
				// `dir:` source is the whole working set in the frame that
				// noticed it. That is the freeze a game shows while its meshes
				// load, and it is the reason this counts work rather than
				// sockets.
				size_t admitted = 0;
				uint64_t weight = 0;
				for (BundleJob &job : Jobs) {
					if (job.Active) {
						++admitted;
						weight += WeightOf(job);
					}
				}

				size_t read = 0;
				for (BundleJob &job : Jobs) {
					if (job.Active || admitted >= MAXIMUM_BUNDLES_IN_FLIGHT ||
						HeldBytes >= MAXIMUM_HELD_BYTES ||
						(job.CompletedFromStore && !AnyWaiting(job.Bundle))) {
						continue;
					}
					if (admitted != 0 && weight + WeightOf(job) > MAXIMUM_BYTES_IN_FLIGHT) {
						continue;
					}

					// **The store allowance is passed in rather than checked
					// here**, so a spent one stops store reads without also
					// stopping a wire fetch that costs this thread nothing. Which
					// kind a job turns out to be is not knowable until `Start`
					// has walked its sources.
					switch (Start(job, read < MAXIMUM_STORE_BUNDLES_PER_PUMP)) {
					case StartOutcome::Fetching:
						++admitted;
						weight += WeightOf(job);
						break;
					case StartOutcome::Completed:
						job.CompletedFromStore = true;
						++admitted;
						weight += WeightOf(job);
						++read;
						break;
					case StartOutcome::Idle:
						break;
					}
				}
				Transfer->Pump();
				if (Relayed) {
					Relayed->Pump();
				}

				for (auto job = Jobs.begin(); job != Jobs.end();) {
					if (Advance(*job)) {
						job = Jobs.erase(job);
					} else {
						++job;
					}
				}
			}

			// What one attempt to start a bundle job actually did.
			//
			// `Fetching` and `Completed` both count against
			// `MAXIMUM_BUNDLES_IN_FLIGHT`, because both spent this pump's
			// allowance - one on a socket and one on a synchronous read of the
			// whole bundle. Only `Idle` is free.
			enum class StartOutcome {
				// A wire fetch is in flight and will be picked up by `Advance`.
				Fetching,

				// A local store answered inside this call: the bundle is already
				// read, verified, cached and split.
				Completed,

				// Nothing happened - the transfer client is full, or every source
				// has been walked and the job abandoned.
				Idle,
			};

			// @param mayReadStore Whether this pump still has room for a
			//                     synchronous store read. A store source reached
			//                     with this false is left for the next pump
			//                     rather than skipped, because skipping it would
			//                     burn a perfectly good origin over a budget.
			// @return What the attempt did. See `StartOutcome`.
			StartOutcome Start(BundleJob &job, bool mayReadStore) {
				while (job.SourceIndex < Sources.size()) {
					Resolved &source = Sources[job.SourceIndex];

					if (source.Store) {
						if (!mayReadStore) {
							return StartOutcome::Idle;
						}

						// A local store has no wire, so there is nothing to
						// compress and no group to expand - the chunks are read
						// and the assets fall out of them. Same manifest, same
						// verification, no transport.
						const assets::BundleEntry *const bundle = Known->FindBundle(job.Bundle);
						if (bundle != nullptr && StreamsBundle(*bundle)) {
							if (SpillFromStore(*source.Store, *bundle)) {
								return StartOutcome::Completed;
							}
						} else if (bundle != nullptr) {
							if (std::optional<std::vector<std::byte>> payload =
									source.Store->ReadBundle(*Known, *bundle)) {
								Tally.TransferredBytes += payload->size();
								Tally.ExpandedBytes += payload->size();
								++Tally.Bundles;
								Split(*bundle, *payload, true);
								return StartOutcome::Completed;
							}
						}
						++Tally.SourceFailures;
						++job.SourceIndex;
						continue;
					}

					net::http::Request request;
					request.Verb = net::http::Method::Get;
					request.Target = "/bundle/" + job.Bundle.ToHex();
					if (!Grant.empty()) {
						request.Headers.push_back(
							net::http::Header{
								.Name = "x-atomic-grant",
								.Value = ToHex(Grant),
							}
						);
					}

					if (const assets::BundleEntry *const bundle = Known->FindBundle(job.Bundle);
						bundle != nullptr && StreamsBundle(*bundle)) {
						if (!job.Streamed) {
							BeginStream(job, *bundle);
						}
						if (source.Descriptor.Kind == SourceKind::Http) {
							request.Range = net::http::ByteRange{
								.First = job.FrameOffset,
								.Last = job.FrameOffset + FRAME_RANGE_BYTES - 1,
								.Suffix = false,
							};
						}
					}

					job.Fetch = source.Fetcher->Submit(source.Address, request, source.Host);
					if (job.Fetch.IsValid()) {
						job.Active = true;
						return StartOutcome::Fetching;
					}
					// The transfer client is full. Left for the next pump
					// rather than skipping the source, which would burn a
					// perfectly good origin because this end was busy.
					return StartOutcome::Idle;
				}
				Abandon(job.Bundle);
				return StartOutcome::Idle;
			}

			// @return Whether the job is finished and should be dropped.
			bool Advance(BundleJob &job) {
				if (!job.Active) {
					// Either it completed synchronously from a store, or every
					// source has been walked.
					return job.SourceIndex >= Sources.size() || !AnyWaiting(job.Bundle);
				}

				Resolved &source = Sources[job.SourceIndex];
				const net::http::FetchState state = source.Fetcher->StateOf(job.Fetch);
				if (state == net::http::FetchState::Pending) {
					return false;
				}

				std::optional<net::http::Response> answer;
				if (state == net::http::FetchState::Ready) {
					answer = source.Fetcher->Take(job.Fetch);
				} else {
					source.Fetcher->Cancel(job.Fetch);
				}
				job.Active = false;
				job.Fetch = {};

				const bool partial =
					answer && job.Streamed && answer->Code == net::http::Status::PartialContent;
				if (!answer || (answer->Code != net::http::Status::Ok && !partial)) {
					++Tally.SourceFailures;
					return NextSource(job);
				}

				const assets::BundleEntry *const bundle = Known->FindBundle(job.Bundle);
				if (bundle == nullptr) {
					Abandon(job.Bundle);
					return true;
				}
				if (job.Streamed) {
					return AdvanceStream(job, *bundle, *answer);
				}

				Tally.TransferredBytes += answer->Body.size();

				// **Sized from the manifest, never from the frame.** A frame
				// header can claim any decompressed size, so believing it is a
				// decompression bomb: kilobytes on the wire, gigabytes in the
				// allocator. The manifest records what this bundle weighs and
				// the manifest is signed.
				std::optional<std::vector<std::byte>> payload =
					Codebook ? GroupCodec::Decompress(answer->Body, *Codebook, bundle->TotalBytes)
							 : GroupCodec::Decompress(answer->Body, bundle->TotalBytes);

				if (!payload) {
					++Tally.SourceFailures;
					++Tally.VerificationFailures;
					return NextSource(job);
				}

				Tally.ExpandedBytes += payload->size();
				++Tally.Bundles;
				if (!Split(*bundle, *payload, false)) {
					++Tally.SourceFailures;
					return NextSource(job);
				}
				return true;
			}

			// Whether a bundle is expanded into the cache as it arrives.
			bool StreamsBundle(const assets::BundleEntry &bundle) const {
				return Cached && bundle.TotalBytes > STREAMED_BUNDLE_BYTES;
			}

			void BeginStream(BundleJob &job, const assets::BundleEntry &bundle) {
				job.FrameOffset = 0;
				job.Streamed = std::make_unique<Spill>(*this, bundle);
				job.Streamed->Expander = std::make_unique<GroupExpander>(
					Codebook ? &*Codebook : nullptr,
					bundle.TotalBytes,
					[into = job.Streamed.get()](std::span<const std::byte> bytes) {
						return into->Take(bytes);
					}
				);
			}

			// Feeds one answer to a bundle arriving in pieces.
			//
			// @return Whether the job is finished and should be dropped.
			bool AdvanceStream(
				BundleJob &job, const assets::BundleEntry &bundle, const net::http::Response &answer
			) {
				const auto refuse = [&] {
					++Tally.SourceFailures;
					++Tally.VerificationFailures;
					return NextSource(job);
				};

				uint64_t total = answer.Body.size();
				if (answer.Code == net::http::Status::PartialContent) {
					const std::optional<std::string_view> header = answer.Find("content-range");
					const std::optional<uint64_t> stated =
						header ? FrameBytesOf(*header, job.FrameOffset, answer.Body.size()) : std::nullopt;
					// A frame barely grows on content that does not compress, so
					// one much longer than its payload is an origin feeding this
					// client for as long as it will listen.
					if (!stated || *stated > bundle.TotalBytes + bundle.TotalBytes / 64 + 64 * 1024) {
						return refuse();
					}
					total = *stated;
				} else if (job.FrameOffset != 0) {
					// The whole frame, from an origin that ignored the range part
					// way through. Started over rather than spliced.
					BeginStream(job, bundle);
				}

				Tally.TransferredBytes += answer.Body.size();
				if (!job.Streamed->Expander->Append(answer.Body)) {
					return refuse();
				}
				job.FrameOffset += answer.Body.size();
				if (job.FrameOffset < total) {
					// The next range goes out on the next pump.
					return false;
				}
				if (!job.Streamed->Expander->Finished() || !PublishSpill(*job.Streamed)) {
					return refuse();
				}
				return true;
			}

			// Reads `bytes FIRST-LAST/TOTAL`.
			//
			// @return The total, or nothing when the range is not the `count`
			//         bytes at `offset` that were asked for.
			static std::optional<uint64_t>
			FrameBytesOf(std::string_view header, uint64_t offset, size_t count) {
				const std::string expected =
					"bytes " + std::to_string(offset) + "-" + std::to_string(offset + count - 1) + "/";
				if (count == 0 || !header.starts_with(expected)) {
					return std::nullopt;
				}
				header.remove_prefix(expected.size());
				uint64_t total = 0;
				const auto [end, failure] =
					std::from_chars(header.data(), header.data() + header.size(), total);
				if (failure != std::errc{} || end != header.data() + header.size() ||
					total < offset + count) {
					return std::nullopt;
				}
				return total;
			}

			// Copies a large bundle out of a local store one chunk at a time.
			bool SpillFromStore(const assets::ChunkStore &store, const assets::BundleEntry &bundle) {
				Spill spill(*this, bundle);
				for (const assets::ContentHash &member : bundle.Assets) {
					const assets::AssetEntry *const asset = Known->FindByRoot(member);
					if (asset == nullptr) {
						return false;
					}
					for (const assets::ChunkEntry &chunk : asset->Chunks) {
						const std::optional<std::vector<std::byte>> bytes = store.Read(chunk.Hash);
						if (!bytes || !spill.Take(*bytes)) {
							return false;
						}
					}
				}
				Tally.TransferredBytes += bundle.TotalBytes;
				return PublishSpill(spill);
			}

			bool PublishSpill(Spill &spill) {
				if (!spill.Complete()) {
					return false;
				}
				for (Spill::Part &part : spill.Parts) {
					Arrival arrival{
						.Root = part.Asset->Root, .Bytes = std::move(part.Bytes), .Stream = nullptr
					};
					if (part.Writer) {
						if (!Cached->Commit(std::move(part.Writer)) ||
							!(arrival.Stream = Cached->OpenAsset(*part.Asset))) {
							return false;
						}
					} else {
						(void)Cached->Store(*part.Asset, arrival.Bytes);
					}
					if (AnyoneWants(part.Asset->Root)) {
						Delivered.push_back(std::move(arrival));
					}
				}
				Tally.ExpandedBytes += spill.Bundle.TotalBytes;
				++Tally.Bundles;
				return true;
			}

			bool AnyoneWants(const assets::ContentHash &root) const {
				return std::any_of(Requests.begin(), Requests.end(), [&root](const auto &entry) {
					return entry.second.State == RequestState::Pending && entry.second.Located &&
						   entry.second.Root == root;
				});
			}

			bool NextSource(BundleJob &job) {
				job.Streamed.reset();
				job.FrameOffset = 0;
				if (++job.SourceIndex < Sources.size()) return false;
				Abandon(job.Bundle);
				return true;
			}

			bool AnyWaiting(const assets::ContentHash &bundle) const {
				for (const auto &entry : Requests) {
					const Pending &pending = entry.second;
					if (pending.State != RequestState::Pending || !pending.Located) {
						continue;
					}
					if (pending.Carrier == bundle) {
						return true;
					}
				}
				return false;
			}

			// Cuts a group up and verifies every asset in it.
			//
			// The other members land in the cache as a consequence of one being
			// asked for, which is the whole of "the game progressively builds"
			// seen from this end.
			//
			// @param verified Whether the payload has already been checked
			//                 against the signed manifest member by member.
			//                 `ChunkStore::ReadAsset` does exactly that on the
			//                 way out of a local store, over the same slices in
			//                 the same order, so hashing them a second time here
			//                 is the same answer for the same bytes - about a
			//                 fifth of a local bundle's cost, measured. It is
			//                 false for anything off a wire, where this is the
			//                 only check there is.
			bool
			Split(const assets::BundleEntry &bundle, const std::vector<std::byte> &payload, bool verified) {
				ENGINE_PROFILE_CAT("delivery.split", core::ProfileCategory::Assets);
				const auto publish =
					[this](const assets::AssetEntry &asset, std::span<const std::byte> bytes) {
						bool stored = false;
						if (Cached) {
							ENGINE_PROFILE_CAT("delivery.cache", core::ProfileCategory::Assets);
							stored = Cached->Store(asset, bytes);
						}
						if (!AnyoneWants(asset.Root)) {
							return;
						}
						Arrival arrival{.Root = asset.Root, .Bytes = {}, .Stream = nullptr};
						if (stored && Streams(asset)) {
							arrival.Stream = Cached->OpenAsset(asset);
						}
						if (!arrival.Stream) {
							arrival.Bytes.assign(bytes.begin(), bytes.end());
						}
						Delivered.push_back(std::move(arrival));
					};
				if (!verified) {
					std::vector<std::pair<const assets::AssetEntry *, std::span<const std::byte>>> staged;
					staged.reserve(bundle.Assets.size());
					{
						ENGINE_PROFILE_CAT("delivery.verify", core::ProfileCategory::Assets);
						for (const assets::ContentHash &member : bundle.Assets) {
							const assets::AssetEntry *const asset = Known->FindByRoot(member);
							const std::optional<assets::BundleSlice> slice = Known->SliceOf(bundle, member);
							if (asset == nullptr || !slice || slice->Offset > payload.size() ||
								slice->Bytes > payload.size() - slice->Offset) {
								++Tally.VerificationFailures;
								ENGINE_WARN("delivery: bundle member has an invalid manifest slice");
								return false;
							}
							const std::span<const std::byte> bytes(
								payload.data() + slice->Offset, slice->Bytes
							);
							if (!assets::VerifyAsset(*asset, bytes)) {
								++Tally.VerificationFailures;
								ENGINE_WARN(
									"delivery: '{}' did not verify against the signed manifest", asset->Name
								);
								return false;
							}
							staged.emplace_back(asset, bytes);
						}
					}
					for (const auto &[asset, bytes] : staged)
						publish(*asset, bytes);
					return true;
				}

				for (const assets::ContentHash &member : bundle.Assets) {
					const assets::AssetEntry *const asset = Known->FindByRoot(member);
					if (asset == nullptr) {
						continue;
					}
					const std::optional<assets::BundleSlice> slice = Known->SliceOf(bundle, member);
					if (!slice || slice->Offset + slice->Bytes > payload.size()) {
						continue;
					}

					const std::span<const std::byte> bytes(
						payload.data() + slice->Offset, static_cast<size_t>(slice->Bytes)
					);
					publish(*asset, bytes);
				}
				return true;
			}

			void Abandon(const assets::ContentHash &bundle) {
				for (auto &entry : Requests) {
					Pending &pending = entry.second;
					if (pending.State != RequestState::Pending || !pending.Located) {
						continue;
					}
					if (pending.Carrier == bundle) {
						pending.State = RequestState::Failed;
					}
				}
			}

			// Hands verified bytes to the requests waiting for them.
			//
			// **This is the only place a request becomes `Ready`**, and it runs
			// inside `Pump`. That is the whole contract: a completion becomes
			// visible when the caller pumps and at no other moment, so a world
			// applying results at the barrier cannot see one mid-tick.
			size_t Deliver() {
				if (Delivered.empty()) {
					return 0;
				}
				size_t finished = 0;
				for (auto &entry : Requests) {
					Pending &pending = entry.second;
					if (pending.State != RequestState::Pending || !pending.Located) {
						continue;
					}
					for (const Arrival &arrival : Delivered) {
						if (arrival.Root != pending.Root) {
							continue;
						}
						pending.Result.Bytes = arrival.Bytes;
						pending.Result.Stream = arrival.Stream;
						pending.State = RequestState::Ready;
						++finished;
						break;
					}
				}
				Delivered.clear();
				return finished;
			}

			DeliverySettings Config;
			std::vector<Resolved> Sources;
			std::optional<ContentCache> Cached;
			std::unique_ptr<net::http::Client> Transfer;

			// The fetcher for `SourceKind::Relay` sources, when this caller owns a
			// link to relay over. Null otherwise, which is what makes a relay source
			// skipped rather than broken.
			std::unique_ptr<net::http::Client> Relayed;
			std::vector<std::byte> Grant;

			std::optional<assets::Manifest> Known;
			assets::SignatureBytes KnownSignature;
			std::optional<Dictionary> Codebook;
			size_t CatalogueCursor = 0;
			size_t CatalogueSource = 0;
			net::http::FetchId CatalogueFetch;
			bool CatalogueExhausted = false;
			// Whether any source failed for a reason other than being an empty
			// local store. Decides how loudly an exhausted catalogue is reported.
			bool CatalogueFault = false;

			net::http::FetchId CodebookFetch;

			// Whether the dictionary question has been answered, which is not
			// the same as there being one.
			bool CodebookSettled = false;

			std::vector<std::pair<uint64_t, Pending>> Requests;
			std::vector<BundleJob> Jobs;
			bool OrphanSweepNeeded = false;

			// Verified bytes waiting to be handed out, cleared every pump.
			std::vector<Arrival> Delivered;

			// Finished bytes nobody has taken, as `Resolve` last counted them.
			uint64_t HeldBytes = 0;

			// Packaged names already reported as absent.
			std::unordered_set<std::string> MissingPackaged;

			uint64_t NextRequest = 1;
			DeliveryCounters Tally;
		};
	}

	std::unique_ptr<AssetClient> MakeAssetClient(const DeliverySettings &settings, RelayChannel *relay) {
		const bool packagedOnly = settings.Sources.empty() && !settings.Packaged.empty();
		if (!packagedOnly && !settings.IsValid()) {
			// Refused rather than half-applied. A client with no publisher key
			// verifies nothing and one with no source fetches nothing, and
			// neither should look like a working client.
			ENGINE_ERROR("delivery: settings name no usable source, or no publisher key to trust");
			return nullptr;
		}
		return std::make_unique<Client>(settings, relay);
	}
}

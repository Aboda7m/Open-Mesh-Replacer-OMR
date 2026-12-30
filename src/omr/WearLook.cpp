#include "omr/WearLook.h"
#include "omr/Compat.h"
#include "omr/Settings.h"
#include "omr/WearDrive.h"
#include "omr/WearMesh.h"
#include "omr/WearRules.h"
#include "omr/wear/Cache.h"
#include "omr/wear/Drive.h"
#include "omr/wear/Filter.h"
#include "omr/wear/Open.h"
#include "omr/Underlayer.h"

#include <REX/W32/D3D.h>
#include <REX/W32/D3D11.h>
#include <REX/W32/KERNEL32.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace OMR::WearLook
{
	namespace
	{
		namespace W32 = REX::W32;
		using Feature = RE::BSShaderMaterial::Feature;

		constexpr std::uint32_t kSmallest    = 256;   // pixels a side of a painted texture
		constexpr int           kPaintsATick = 1;     // so that an outfit does not fall into one frame
		constexpr int           kColoursATick = 3;    // only the tears' colour changes: painted over in place, while it is being chosen
		constexpr int           kRest        = 30;    // ticks a texture nobody uses any more is kept, for frames still on their way

		using Wear::Values;  // what the filter is told (omr/wear/Filter.h, where the filter itself is)

		// a counted D3D object
		template <class T>
		struct Com
		{
			T* p = nullptr;
			Com() = default;
			Com(const Com&) = delete;
			Com& operator=(const Com&) = delete;
			~Com() { Drop(); }
			void Drop()
			{
				if (p) {
					p->Release();
					p = nullptr;
				}
			}
			explicit operator bool() const { return p != nullptr; }
			T*  operator->() const { return p; }
			T** Out()
			{
				Drop();
				return &p;
			}
		};

		// (What is kept between ticks is never destroyed, not when the game ends either: the engine and the graphics card may be gone by then.)
		struct Tools
		{
			bool                          tried = false, ready = false;
			Com<W32::ID3D11VertexShader>  vertex;
			Com<W32::ID3D11PixelShader>   pixel, simple;
			Com<W32::ID3D11SamplerState>  sampler;
		};
		Tools& s_tools = *new Tools;

		constexpr auto kCache = "Data/SKSE/Plugins/OpenMeshReplacer/Cache/Wear";

		// The filter's three programs as the graphics card wants them.
		struct Code
		{
			enum : int { kNone, kWorking, kReady, kFailed };
			std::atomic<int>          state{ kNone };
			std::vector<std::uint8_t> vertex, pixel, simple;
		};
		auto& s_code = *new Code;

		// on a thread of its own
		bool MakeCode()
		{
			const auto start = std::chrono::steady_clock::now();
			const auto spent = [&] { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(); };
			const auto key   = Wear::Cache::Fnv(Wear::kFilter.data(), Wear::kFilter.size());
			const auto file  = std::filesystem::path(kCache) / "filter.omrs";
			std::array parts{ &s_code.vertex, &s_code.pixel, &s_code.simple };
			if (std::vector<std::uint8_t> bytes; Wear::Cache::Read(file, key, bytes)) {
				std::size_t at = 0;
				bool        ok = true;
				for (auto* part : parts) {
					std::uint32_t size = 0;
					ok                 = ok && bytes.size() - at >= 4;
					if (ok) {
						std::memcpy(&size, bytes.data() + at, 4), at += 4;
						ok = size > 4 && bytes.size() - at >= size && std::memcmp(bytes.data() + at, "DXBC", 4) == 0;
					}
					if (ok) {
						part->assign(bytes.data() + at, bytes.data() + at + size), at += size;
					}
				}
				if (ok) {
					logger::info("[Wear] the filter was read from the cache in {:.1f} ms", spent());
					return true;
				}
			}
			using Compile_t = std::int32_t(__stdcall*)(const void*, std::size_t, const char*, const void*, void*, const char*, const char*, std::uint32_t, std::uint32_t, W32::ID3DBlob**, W32::ID3DBlob**);
			const auto module  = W32::LoadLibraryA("d3dcompiler_47.dll");  // part of Windows
			const auto compile = module ? reinterpret_cast<Compile_t>(W32::GetProcAddress(module, "D3DCompile")) : nullptr;
			if (!compile) {
				logger::error("[Wear] d3dcompiler_47.dll is missing: no wear is shown.");
				return false;
			}
			const auto build = [&](const char* a_entry, const char* a_target, std::vector<std::uint8_t>& a_out) {
				Com<W32::ID3DBlob> errors, code;
				const auto         result = compile(Wear::kFilter.data(), Wear::kFilter.size(), "OMR_Wear", nullptr, nullptr, a_entry, a_target, 1u << 15, 0, code.Out(), errors.Out());
				if (result < 0 || !code) {
					logger::error("[Wear] the filter ({}) does not compile ({:08X}): {}", a_entry, static_cast<std::uint32_t>(result),
						errors ? std::string(static_cast<const char*>(errors->GetBufferPointer()), errors->GetBufferSize()) : std::string("no message"));
					return false;
				}
				const auto* bytes = static_cast<const std::uint8_t*>(code->GetBufferPointer());
				a_out.assign(bytes, bytes + code->GetBufferSize());
				return true;
			};
			if (!build("VSMain", "vs_5_0", s_code.vertex) || !build("PSMain", "ps_5_0", s_code.pixel) || !build("PSSimple", "ps_5_0", s_code.simple)) {
				return false;
			}
			Wear::Cache::Writer all;
			for (const auto* part : parts) {
				all.Put(static_cast<std::uint32_t>(part->size()));
				all.out.insert(all.out.end(), part->begin(), part->end());
			}
			const bool kept = Wear::Cache::Write(file, key, all.out);
			logger::info("[Wear] the filter was compiled in {:.0f} ms in the background{}", spent(), kept ? " and kept for the next time" : "; it could not be kept in the cache");
			return true;
		}

		bool Compile(W32::ID3D11Device* a_device)  // from the programs, which are there: a moment
		{
			if (s_tools.tried) {
				return s_tools.ready;
			}
			s_tools.tried = true;
			W32::D3D11_SAMPLER_DESC sampler{};
			sampler.filter         = W32::D3D11_FILTER_MIN_MAG_MIP_LINEAR;
			sampler.addressU       = W32::D3D11_TEXTURE_ADDRESS_WRAP;
			sampler.addressV       = W32::D3D11_TEXTURE_ADDRESS_WRAP;
			sampler.addressW       = W32::D3D11_TEXTURE_ADDRESS_WRAP;
			sampler.maxAnisotropy  = 1;
			sampler.comparisonFunc = W32::D3D11_COMPARISON_NEVER;
			sampler.maxLOD         = 32.0f;
			if (a_device->CreateVertexShader(s_code.vertex.data(), s_code.vertex.size(), nullptr, s_tools.vertex.Out()) < 0 ||
				a_device->CreatePixelShader(s_code.pixel.data(), s_code.pixel.size(), nullptr, s_tools.pixel.Out()) < 0 ||
				a_device->CreatePixelShader(s_code.simple.data(), s_code.simple.size(), nullptr, s_tools.simple.Out()) < 0 ||
				a_device->CreateSamplerState(&sampler, s_tools.sampler.Out()) < 0) {
				logger::error("[Wear] the graphics card refused the filter: no wear is shown.");
				return false;
			}
			s_tools.ready = true;
			logger::info("[Wear] the filter is ready. Community Shaders: {}, ENB: {}", W32::GetModuleHandleA("CommunityShaders.dll") ? "yes" : "no",
				[] {
					const auto d3d = W32::GetModuleHandleA("d3d11.dll");
					return d3d && W32::GetProcAddress(d3d, "ENBGetSDKVersion") ? "yes" : "no";
				}());
			return true;
		}

		// ── textures ────────────────────────────────────────────────────────────────────────────────────────────────────
		// A NiSourceTexture made here. The engine keeps a list of all it makes itself; ours are not in it, so none of ours may ever be destroyed by the engine:
		// OMR keeps one reference to each for good, and takes it again for another picture when nobody else holds it.
		struct Canvas
		{
			RE::NiPointer<RE::NiSourceTexture>  texture;
			Com<W32::ID3D11Texture2D>           pixels;
			Com<W32::ID3D11ShaderResourceView>  view;
			Com<W32::ID3D11RenderTargetView>    target;
			struct Block  // RE::BSGraphics::Texture as the engine has it (the 1.6 library names its first three fields only)
			{
				void*         texture = nullptr;
				std::uint64_t unk08   = 0;
				void*         view    = nullptr;
				std::uint16_t height = 0, width = 0;
				std::uint8_t  mips = 0, format = 0;
				std::uint16_t unk1E    = 0;
				std::uint32_t refCount = 1, pad24 = 0;
			} block;
			static_assert(sizeof(Block) == 0x28);
		};

		struct Cover  // where a tear in this texture may be an opening (omr/wear/Open.h), on the graphics card once it is needed
		{
			std::vector<std::uint8_t>          may;
			bool                               any = false;
			Com<W32::ID3D11Texture2D>          pixels;
			Com<W32::ID3D11ShaderResourceView> view;
		};

		struct Picture  // what one pair of textures became
		{
			RE::NiPointer<RE::NiSourceTexture> colour, normal, mask;  // its own ones (normal, mask: may be null)
			Values                             values;
			std::shared_ptr<Cover>             cover;  // null: no openings
			int                                largest = 0;  // iWearTextureSize it was painted with
			std::unique_ptr<Canvas>            wornColour, wornNormal;  // the second: null without a normal map
			int                                rest = 0;
		};
		auto& s_pictures = *new std::vector<std::shared_ptr<Picture>>;
		auto& s_blank    = *new std::vector<std::unique_ptr<Canvas>>;  // canvases without a picture

		struct Entry
		{
			RE::NiPointer<RE::BSGeometry>      geometry;
			std::shared_ptr<Picture>           picture;
			RE::NiPointer<RE::NiSourceTexture> colour, normal, mask;  // its own ones
			Values                             said;                   // what the names say of it
			int                                rules = -1;              // the author's rules it was told by (WearRules::Version)
			bool                               hard  = false;           // does not tear
			float                              reflection = 1.0f;
			RE::NiPointer<RE::NiAlphaProperty> alpha, ownAlpha;  // ours in the shape's slot (null: untouched), and what was there (may be null)
			bool                               failed = false;
			int                                waited = 0;  // ticks for its mask to load
			int                                told   = -1;  // the stage the log has last said
			WearMesh::Ptr                      mesh;         // its torn mesh, when its texture repeats
			std::shared_ptr<const Wear::Spots> spots;        // where that may be torn,
			Wear::Order                        order;        // in this order,
			int                                orderOf = -1, above = -1;  // of this pattern, down to here
			bool                               meshFailed = false;
		};
		auto& s_entries = *new std::unordered_map<RE::BSGeometry*, Entry>;

		W32::ID3D11ShaderResourceView* ViewOf(RE::NiSourceTexture* a_texture)
		{
			return a_texture && a_texture->rendererTexture ? reinterpret_cast<W32::ID3D11ShaderResourceView*>(a_texture->rendererTexture->resourceView) : nullptr;
		}

		std::unique_ptr<Canvas> NewCanvas(W32::ID3D11Device* a_device, std::uint32_t a_width, std::uint32_t a_height)
		{
			std::unique_ptr<Canvas> canvas;
			if (!s_blank.empty()) {
				canvas = std::move(s_blank.back());
				s_blank.pop_back();
			} else {
				auto* raw = static_cast<std::uint8_t*>(RE::malloc(sizeof(RE::NiSourceTexture)));
				if (!raw) {
					return nullptr;
				}
				std::memset(raw, 0, sizeof(RE::NiSourceTexture));
				*reinterpret_cast<std::uintptr_t*>(raw) = RE::VTABLE_NiSourceTexture[0].address();
				canvas          = std::make_unique<Canvas>();
				canvas->texture = RE::NiPointer<RE::NiSourceTexture>(reinterpret_cast<RE::NiSourceTexture*>(raw));
			}
			W32::D3D11_TEXTURE2D_DESC desc{};
			desc.width            = a_width;
			desc.height           = a_height;
			desc.mipLevels        = 0;  // all of them
			desc.arraySize        = 1;
			desc.format           = W32::DXGI_FORMAT_R8G8B8A8_UNORM;
			desc.sampleDesc.count = 1;
			desc.usage            = W32::D3D11_USAGE_DEFAULT;
			desc.bindFlags        = static_cast<std::uint32_t>(W32::D3D11_BIND_SHADER_RESOURCE) | static_cast<std::uint32_t>(W32::D3D11_BIND_RENDER_TARGET);
			desc.miscFlags        = static_cast<std::uint32_t>(W32::D3D11_RESOURCE_MISC_GENERATE_MIPS);
			if (a_device->CreateTexture2D(&desc, nullptr, canvas->pixels.Out()) < 0 || a_device->CreateShaderResourceView(canvas->pixels.p, nullptr, canvas->view.Out()) < 0 ||
				a_device->CreateRenderTargetView(canvas->pixels.p, nullptr, canvas->target.Out()) < 0) {
				canvas->pixels.Drop(), canvas->view.Drop(), canvas->target.Drop();
				s_blank.push_back(std::move(canvas));
				return nullptr;
			}
			std::uint8_t mips = 1;
			for (auto side = (std::max)(a_width, a_height); side > 1; side /= 2) {
				++mips;
			}
			canvas->block         = {};
			canvas->block.texture = canvas->pixels.p;
			canvas->block.view    = canvas->view.p;
			canvas->block.width   = static_cast<std::uint16_t>(a_width);
			canvas->block.height  = static_cast<std::uint16_t>(a_height);
			canvas->block.mips    = mips;
			canvas->block.format  = static_cast<std::uint8_t>(W32::DXGI_FORMAT_R8G8B8A8_UNORM);
			canvas->texture->rendererTexture = reinterpret_cast<RE::BSGraphics::Texture*>(&canvas->block);
			return canvas;
		}

		void Blank(std::unique_ptr<Canvas>& a_canvas)
		{
			if (a_canvas) {
				a_canvas->texture->rendererTexture = nullptr;
				a_canvas->block                    = {};
				a_canvas->target.Drop(), a_canvas->view.Drop(), a_canvas->pixels.Drop();
				s_blank.push_back(std::move(a_canvas));
			}
		}

		// What the filter changes of the graphics card's state, taken before and put back after: the engine remembers what it has set and would not set it again.
		class Saved
		{
		public:
			explicit Saved(W32::ID3D11DeviceContext* a_context) : _c(a_context)
			{
				_c->IAGetInputLayout(&_layout), _c->IAGetPrimitiveTopology(&_topology);
				_c->VSGetShader(&_vs, nullptr, nullptr), _c->HSGetShader(&_hs, nullptr, nullptr), _c->DSGetShader(&_ds, nullptr, nullptr);
				_c->GSGetShader(&_gs, nullptr, nullptr), _c->PSGetShader(&_ps, nullptr, nullptr);
				_c->PSGetShaderResources(0, 4, _views), _c->PSGetSamplers(0, 1, &_sampler), _c->PSGetConstantBuffers(0, 1, &_buffer);
				_c->OMGetRenderTargets(8, _targets, &_depth), _c->OMGetBlendState(&_blend, _factor, &_mask), _c->OMGetDepthStencilState(&_stencil, &_reference);
				_c->RSGetState(&_raster);
				_ports = 16;
				_c->RSGetViewports(&_ports, _port);
			}
			Saved(const Saved&) = delete;
			Saved& operator=(const Saved&) = delete;
			~Saved()
			{
				_c->OMSetRenderTargets(8, _targets, _depth);  // first: a texture cannot be drawn to and read at once
				_c->OMSetBlendState(_blend, _factor, _mask), _c->OMSetDepthStencilState(_stencil, _reference);
				_c->IASetInputLayout(_layout), _c->IASetPrimitiveTopology(_topology);
				_c->VSSetShader(_vs, nullptr, 0), _c->HSSetShader(_hs, nullptr, 0), _c->DSSetShader(_ds, nullptr, 0);
				_c->GSSetShader(_gs, nullptr, 0), _c->PSSetShader(_ps, nullptr, 0);
				_c->PSSetShaderResources(0, 4, _views), _c->PSSetSamplers(0, 1, &_sampler), _c->PSSetConstantBuffers(0, 1, &_buffer);
				_c->RSSetState(_raster), _c->RSSetViewports(_ports, _port);
				const auto drop = [](auto* a_object) {
					if (a_object) {
						a_object->Release();
					}
				};
				drop(_layout), drop(_vs), drop(_hs), drop(_ds), drop(_gs), drop(_ps), drop(_views[0]), drop(_views[1]), drop(_views[2]), drop(_views[3]), drop(_sampler), drop(_buffer);
				for (auto* target : _targets) {
					drop(target);
				}
				drop(_depth), drop(_blend), drop(_stencil), drop(_raster);
			}

		private:
			W32::ID3D11DeviceContext*      _c;
			W32::ID3D11InputLayout*        _layout = nullptr;
			W32::D3D11_PRIMITIVE_TOPOLOGY  _topology{};
			W32::ID3D11VertexShader*       _vs = nullptr;
			W32::ID3D11HullShader*         _hs = nullptr;
			W32::ID3D11DomainShader*       _ds = nullptr;
			W32::ID3D11GeometryShader*     _gs = nullptr;
			W32::ID3D11PixelShader*        _ps = nullptr;
			W32::ID3D11ShaderResourceView* _views[4]{};
			W32::ID3D11SamplerState*       _sampler = nullptr;
			W32::ID3D11Buffer*             _buffer  = nullptr;
			W32::ID3D11RenderTargetView*   _targets[8]{};
			W32::ID3D11DepthStencilView*   _depth = nullptr;
			W32::ID3D11BlendState*         _blend = nullptr;
			float                          _factor[4]{};
			std::uint32_t                  _mask    = 0;
			W32::ID3D11DepthStencilState*  _stencil = nullptr;
			std::uint32_t                  _reference = 0;
			W32::ID3D11RasterizerState*    _raster    = nullptr;
			std::uint32_t                  _ports     = 0;
			W32::D3D11_VIEWPORT            _port[16]{};
		};

		struct RenderLock  // the engine's own, which RaceMenu takes for its textures as well
		{
			RE::BSGraphics::Renderer* renderer = RE::BSGraphics::Renderer::GetSingleton();
			RenderLock()
			{
				if (renderer) {
					renderer->Lock();
				}
			}
			RenderLock(const RenderLock&) = delete;
			RenderLock& operator=(const RenderLock&) = delete;
			~RenderLock()
			{
				if (renderer) {
					renderer->Unlock();
				}
			}
		};

		// How long the graphics card took, for the log. Asked for later, never waited for.
		struct Running
		{
			Com<W32::ID3D11DeviceContext> context;
			Com<W32::ID3D11Query>         frame, start, stop;
			int                           asked = 0;
		};
		auto& s_running = *new std::vector<std::unique_ptr<Running>>;
		class Clock
		{
		public:
			Clock(W32::ID3D11Device* a_device, W32::ID3D11DeviceContext* a_context)
			{
				auto                          run = std::make_unique<Running>();
				const W32::D3D11_QUERY_DESC frame{ W32::D3D11_QUERY_TIMESTAMP_DISJOINT, 0 }, stamp{ W32::D3D11_QUERY_TIMESTAMP, 0 };
				if (a_device && s_running.size() < 32 && a_device->CreateQuery(&frame, run->frame.Out()) >= 0 && a_device->CreateQuery(&stamp, run->start.Out()) >= 0 && a_device->CreateQuery(&stamp, run->stop.Out()) >= 0) {
					a_context->Begin(run->frame.p), a_context->End(run->start.p);
					_run = std::move(run);
				}
			}
			void Stop(W32::ID3D11DeviceContext* a_context)
			{
				if (_run) {
					a_context->End(_run->stop.p), a_context->End(_run->frame.p);
					a_context->AddRef();
					_run->context.p = a_context;
					s_running.push_back(std::move(_run));
				}
			}

		private:
			std::unique_ptr<Running> _run;
		};
		void ReadClocks()
		{
			std::erase_if(s_running, [](const std::unique_ptr<Running>& a_run) {
				if (++a_run->asked < 5) {
					return false;  // some frames later
				}
				constexpr auto                                kNoWait = static_cast<std::uint32_t>(W32::D3D11_ASYNC_GETDATA_DONOTFLUSH);
				W32::D3D11_QUERY_DATA_TIMESTAMP_DISJOINT frame{};
				std::uint64_t                                 start = 0, stop = 0;
				const RenderLock                              lock;
				if (a_run->context->GetData(a_run->frame.p, &frame, sizeof(frame), kNoWait) != 0 || a_run->context->GetData(a_run->start.p, &start, sizeof(start), kNoWait) != 0 ||
					a_run->context->GetData(a_run->stop.p, &stop, sizeof(stop), kNoWait) != 0) {
					return a_run->asked > 600;
				}
				if (!frame.disjoint && frame.frequency > 0) {
					logger::info("[Wear] the graphics card took {:.2f} ms for one", static_cast<double>(stop - start) * 1000.0 / static_cast<double>(frame.frequency));
				}
				return true;
			});
		}

		bool SameButColour(Values a_one, Values a_other)  // the colour the player can choose: of tears, or in the simple look what it moves towards
		{
			if (a_one.tiles == 0.0f && a_other.tiles == 0.0f) {
				std::ranges::copy(a_one.toward, a_other.toward);
			}
			a_one.ownThread = a_other.ownThread = 0.0f;
			std::ranges::fill(a_one.thread, 0.0f), std::ranges::fill(a_other.thread, 0.0f);
			return std::memcmp(&a_one, &a_other, sizeof(Values)) == 0;
		}

		// a_again: paint this one over instead of making another (null: a new one)
		std::shared_ptr<Picture> Paint(const std::shared_ptr<Picture>& a_again, RE::NiSourceTexture* a_colour, RE::NiSourceTexture* a_normal, RE::NiSourceTexture* a_mask, const Values& a_values, const std::shared_ptr<Cover>& a_cover, bool a_tell, bool& a_painted)
		{
			for (const auto& picture : s_pictures) {
				if (picture->colour.get() == a_colour && picture->normal.get() == a_normal && picture->mask.get() == a_mask && picture->cover == a_cover && picture->largest == Settings::Get().wearTextureSize && std::memcmp(&picture->values, &a_values, sizeof(Values)) == 0) {
					return picture;  // another shape, or the first-person arms, with the same textures
				}
			}
			a_painted   = true;
			auto* views = ViewOf(a_colour);
			Com<W32::ID3D11Device>        device;
			Com<W32::ID3D11DeviceContext> context;
			views->GetDevice(device.Out());  // the one the game's textures are on
			if (!device || !Compile(device.p)) {
				return nullptr;
			}
			device->GetImmediateContext(context.Out());
			if (!context) {
				return nullptr;
			}
			const auto    largest = static_cast<std::uint32_t>(Settings::Get().wearTextureSize);
			std::uint32_t width = largest, height = largest;
			if (auto* own = reinterpret_cast<W32::ID3D11Texture2D*>(a_colour->rendererTexture->texture)) {
				W32::D3D11_TEXTURE2D_DESC desc{};
				own->GetDesc(&desc);
				width  = std::clamp(desc.width, kSmallest, largest);
				height = std::clamp(desc.height, kSmallest, largest);
			}
			const auto               start   = std::chrono::steady_clock::now();
			auto                     picture = a_again ? a_again : std::make_shared<Picture>();
			const RenderLock         lock;
			if (a_cover && !a_cover->view) {
				W32::D3D11_TEXTURE2D_DESC desc{};
				desc.width = desc.height = static_cast<std::uint32_t>(Wear::kMap);
				desc.mipLevels = desc.arraySize = 1;
				desc.format           = W32::DXGI_FORMAT_R8_UNORM;
				desc.sampleDesc.count = 1;
				desc.usage            = W32::D3D11_USAGE_IMMUTABLE;
				desc.bindFlags        = static_cast<std::uint32_t>(W32::D3D11_BIND_SHADER_RESOURCE);
				W32::D3D11_SUBRESOURCE_DATA pixels{};
				pixels.sysMem      = a_cover->may.data();
				pixels.sysMemPitch = static_cast<std::uint32_t>(Wear::kMap);
				if (device->CreateTexture2D(&desc, &pixels, a_cover->pixels.Out()) < 0 || device->CreateShaderResourceView(a_cover->pixels.p, nullptr, a_cover->view.Out()) < 0) {
					return nullptr;
				}
			}
			W32::D3D11_BUFFER_DESC   size{};
			size.byteWidth = sizeof(Values);
			size.usage     = W32::D3D11_USAGE_IMMUTABLE;
			size.bindFlags = static_cast<std::uint32_t>(W32::D3D11_BIND_CONSTANT_BUFFER);
			W32::D3D11_SUBRESOURCE_DATA content{};
			content.sysMem = &a_values;
			Com<W32::ID3D11Buffer> buffer;
			if (a_again) {
				if (device->CreateBuffer(&size, &content, buffer.Out()) < 0) {
					return nullptr;
				}
				width = picture->wornColour->block.width, height = picture->wornColour->block.height;
			} else {
				picture->wornColour = NewCanvas(device.p, width, height);
				if (picture->wornColour && a_normal) {
					picture->wornNormal = NewCanvas(device.p, width, height);
				}
			}
			if (!a_again && (!picture->wornColour || (a_normal && !picture->wornNormal) || device->CreateBuffer(&size, &content, buffer.Out()) < 0)) {
				Blank(picture->wornColour), Blank(picture->wornNormal);
				return nullptr;
			}
			Clock clock(a_tell ? device.p : nullptr, context.p);
			{
				const Saved                    saved(context.p);
				W32::ID3D11RenderTargetView*   targets[]{ picture->wornColour->target.p, picture->wornNormal ? picture->wornNormal->target.p : nullptr };
				W32::ID3D11ShaderResourceView* sources[]{ ViewOf(a_colour), ViewOf(a_normal), ViewOf(a_mask), a_cover ? a_cover->view.p : nullptr };
				W32::D3D11_VIEWPORT            port{ 0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f };
				context->OMSetRenderTargets(2, targets, nullptr);
				context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
				context->OMSetDepthStencilState(nullptr, 0);
				context->RSSetState(nullptr);
				context->RSSetViewports(1, &port);
				context->IASetInputLayout(nullptr);
				context->IASetPrimitiveTopology(W32::D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
				context->VSSetShader(s_tools.vertex.p, nullptr, 0);
				context->HSSetShader(nullptr, nullptr, 0);
				context->DSSetShader(nullptr, nullptr, 0);
				context->GSSetShader(nullptr, nullptr, 0);
				context->PSSetShader(a_values.tiles > 0.0f ? s_tools.pixel.p : s_tools.simple.p, nullptr, 0);
				context->PSSetShaderResources(0, 4, sources);
				context->PSSetSamplers(0, 1, &s_tools.sampler.p);
				context->PSSetConstantBuffers(0, 1, &buffer.p);
				context->Draw(3, 0);
			}
			context->GenerateMips(picture->wornColour->view.p);
			if (picture->wornNormal) {
				context->GenerateMips(picture->wornNormal->view.p);
			}
			clock.Stop(context.p);
			if (a_again) {
				picture->values = a_values;
				return picture;
			}
			picture->largest = Settings::Get().wearTextureSize;
			picture->colour = RE::NiPointer<RE::NiSourceTexture>(a_colour);
			picture->normal = RE::NiPointer<RE::NiSourceTexture>(a_normal);
			picture->mask   = RE::NiPointer<RE::NiSourceTexture>(a_mask);
			picture->values = a_values;
			picture->cover  = a_cover;
			s_pictures.push_back(picture);
			if (!a_tell) {
				return picture;  // on its way from one stage to the next
			}
			logger::info("[Wear] painted {}x{}{} in {:.2f} ms of the game's time; {} picture(s) held", width, height, a_normal ? " (colour, normal)" : " (colour)",
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(), s_pictures.size());
			return picture;
		}

		// ── shapes ──────────────────────────────────────────────────────────────────────────────────────────────────────
		RE::BSLightingShaderProperty* Lighting(RE::BSGeometry* a_geometry)
		{
			auto* effect = Compat::EffectProperty(a_geometry);
			return effect ? netimmerse_cast<RE::BSLightingShaderProperty*>(effect) : nullptr;
		}
		RE::BSLightingShaderMaterialBase* MaterialOf(RE::BSLightingShaderProperty* a_property)
		{
			return a_property ? static_cast<RE::BSLightingShaderMaterialBase*>(a_property->material) : nullptr;
		}
		bool Suits(Feature a_feature)
		{
			return a_feature == Feature::kDefault || a_feature == Feature::kEnvironmentMap || a_feature == Feature::kGlowMap || a_feature == Feature::kParallax || a_feature == Feature::kParallaxOcc ||
			       a_feature == Feature::kMultilayerParallax;
		}
		void SetAlphaSlot(RE::BSGeometry* a_geometry, const RE::NiPointer<RE::NiAlphaProperty>& a_alpha)
		{
#if OMR_SKYRIM_17
			a_geometry->GetGeometryRuntimeData().alphaProperty = a_alpha;
#else
			a_geometry->GetGeometryRuntimeData().properties[RE::BSGeometry::States::kProperty] = RE::NiPointer<RE::NiProperty>(a_alpha.get());
#endif
		}
		// An alpha property of ours: alpha test, no blending. The engine counts and frees it like its own (same heap, its own destructor).
		RE::NiPointer<RE::NiAlphaProperty> NewAlpha(std::uint8_t a_threshold)
		{
			auto* raw = static_cast<std::uint8_t*>(RE::malloc(sizeof(RE::NiAlphaProperty)));
			if (!raw) {
				return nullptr;
			}
			std::memset(raw, 0, sizeof(RE::NiAlphaProperty));
			*reinterpret_cast<std::uintptr_t*>(raw) = RE::VTABLE_NiAlphaProperty[0].address();
			auto* alpha           = reinterpret_cast<RE::NiAlphaProperty*>(raw);
			alpha->alphaFlags     = 0x12EC;  // 4844: test on, "greater than", blend off
			alpha->alphaThreshold = a_threshold;
			return RE::NiPointer<RE::NiAlphaProperty>(alpha);
		}

		// The shape's material becomes a copy of itself with these textures (as omr/Textures does it with a texture set).
		bool PutOn(RE::BSGeometry* a_geometry, RE::BSLightingShaderProperty* a_property, RE::NiSourceTexture* a_colour, RE::NiSourceTexture* a_normal, float a_reflection)
		{
			auto* material = MaterialOf(a_property);
			auto* copy     = material ? static_cast<RE::BSLightingShaderMaterialBase*>(material->Create()) : nullptr;
			if (!copy) {
				return false;
			}
			copy->CopyMembers(material);
			copy->diffuseTexture = RE::NiPointer<RE::NiSourceTexture>(a_colour);
			copy->normalTexture  = RE::NiPointer<RE::NiSourceTexture>(a_normal);
			if (copy->GetFeature() == Feature::kEnvironmentMap) {
				static_cast<RE::BSLightingShaderMaterialEnvmap*>(copy)->envMapScale = a_reflection;
			}
			a_property->SetMaterial(copy, true);  // the property takes its own copy of it
			a_property->SetupGeometry(a_geometry);
			a_property->FinishSetupGeometry(a_geometry);
			copy->~BSLightingShaderMaterialBase();
			RE::free(copy);
			return true;
		}

		// an item's name and its keywords (ArmorMaterialDwarven, ArmorClothing)
		const std::string& ItemText(const RE::TESObjectARMO* a_armor)
		{
			static auto& s_texts = *new std::unordered_map<RE::FormID, std::string>;
			const auto [it, fresh] = s_texts.try_emplace(a_armor ? a_armor->GetFormID() : 0);
			if (fresh && a_armor) {
				it->second = a_armor->GetName() ? a_armor->GetName() : "";
				for (const auto* keyword : a_armor->GetKeywords()) {
					if (keyword && keyword->formEditorID.c_str()) {
						it->second += std::string(" ") + keyword->formEditorID.c_str();
					}
				}
			}
			return it->second;
		}

		const Picture* PictureOf(RE::NiSourceTexture* a_texture)
		{
			for (const auto& picture : s_pictures) {
				if (a_texture && picture->wornColour && picture->wornColour->texture.get() == a_texture) {
					return picture.get();
				}
			}
			return nullptr;
		}

		// ── openings ────────────────────────────────────────────────────────────────────────────────────────────────────
		// What is worn is copied a few shapes a tick (nothing depends on the pose: Open.h lays them all into the rest pose) and worked out on a thread of its own.
		struct Job
		{
			std::vector<RE::BSGeometry*>        shapes;  // to compare with only, never followed after its copy was taken
			std::vector<Overlap::RawShape>      raw;
			std::vector<char>                   skin, thin;
			std::vector<int>                    group;
			std::vector<RE::NiPointer<RE::NiSourceTexture>> colours;  // by group; taken and let go of on the main thread
			std::vector<const void*>            seen;
			bool                                keep   = true;
			double                              copied = 0.0, worked = 0.0;  // ms
			Wear::Openings                      found;
			std::size_t                         unread = 0;
			std::string                         unreadNames;
			std::atomic<bool>                   stop{ false };  // nobody wants the answer any more
			bool                                dropped = false, cached = false;
			bool                                failed = false;
			std::atomic<bool>                   done{ false };
		};
		constexpr int kStill = 10;  // ticks nothing may have changed before the shapes are looked at
		struct Known
		{
			std::shared_ptr<Job>                                      job;       // being copied, or at work
			bool                                                      started = false;
			std::vector<const void*>                                  seen, answered;  // what is drawn now, and what the answers below are for
			int                                                       still = 0;
			bool                                                      keep  = true;    // the answers keep the chest and the hips covered
			std::map<RE::NiSourceTexture*, std::pair<RE::NiPointer<RE::NiSourceTexture>, std::shared_ptr<Cover>>> covers;  // by its own colour texture
			std::map<RE::BSGeometry*, std::vector<RE::BSGeometry*>>   opens;     // shapes that may open, and those that keep the chest and hips behind them covered
			std::map<RE::BSGeometry*, std::shared_ptr<const Wear::Spots>> spots;  // of those that tear in their mesh
			std::set<RE::BSGeometry*>                                 drawn;
		};
		auto& s_known = *new Known;

		void Work(Job& a_job)
		{
			struct Stopped {};
			using Clock_ = std::chrono::steady_clock;
			const auto start = Clock_::now();
			auto       slice = start;
			double     slept = 0.0;
			// It has time: three milliseconds of work, then twenty of rest, so that the game never feels it. About ten seconds for a large outfit.
			const auto pause = [&] {
				if (Clock_::now() - slice < std::chrono::milliseconds(3)) {
					return;
				}
				if (a_job.stop) {
					throw Stopped{};
				}
				const auto from = Clock_::now();
				std::this_thread::sleep_for(std::chrono::milliseconds(20));
				slice = Clock_::now();
				slept += std::chrono::duration<double, std::milli>(slice - from).count();
			};
			try {
				auto key = Wear::Cache::Mix(Wear::Cache::Mix(0xCBF29CE484222325ull, Wear::Cache::kVersion), std::uint32_t{ a_job.keep });
				for (std::size_t i = 0; i < a_job.raw.size(); ++i) {
					key = Wear::Cache::KeyOf(a_job.raw[i], a_job.skin[i] != 0, a_job.thin[i] != 0, a_job.group[i], key);
					pause();
				}
				const auto file = std::filesystem::path(kCache) / (Wear::Cache::Name(key) + ".omro");
				if (std::vector<std::uint8_t> bytes; Wear::Cache::Read(file, key, bytes) && Wear::Cache::Unpack(bytes, a_job.raw.size(), a_job.found)) {
					a_job.cached = true;
					a_job.worked = std::chrono::duration<double, std::milli>(Clock_::now() - start).count() - slept;
					a_job.done   = true;
					return;
				}
				a_job.found = {};
				Wear::Rest              rest;
				std::vector<Wear::Part> parts(a_job.raw.size());
				std::vector<std::size_t> order(parts.size()), waiting;
				for (std::size_t i = 0; i < order.size(); ++i) {
					order[i] = i;
				}
				std::ranges::stable_sort(order, [&](std::size_t l, std::size_t r) {  // the body sets the pose
					return a_job.skin[l] != a_job.skin[r] ? a_job.skin[l] > a_job.skin[r] : a_job.raw[l].bones.size() > a_job.raw[r].bones.size();
				});
				for (bool more = true; more && !order.empty(); order.swap(waiting)) {  // hands and feet share no bone with each other, only with what comes later
					more = false;
					waiting.clear();
					for (const auto i : order) {
						if (!Wear::Lay(a_job.raw[i], rest)) {
							waiting.push_back(i);
							continue;
						}
						more           = true;
						parts[i].group = a_job.group[i];
						parts[i].thin  = a_job.thin[i] != 0;
						if (!Wear::ReadPart(a_job.raw[i], rest, a_job.skin[i] != 0, parts[i])) {
							a_job.unreadNames += (a_job.unreadNames.empty() ? "" : ", ") + a_job.raw[i].name + (a_job.raw[i].unread.empty() ? "" : " (" + a_job.raw[i].unread + ")");
							parts[i].mesh = {};
							parts[i].uv.clear();
							++a_job.unread;
						}
						a_job.raw[i] = {};
						pause();
					}
				}
				a_job.unread += order.size();
				a_job.found = Wear::FindOpenings(parts, a_job.keep, pause);
				Wear::Cache::Write(file, key, Wear::Cache::Pack(a_job.found));
			} catch (const Stopped&) {
				a_job.dropped = true;
			} catch (...) {
				a_job.failed = true;
			}
			a_job.worked = std::chrono::duration<double, std::milli>(Clock_::now() - start).count() - slept;
			a_job.done   = true;
		}

		bool Transparent(const RE::NiAlphaProperty* a_alpha) { return a_alpha && (a_alpha->GetAlphaTesting() || a_alpha->GetAlphaBlending()); }
		RE::NiAlphaProperty* OwnAlpha(RE::BSGeometry* a_geometry, const Entry* a_entry)
		{
			auto* slot = Compat::AlphaProperty(a_geometry);
			return a_entry && a_entry->alpha && slot == a_entry->alpha.get() ? a_entry->ownAlpha.get() : slot;
		}

		void LookForOpenings(RE::Actor* a_actor, const std::vector<Shape>& a_shapes, bool a_wanted)
		{
			const bool keep = Settings::Get().wearKeepCovered;
			auto&      k    = s_known;
			if (!a_wanted) {
				k.still = 0;
				if (k.job && !k.started) {
					k.job = nullptr;
				}
				return;
			}
			std::vector<RE::BSGeometry*> skin;
			Underlayer::DrawnSkin(a_actor, skin);
			std::vector<const void*> seen{ keep ? &s_known : nullptr, reinterpret_cast<const void*>(static_cast<std::uintptr_t>(WearRules::Version())) };
			k.drawn.clear();
			for (const auto& shape : a_shapes) {
				if (!shape.firstPerson) {
					seen.push_back(shape.geometry);
					k.drawn.insert(shape.geometry);
				}
			}
			for (auto* geometry : skin) {
				seen.push_back(geometry->GetGeometryRuntimeData().skinInstance.get());
			}
			if (seen != k.seen) {
				k.seen  = std::move(seen);
				k.still = 0;
			} else if (k.still < kStill) {
				++k.still;
			}
			if (k.job && k.started && k.job->done) {
				const auto job = std::exchange(k.job, nullptr);
				k.started      = false;
				if (job->dropped) {
					// (what is worn changed: the next one begins below)
				} else if (job->failed) {
					logger::warn("[Wear] where tears may open could not be worked out: they are only drawn.");
					k.answered = job->seen;
					k.covers.clear(), k.opens.clear(), k.spots.clear();
				} else if (job->seen == k.seen) {
					decltype(k.covers) covers;
					for (auto& [group, map] : job->found.maps) {
						const auto& colour = job->colours[static_cast<std::size_t>(group)];
						const auto  old    = k.covers.find(colour.get());
						auto        cover  = old != k.covers.end() && old->second.second->may == map.may && old->second.second->any == map.any ? old->second.second : nullptr;
						if (!cover) {
							cover      = std::make_shared<Cover>();
							cover->may = std::move(map.may), cover->any = map.any;
						}
						covers[colour.get()] = { colour, cover };
					}
					k.covers = std::move(covers);
					k.opens.clear(), k.spots.clear();
					for (auto& [part, spots] : job->found.spots) {
						k.spots[job->shapes[static_cast<std::size_t>(part)]] = std::make_shared<const Wear::Spots>(std::move(spots));
					}
					for (std::size_t i = 0; i < job->shapes.size(); ++i) {
						if (job->found.opens[i]) {
							auto& relies = k.opens[job->shapes[i]];
							for (const int other : job->found.relies[i]) {
								relies.push_back(job->shapes[static_cast<std::size_t>(other)]);
							}
						}
					}
					k.answered = job->seen, k.keep = job->keep;
					logger::info("[Wear] openings: {} of {} shape(s) may tear open, {} of them in the mesh, chest and hips {}; {} not read{}; {} rays, {}{:.0f} ms of work in the background, {:.1f} ms of the game's time to copy", k.opens.size(),
						job->shapes.size(), k.spots.size(), job->keep ? "kept covered" : "not kept covered", job->unread, job->unreadNames.empty() ? "" : ": " + job->unreadNames, job->found.rays, job->cached ? "from the cache, " : "", job->worked, job->copied);
				}
			}
			if (k.job && k.started && k.job->seen != k.seen) {
				k.job->stop = true;
			}
			if (k.job && !k.started && k.job->seen != k.seen) {
				k.job = nullptr;  // something changed while it was being copied
			}
			if (!k.job && k.still >= kStill && k.answered != k.seen) {
				k.job       = std::make_shared<Job>();
				k.started   = false;
				k.job->seen = k.seen, k.job->keep = keep;
				std::map<RE::NiSourceTexture*, int> groups;
				for (const auto& shape : a_shapes) {
					if (shape.firstPerson) {
						continue;
					}
					const auto  it    = s_entries.find(shape.geometry);
					const auto* entry = it != s_entries.end() ? &it->second : nullptr;
					int         group = -1;
					// metal and stones do not tear: they only lie in the way of the others
					if (entry && entry->colour && !entry->hard) {
						const auto [found, fresh] = groups.try_emplace(entry->colour.get(), static_cast<int>(groups.size()));
						if (fresh) {
							k.job->colours.push_back(entry->colour);
						}
						group = found->second;
					}
					k.job->shapes.push_back(shape.geometry), k.job->skin.push_back(0), k.job->group.push_back(group);
					k.job->thin.push_back(Transparent(OwnAlpha(shape.geometry, entry)));
				}
				for (auto* geometry : skin) {
					k.job->shapes.push_back(geometry), k.job->skin.push_back(1), k.job->group.push_back(-1), k.job->thin.push_back(0);
				}
			}
			if (k.job && !k.started) {
				const auto start = std::chrono::steady_clock::now();
				const auto spent = [&] { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(); };
				do {  // (every one of them is still drawn: the job is dropped above when that changes)
					if (k.job->raw.size() == k.job->shapes.size()) {
						k.started = true;
						break;
					}
					auto* geometry = k.job->shapes[k.job->raw.size()];
					Underlayer::ReadShape(geometry, k.job->raw.emplace_back());
					if (const auto entry = s_entries.find(geometry); entry != s_entries.end()) {
						WearMesh::Whole(entry->second.mesh, geometry, k.job->raw.back());
					}
					k.job->raw.back().name = geometry->name.c_str() ? geometry->name.c_str() : "";
				} while (spent() < 0.5);
				k.job->copied += spent();
				if (k.started) {
					std::thread([job = k.job] {
						WearDrive::Quiet(-2);  // the lowest
						Work(*job);
					}).detach();
				}
			}
		}

		// May tears in this shape be openings now? The layers that keep the chest and hips behind it covered must still be there.
		bool MayOpen(RE::BSGeometry* a_geometry)
		{
			const auto it = s_known.opens.find(a_geometry);
			if (it == s_known.opens.end() || (Settings::Get().wearKeepCovered && !s_known.keep)) {
				return false;
			}
			return std::ranges::all_of(it->second, [](RE::BSGeometry* a_other) { return s_known.drawn.contains(a_other); });
		}

		// Its own textures, reflection and alpha again. What somebody else has changed since stays as they left it.
		void TakeOff(Entry& a_entry)
		{
			auto* geometry = a_entry.geometry.get();
			WearMesh::Mend(a_entry.mesh, geometry);
			if (a_entry.alpha && Compat::AlphaProperty(geometry) == a_entry.alpha.get()) {
				SetAlphaSlot(geometry, a_entry.ownAlpha);
			}
			a_entry.alpha = nullptr, a_entry.ownAlpha = nullptr;
			auto* property = Lighting(geometry);
			auto* material = MaterialOf(property);
			if (material && a_entry.picture && PictureOf(material->diffuseTexture.get())) {
				PutOn(geometry, property, a_entry.colour.get(), a_entry.normal.get(), a_entry.reflection);
			}
			a_entry.picture = nullptr;
		}
	}

	void Prepare()
	{
		int none = Code::kNone;
		if (s_code.state.compare_exchange_strong(none, Code::kWorking)) {
			std::thread([] {
				WearDrive::Quiet(-1);  // below the game's own
				bool ok = false;
				try {
					ok = MakeCode();
				} catch (...) {
					logger::error("[Wear] the filter could not be made: no wear is shown.");
				}
				s_code.state = ok ? Code::kReady : Code::kFailed;
			}).detach();
		}
	}

	void Tidy()
	{
		ReadClocks();
		WearMesh::Tidy();
		if (s_entries.empty() && s_pictures.empty()) {
			return;
		}
		std::erase_if(s_entries, [](const auto& a_item) { return a_item.second.geometry->GetRefCount() <= 1; });  // its 3D is gone
		std::erase_if(s_pictures, [](const std::shared_ptr<Picture>& a_picture) {
			const bool free = a_picture.use_count() == 1 && a_picture->wornColour->texture->GetRefCount() <= 1 && (!a_picture->wornNormal || a_picture->wornNormal->texture->GetRefCount() <= 1);
			a_picture->rest = free ? a_picture->rest + 1 : 0;
			if (a_picture->rest <= kRest) {
				return false;
			}
			Blank(a_picture->wornColour), Blank(a_picture->wornNormal);
			return true;
		});
	}

	bool Update(RE::Actor* a_actor, const std::vector<Shape>& a_shapes)
	{
		const auto& settings = Settings::Get();
		Prepare();
		if (s_code.state != Code::kReady) {
			return s_code.state != Code::kFailed;  // it shows as soon as the filter is there
		}
		if (s_tools.tried && !s_tools.ready) {
			return false;
		}
		// A new painting at most every thirtieth of a second: an outfit wears in over a second or two. (Painting over in another colour is not held up.)
		static auto s_nextPaint = std::chrono::steady_clock::time_point{};
		const auto  thisTick    = std::chrono::steady_clock::now();
		const bool  mayPaint    = thisTick >= s_nextPaint;
		constexpr float kTears = Wear::kTears;  // the filter tears from here on
		const bool     holes  = settings.wearHoles && !settings.wearSimple;
		LookForOpenings(a_actor, a_shapes, holes && std::ranges::any_of(a_shapes, [](const Shape& a_shape) { return !a_shape.firstPerson && Wear::LookOf(a_shape.damage) >= kTears; }));
		static std::size_t s_turn = 0;  // where the next tick begins, so that a few fast ones do not keep the others waiting
		const std::size_t  first  = s_turn;
		int                painted = 0, clean = 0, cut = 0;
		for (std::size_t n = 0; n < a_shapes.size(); ++n) {
			const std::size_t index = (first + n) % a_shapes.size();
			const auto& [geometry, armor, damage, pattern, firstPerson] = a_shapes[index];
			const float look  = Wear::LookOf(damage);
			const int   stage = Wear::StageOf(damage);
			if (look <= 0.0f) {
				if (const auto old = s_entries.find(geometry); old != s_entries.end()) {
					TakeOff(old->second);
					s_entries.erase(old);
					++clean;
				}
				continue;
			}
			auto* property = Lighting(geometry);
			auto* material = MaterialOf(property);
			if (!material || !Suits(material->GetFeature()) || !material->diffuseTexture) {
				continue;
			}
			auto it = s_entries.find(geometry);
			// its own textures: what it wears now, unless that is ours (then what ours was made from)
			const auto* now = PictureOf(material->diffuseTexture.get());
			const bool  ours = now && it != s_entries.end() && it->second.picture.get() == now;
			if (!ours) {
				if (it == s_entries.end()) {
					it = s_entries.emplace(geometry, Entry{}).first;
					it->second.geometry = RE::NiPointer<RE::BSGeometry>(geometry);
				}
				auto& fresh = it->second;
				if (fresh.colour.get() != (now ? now->colour.get() : material->diffuseTexture.get())) {
					fresh.failed = false;
				}
				fresh.picture    = nullptr;
				fresh.colour     = now ? now->colour : material->diffuseTexture;
				fresh.normal     = now && now->wornNormal && now->wornNormal->texture == material->normalTexture ? now->normal : material->normalTexture;
				fresh.mask       = material->GetFeature() == Feature::kEnvironmentMap ? static_cast<RE::BSLightingShaderMaterialEnvmap*>(material)->envMaskTexture : nullptr;
				fresh.rules      = -1;
				fresh.reflection = material->GetFeature() == Feature::kEnvironmentMap ? static_cast<RE::BSLightingShaderMaterialEnvmap*>(material)->envMapScale : 1.0f;
			}
			auto& entry = it->second;
			if (entry.rules != WearRules::Version()) {
				entry.said       = {};
				const char* path = material->textureSet ? material->textureSet->GetTexturePath(RE::BSTextureSet::Texture::kDiffuse) : nullptr;
				Wear::Tell(geometry->name.c_str() ? geometry->name.c_str() : "", path ? path : "", ItemText(armor), entry.said);
				const auto guide = WearRules::Of(armor, geometry->name.c_str() ? geometry->name.c_str() : "");
				Wear::Follow(guide, entry.said);
				entry.hard  = guide.tears >= 0 ? guide.tears == 0 : Wear::Hard(geometry->name.c_str() ? geometry->name.c_str() : "", entry.said);
				entry.rules = WearRules::Version();
			}
			if (entry.failed) {
				WearMesh::Mend(entry.mesh, geometry);
				continue;
			}
			if (!ViewOf(entry.colour.get()) || (entry.normal && !ViewOf(entry.normal.get())) || (entry.mask && !ViewOf(entry.mask.get()) && ++entry.waited < 120)) {
				continue;  // still loading
			}

			// Its texture repeats: the tears are in its mesh. Closed at once when they may not be there, a step at a time otherwise, one shape a tick.
			const auto spots = holes && !firstPerson && look >= kTears && MayOpen(geometry) ? s_known.spots.find(geometry) : s_known.spots.end();
			if (spots == s_known.spots.end()) {
				if (entry.mesh) {
					WearMesh::Mend(entry.mesh, geometry);
					logger::info("[Wear] '{}': its mesh is whole again", geometry->name.c_str());
				}
				entry.above = -1;
			} else if (!entry.meshFailed && cut < 1) {
				const int above = Wear::GoneAbove(look);
				if (entry.spots != spots->second || entry.orderOf != pattern) {
					entry.spots = spots->second, entry.order = Wear::OrderOf(*entry.spots, pattern), entry.orderOf = pattern, entry.above = -1;
				}
				if (entry.above != above || !WearMesh::Holds(entry.mesh, geometry)) {
					const bool  first_ = !entry.mesh;
					std::string why;
					++cut;
					entry.meshFailed = !WearMesh::Tear(entry.mesh, geometry, entry.order, above, why);
					entry.above      = above;
					if (entry.meshFailed) {
						WearMesh::Mend(entry.mesh, geometry);
						logger::warn("[Wear] '{}': its mesh cannot be torn, {}", geometry->name.c_str(), why);
					} else if (first_) {
						std::size_t gone = 0, all = 0;
						for (const auto& part : entry.order) {
							all += part.size(), gone += static_cast<std::size_t>(std::ranges::count_if(part, [&](std::uint8_t a_at) { return a_at > above; }));
						}
						logger::info("[Wear] '{}': its texture repeats, so it tears in its mesh: {} of {} triangles gone, pattern {}", geometry->name.c_str(), gone, all, pattern);
					}
				}
			}

			// a model-space normal map has no shine in its alpha and turns another way: left alone
			const bool  simple     = settings.wearSimple;
			const bool  drawNormal = !simple && entry.normal && !property->flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kModelSpaceNormals);
			auto*       own        = OwnAlpha(geometry, &entry);
			const bool  cutOut     = Transparent(own);  // its texture's alpha is looked at already
			const auto  known      = holes && look >= kTears ? s_known.covers.find(entry.colour.get()) : s_known.covers.end();
			auto        cover      = known != s_known.covers.end() && known->second.second->any ? known->second.second : nullptr;
			const bool  opens      = cover && !firstPerson && MayOpen(geometry);
			if (cutOut && !opens) {
				cover = nullptr;  // what is painted would be cut out at once
			}
			Values      values     = entry.said;
			values.wear      = look;
			values.pattern   = static_cast<float>(pattern);
			values.reflects  = material->GetFeature() == Feature::kEnvironmentMap ? 1.0f : 0.0f;
			values.hasMask   = ViewOf(entry.mask.get()) ? 1.0f : 0.0f;
			values.holes     = cover ? 1.0f : !settings.wearHoles && look >= kTears && !entry.hard ? 2.0f : 0.0f;
			if (settings.wearTear.own) {  // the player's choice, over an author's
				std::ranges::copy(settings.wearTear.rgb, values.thread), values.ownThread = 1.0f;
			}
			if (look < kTears || entry.hard) {  // no tears (yet)
				std::ranges::fill(values.thread, 0.0f), values.ownThread = 0.0f;
			}
			values.ownAlpha  = cutOut ? 1.0f : 0.0f;
			values.hasNormal = drawNormal ? 1.0f : 0.0f;
			if (simple) {
				values = Wear::Simple(entry.said, look, material->GetFeature() == Feature::kEnvironmentMap, settings.wearTowards.own ? settings.wearTowards.rgb : nullptr);
			}
			// The painted openings only show with an alpha test. One is added when the shape has none, and taken off at once when something that covers it goes.
			const bool painted_ = entry.picture && entry.picture->cover == cover && entry.picture->largest == settings.wearTextureSize && std::memcmp(&entry.picture->values, &values, sizeof(Values)) == 0;
			const bool test     = opens && !cutOut && entry.picture && entry.picture->cover == cover;  // (also while the next step of its wear waits to be painted)
			if (test != (entry.alpha != nullptr)) {
				if (test) {
					entry.ownAlpha = RE::NiPointer<RE::NiAlphaProperty>(Compat::AlphaProperty(geometry));
					entry.alpha    = NewAlpha(128);
					entry.failed   = !entry.alpha;
				}
				if (entry.alpha && (test || Compat::AlphaProperty(geometry) == entry.alpha.get())) {
					SetAlphaSlot(geometry, test ? entry.alpha : entry.ownAlpha);
					property->lastRenderPassState = (std::numeric_limits<std::int32_t>::max)();  // its passes are made again, with or without the test
				}
				if (!test) {
					entry.alpha = nullptr, entry.ownAlpha = nullptr;
				}
				logger::info("[Wear] '{}': {}", geometry->name.c_str(), test ? "torn open, through an alpha property it did not have" : "closed again");
			}
			if (painted_) {
				continue;  // as it should be
			}
			// The player is choosing a colour, one for every armour: whoever shares this picture wants the same change.
			const bool recolour = (simple ? settings.wearTowards.own : settings.wearTear.own) && entry.picture && entry.picture->cover == cover && entry.picture->largest == settings.wearTextureSize &&
			                      (simple || entry.picture->values.ownThread > 0.5f) && SameButColour(entry.picture->values, values);
			if (painted >= (recolour ? kColoursATick : mayPaint ? kPaintsATick : 0)) {
				continue;  // next tick
			}
			const bool tell = entry.told != stage;
			bool       made = false;
			auto picture = Paint(recolour ? entry.picture : nullptr, entry.colour.get(), drawNormal ? entry.normal.get() : nullptr, values.hasMask > 0.5f ? entry.mask.get() : nullptr, values, cover, tell, made);
			if (made) {
				if (!recolour) {
					s_nextPaint = thisTick + std::chrono::milliseconds(33);
				}
				++painted;
				s_turn = index + 1;
			}
			if (picture && picture == entry.picture) {
				continue;  // painted over: the shape has it on already
			}
			auto* worn = picture && picture->wornNormal ? picture->wornNormal->texture.get() : entry.normal.get();
			if (!picture || !PutOn(geometry, property, picture->wornColour->texture.get(), worn, entry.reflection * (1.0f - 0.75f * values.wear))) {
				logger::warn("[Wear] '{}': no worn textures for it", geometry->name.c_str());
				entry.failed = true;
				continue;
			}
			entry.picture = picture;
			if (!tell) {
				continue;
			}
			entry.told = stage;
			logger::info("[Wear] '{}' at stage {}, pattern {}: names say metal {:.1f}, leather {:.1f}, cloth {:.1f}, fur {:.1f}; {}; {}", geometry->name.c_str(), stage, pattern, values.metal, values.leather, values.cloth, values.fur,
				values.reflects > 0.5f ? (values.hasMask > 0.5f ? "reflects by a mask" : "reflects") : "does not reflect",
				entry.mesh ? "torn in its mesh" : simple ? "the simple look" : values.holes > 1.5f ? "tears painted, as set" : !cover ? "tears only drawn" : cutOut ? "tears open through its own transparency" : opens ? "tears open next" : "tears only drawn on this one");
		}
		if (clean > 0) {
			logger::info("[Wear] {} shape(s) have their own textures again", clean);
		}
		return !s_entries.empty();
	}

	void Reset()
	{
		for (auto& [geometry, entry] : s_entries) {
			TakeOff(entry);
		}
		s_entries.clear();
		if (s_known.job) {
			s_known.job->colours.clear();  // let go of here, not on its thread (which never looks at them)
		}
		s_known = {};  // (a job at work ends by itself; nobody asks for it any more)
	}
}

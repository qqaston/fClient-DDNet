/* Copyright © 2026 BestProject Team */
#include "server_map_preview.h"

#include "cache_path.h"
#include "http_json.h"

#include <base/color.h>
#include <base/io.h>
#include <base/math.h>
#include <base/secure.h>
#include <base/str.h>

#include <engine/engine.h>
#include <engine/graphics.h>
#include <engine/http.h>
#include <engine/shared/config.h>
#include <engine/shared/jobs.h>
#include <engine/shared/json.h>
#include <engine/storage.h>

#include <game/client/components/envelope_state.h>
#include <game/client/components/mapimages.h>
#include <game/client/gameclient.h>
#include <game/layers.h>
#include <game/localization.h>
#include <game/map/map_renderer.h>
#include <game/mapitems.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace
{
	constexpr float ZOOM_MIN = 0.08f;
	constexpr float ZOOM_MAX = 2.0f;
	constexpr float ZOOM_STEP = 1.15f;
	constexpr float CORNER_RADIUS = 12.0f;
	constexpr float EXPAND_SECONDS = 0.35f;
	constexpr float HEIGHT_MIN = 72.0f;
	constexpr float HEIGHT_MAX = 420.0f;
	constexpr float RESIZE_GRIP = 16.0f;
	constexpr float PREVIEW_DEBOUNCE_SECONDS = 0.16f;
	constexpr int64_t PREVIEW_UPLOAD_BUDGET_US = 2500;
	constexpr int MAX_CACHED_MAPS = 8;
	constexpr int64_t MAX_MAP_BYTES = 64ll * 1024 * 1024;
	constexpr int64_t MAX_MAPINFO_BYTES = 8ll * 1024 * 1024;
	constexpr int MAX_MAPINFO_ENTRIES = 50000;
	const char *const MAPINFO_URL = "https://ddnet.org/releases/maps.json";
	const char *const MAPINFO_CACHE_PATH = "ddnet-maps.json";
	const char *const VOTE_THUMBNAIL_PREFIX = "https://ddnet.org/ranks/maps/";

	std::string VoteThumbnailSlug(const json_value &Thumbnail)
	{
		if(Thumbnail.type != json_string || Thumbnail.u.string.ptr == nullptr)
			return {};
		const std::string_view Url(Thumbnail.u.string.ptr, Thumbnail.u.string.length);
		if(!Url.starts_with(VOTE_THUMBNAIL_PREFIX) || !Url.ends_with(".png"))
			return {};
		const size_t PrefixLength = str_length(VOTE_THUMBNAIL_PREFIX);
		if(Url.size() <= PrefixLength + 4)
			return {};
		std::string Slug(Url.substr(PrefixLength, Url.size() - PrefixLength - 4));
		if(Slug.size() > 63 || !str_utf8_check(Slug.c_str()))
			return {};
		for(const unsigned char C : Slug)
		{
			if(!((C >= 'a' && C <= 'z') || (C >= 'A' && C <= 'Z') || (C >= '0' && C <= '9') || C == '_' || C == '-' || C >= 128))
				return {};
		}
		return Slug;
	}

	class CPreviewViewport
	{
		IGraphics *m_pGraphics;
		bool m_Pushed = false;

	public:
		explicit CPreviewViewport(IGraphics *pGraphics) :
			m_pGraphics(pGraphics) {}

		~CPreviewViewport()
		{
			if(m_Pushed)
				m_pGraphics->PopPreviewViewport();
		}

		void Push(int X, int Y, int W, int H)
		{
			m_pGraphics->PushPreviewViewport(X, Y, W, H);
			m_Pushed = true;
		}
	};

	void DrawOutsideRoundedCorners(IGraphics *pGraphics, float x, float y, float w, float h, float r, ColorRGBA Color)
	{
		if(r <= 0.0f || w < r * 2.0f || h < r * 2.0f)
			return;

		const int NumSegments = 8;
		IGraphics::CFreeformItem aItems[NumSegments * 4];
		int Num = 0;
		const float Step = pi / 2.0f / NumSegments;
		for(int i = 0; i < NumSegments; i++)
		{
			const float A0 = i * Step;
			const float A1 = (i + 1) * Step;
			const float C0 = std::cos(A0);
			const float S0 = std::sin(A0);
			const float C1 = std::cos(A1);
			const float S1 = std::sin(A1);
			const float Ax0 = x + (1.0f - C0) * r;
			const float Ay0 = y + (1.0f - S0) * r;
			const float Ax1 = x + (1.0f - C1) * r;
			const float Ay1 = y + (1.0f - S1) * r;
			aItems[Num++] = IGraphics::CFreeformItem(x, y, Ax0, Ay0, Ax1, Ay1, Ax1, Ay1);
			aItems[Num++] = IGraphics::CFreeformItem(x + w, y, x + w - (Ax0 - x), Ay0, x + w - (Ax1 - x), Ay1, x + w - (Ax1 - x), Ay1);
			aItems[Num++] = IGraphics::CFreeformItem(x, y + h, Ax0, y + h - (Ay0 - y), Ax1, y + h - (Ay1 - y), Ax1, y + h - (Ay1 - y));
			aItems[Num++] = IGraphics::CFreeformItem(x + w, y + h, x + w - (Ax0 - x), y + h - (Ay0 - y), x + w - (Ax1 - x), y + h - (Ay1 - y), x + w - (Ax1 - x), y + h - (Ay1 - y));
		}

		pGraphics->TextureClear();
		pGraphics->QuadsBegin();
		pGraphics->SetColor(Color);
		pGraphics->QuadsDrawFreeform(aItems, Num);
		pGraphics->QuadsEnd();
	}

	float ZoomForView(float Aspect, float WorldH)
	{
		const float Amount = 1150.0f * 1000.0f;
		const float WMax = 1500.0f;
		const float HMax = 1050.0f;
		const float SafeAspect = std::max(Aspect, 0.001f);
		const float Div = std::sqrt(Amount) / std::sqrt(SafeAspect);
		const float PreW = Div * SafeAspect;
		float PreH = Div;
		if(PreW > WMax)
		{
			PreH = WMax / SafeAspect;
		}
		if(PreH > HMax)
		{
			PreH = HMax;
		}
		if(PreH <= 0.0f)
			return 1.0f;
		return std::max(WorldH / PreH, 0.05f);
	}

	void DrawGripStroke(IGraphics::CFreeformItem *pItem, float X0, float Y0, float X1, float Y1, float Thick)
	{
		const float Dx = X1 - X0;
		const float Dy = Y1 - Y0;
		const float Len = std::sqrt(Dx * Dx + Dy * Dy);
		const float Nx = -Dy / Len * Thick * 0.5f;
		const float Ny = Dx / Len * Thick * 0.5f;
		*pItem = IGraphics::CFreeformItem(X0 + Nx, Y0 + Ny, X1 + Nx, Y1 + Ny, X0 - Nx, Y0 - Ny, X1 - Nx, Y1 - Ny);
	}

	void DrawResizeGrip(IGraphics *pGraphics, float Right, float Bottom)
	{
		IGraphics::CFreeformItem aItems[3];
		const float Pad = 2.5f;
		const float Step = 3.8f;
		for(int i = 0; i < 3; i++)
		{
			const float Dist = Pad + (i + 1) * Step;
			DrawGripStroke(&aItems[i], Right - Dist, Bottom - Pad, Right - Pad, Bottom - Dist, 1.45f);
		}
		pGraphics->TextureClear();
		pGraphics->QuadsBegin();
		pGraphics->SetColor(0.22f, 0.22f, 0.24f, 0.95f);
		pGraphics->QuadsDrawFreeform(aItems, 3);
		pGraphics->QuadsEnd();
	}

	ColorRGBA CategoryColor(const char *pCategory)
	{
		if(str_comp_nocase(pCategory, "Novice") == 0)
			return ColorRGBA(0.35f, 0.95f, 0.45f, 1.0f);
		if(str_comp_nocase(pCategory, "Moderate") == 0)
			return ColorRGBA(0.95f, 0.85f, 0.25f, 1.0f);
		if(str_comp_nocase(pCategory, "Brutal") == 0)
			return ColorRGBA(1.0f, 0.55f, 0.15f, 1.0f);
		if(str_comp_nocase(pCategory, "Insane") == 0)
			return ColorRGBA(1.0f, 0.25f, 0.35f, 1.0f);
		if(str_comp_nocase(pCategory, "Dummy") == 0)
			return ColorRGBA(0.35f, 0.75f, 1.0f, 1.0f);
		if(str_comp_nocase(pCategory, "Solo") == 0)
			return ColorRGBA(0.85f, 0.45f, 1.0f, 1.0f);
		if(str_comp_nocase(pCategory, "DDmax") == 0)
			return ColorRGBA(0.25f, 0.9f, 0.85f, 1.0f);
		if(str_comp_nocase(pCategory, "Oldschool") == 0)
			return ColorRGBA(0.75f, 0.75f, 0.75f, 1.0f);
		if(str_comp_nocase(pCategory, "Race") == 0)
			return ColorRGBA(0.45f, 0.9f, 0.55f, 1.0f);
		if(str_comp_nocase(pCategory, "Block") == 0)
			return ColorRGBA(1.0f, 0.4f, 0.4f, 1.0f);
		if(str_comp_nocase(pCategory, "Fun") == 0)
			return ColorRGBA(0.95f, 0.55f, 0.95f, 1.0f);
		return ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
	}

	float DoZoomHandle(CUi *pUi, const void *pId, const CUIRect &Hit, float Current, CUIRect *pHandle)
	{
		Current = std::clamp(Current, 0.0f, 1.0f);
		const float HandleH = std::min(26.0f, std::max(12.0f, Hit.h * 0.28f));
		const float HandleW = std::min(6.0f, Hit.w);
		CUIRect Handle;
		Handle.w = HandleW;
		Handle.h = HandleH;
		Handle.x = Hit.x + (Hit.w - Handle.w) * 0.5f;
		const float Travel = std::max(1.0f, Hit.h - Handle.h);
		Handle.y = Hit.y + Travel * Current;

		if(pHandle != nullptr)
			*pHandle = Handle;
		return Current;
	}

	bool IsSafeMapName(const char *pName)
	{
		if(pName == nullptr || pName[0] == '\0' || str_has_cc(pName))
			return false;
		const int Len = str_length(pName);
		if(Len <= 0 || Len >= MAX_MAP_LENGTH)
			return false;
		if(str_find(pName, "/") != nullptr || str_find(pName, "\\") != nullptr || str_find(pName, "..") != nullptr)
			return false;
		return true;
	}

	struct SFindDownloadedMapCtx
	{
		const char *m_pRawPrefix;
		const char *m_pSanitizedPrefix;
		char *m_pOutPath;
		int m_OutPathSize;
		bool m_Found = false;
	};

	[[maybe_unused]] int FindDownloadedMapCallback(const char *pName, int IsDir, int DirType, void *pUser)
	{
		auto *pCtx = static_cast<SFindDownloadedMapCtx *>(pUser);
		if(pCtx->m_Found || IsDir || !pName || !str_endswith_nocase(pName, ".map"))
			return 0;

		const auto MatchesPrefix = [&](const char *pPrefix) {
			if(!pPrefix || !pPrefix[0])
				return false;
			const int PrefixLen = str_length(pPrefix);
			return str_comp_nocase_num(pName, pPrefix, PrefixLen) == 0 && pName[PrefixLen] == '_';
		};

		if(MatchesPrefix(pCtx->m_pRawPrefix) || MatchesPrefix(pCtx->m_pSanitizedPrefix))
		{
			str_format(pCtx->m_pOutPath, pCtx->m_OutPathSize, "downloadedmaps/%s", pName);
			pCtx->m_Found = true;
			return 1;
		}
		return 0;
	}

	vec2 ComputeInitialCameraForMap(IMap *pMap, CLayers *pLayers, float &OutMapWidth, float &OutMapHeight)
	{
		OutMapWidth = 0.0f;
		OutMapHeight = 0.0f;
		CMapItemLayerTilemap *pGame = pLayers ? pLayers->GameLayer() : nullptr;
		if(pGame == nullptr)
			return vec2(0.0f, 0.0f);

		OutMapWidth = pGame->m_Width * 32.0f;
		OutMapHeight = pGame->m_Height * 32.0f;
		vec2 Camera(OutMapWidth * 0.5f, OutMapHeight * 0.5f);
		if(pMap == nullptr || pGame->m_Width <= 0 || pGame->m_Height <= 0 || pGame->m_Data < 0)
			return Camera;

		const CTile *pTiles = static_cast<const CTile *>(pMap->GetData(pGame->m_Data));
		const int DataSize = pMap->GetDataSize(pGame->m_Data);
		const size_t Need = (size_t)pGame->m_Width * pGame->m_Height * sizeof(CTile);
		if(pTiles == nullptr || DataSize < 0 || (size_t)DataSize < Need)
		{
			pMap->UnloadData(pGame->m_Data);
			return Camera;
		}

		std::vector<std::pair<int, int>> Spawns;
		std::vector<std::pair<int, int>> TeamSpawns;
		int MinX = pGame->m_Width;
		int MinY = pGame->m_Height;
		int MaxX = -1;
		int MaxY = -1;
		for(int y = 0; y < pGame->m_Height; ++y)
		{
			for(int x = 0; x < pGame->m_Width; ++x)
			{
				const CTile &Tile = pTiles[(size_t)y * pGame->m_Width + x];
				if(Tile.m_Index >= ENTITY_OFFSET)
				{
					const int Entity = Tile.m_Index - ENTITY_OFFSET;
					if(Entity == ENTITY_SPAWN)
						Spawns.emplace_back(x, y);
					else if(Entity == ENTITY_SPAWN_RED || Entity == ENTITY_SPAWN_BLUE)
						TeamSpawns.emplace_back(x, y);
				}
				if(Tile.m_Index != 0)
				{
					MinX = std::min(MinX, x);
					MinY = std::min(MinY, y);
					MaxX = std::max(MaxX, x);
					MaxY = std::max(MaxY, y);
				}
			}
		}
		pMap->UnloadData(pGame->m_Data);

		const std::vector<std::pair<int, int>> &PickFrom = !Spawns.empty() ? Spawns : TeamSpawns;
		if(!PickFrom.empty())
		{
			const std::pair<int, int> Spawn = PickFrom[secure_rand_below((int)PickFrom.size())];
			Camera = vec2(Spawn.first * 32.0f + 16.0f, Spawn.second * 32.0f + 16.0f);
		}
		else if(MaxX >= MinX && MaxY >= MinY)
		{
			Camera = vec2((MinX + MaxX + 1) * 16.0f, (MinY + MaxY + 1) * 16.0f);
		}
		return Camera;
	}

	std::string ExtractLowerPrefixKey(const char *pFilename, bool StripHashSuffix)
	{
		if(!pFilename || !str_endswith_nocase(pFilename, ".map"))
			return {};
		const int Len = str_length(pFilename);
		if(Len <= 4)
			return {};
		std::string Base(pFilename, Len - 4);
		if(StripHashSuffix)
		{
			// downloadedmaps entries look like "<mapname>_<64-char-sha256>.map" or "<mapname>_<8-char-crc>.map"
			const size_t Underscore = Base.rfind('_');
			if(Underscore != std::string::npos)
			{
				const size_t SuffixLen = Base.size() - Underscore - 1;
				if(SuffixLen == 8 || SuffixLen == 64)
				{
					bool AllHex = true;
					for(size_t i = Underscore + 1; i < Base.size(); ++i)
					{
						const unsigned char c = static_cast<unsigned char>(Base[i]);
						if(!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))
						{
							AllHex = false;
							break;
						}
					}
					if(AllHex)
						Base.resize(Underscore);
				}
			}
		}
		char aLower[MAX_MAP_LENGTH];
		str_utf8_tolower(Base.c_str(), aLower, sizeof(aLower));
		return aLower;
	}
}

struct SDownloadedMapsIndex
{
	std::unordered_map<std::string, std::string> m_ByLowerName;
	bool m_Ready = false;
};

struct SAsyncUploadState
{
	CMapImages::SPreparedMapImages m_Prepared;
	int m_NextIndex = 0;
	vec2 m_InitialCamera{};
	float m_MapWidth = 0.0f;
	float m_MapHeight = 0.0f;
};

class CDownloadedMapsIndexJob : public IJob
{
	IStorage *m_pStorage;
	const char *m_pFolder;
	bool m_StripHashSuffix;

	struct SScanCtx
	{
		CDownloadedMapsIndexJob *m_pSelf;
		std::unordered_map<std::string, std::string> *m_pOut;
		const char *m_pFolder;
		bool m_StripHash;
	};

	static int ScanCallback(const char *pName, int IsDir, int DirType, void *pUser)
	{
		auto *pCtx = static_cast<SScanCtx *>(pUser);
		if(pCtx->m_pSelf->m_AbortFlag.load(std::memory_order_relaxed))
			return 1;
		if(IsDir || !pName || !str_endswith_nocase(pName, ".map"))
			return 0;
		std::string Key = ExtractLowerPrefixKey(pName, pCtx->m_StripHash);
		if(Key.empty())
			return 0;
		if(pCtx->m_pOut->find(Key) == pCtx->m_pOut->end())
		{
			char aRel[IO_MAX_PATH_LENGTH];
			str_format(aRel, sizeof(aRel), "%s/%s", pCtx->m_pFolder, pName);
			pCtx->m_pOut->emplace(std::move(Key), aRel);
		}
		return 0;
	}

	void Run() override
	{
		if(!m_pStorage || m_AbortFlag.load(std::memory_order_relaxed))
			return;
		{
			SScanCtx Ctx{this, &m_Entries, "downloadedmaps/previews", false};
			m_pStorage->ListDirectory(IStorage::TYPE_SAVE, "downloadedmaps/previews", ScanCallback, &Ctx);
		}
		if(m_AbortFlag.load(std::memory_order_relaxed))
			return;
		{
			SScanCtx Ctx{this, &m_Entries, m_pFolder, m_StripHashSuffix};
			m_pStorage->ListDirectory(IStorage::TYPE_SAVE, m_pFolder, ScanCallback, &Ctx);
		}
	}

public:
	std::atomic<bool> m_AbortFlag{false};
	std::unordered_map<std::string, std::string> m_Entries;

	explicit CDownloadedMapsIndexJob(IStorage *pStorage) :
		m_pStorage(pStorage),
		m_pFolder("downloadedmaps"),
		m_StripHashSuffix(true)
	{
		Abortable(true);
	}

	void RequestAbort()
	{
		m_AbortFlag.store(true, std::memory_order_relaxed);
		Abort();
	}
};

class CMapPreviewLoadJob : public IJob
{
	std::string m_MapName;
	std::string m_MapPath;
	int m_StorageType;
	IStorage *m_pStorage;
	IGraphics *m_pGraphics;
	bool m_IsSixup;
	int m_TextureLoadFlags;
	bool m_HasTextureArrays;
	bool m_ComputeSpawnCamera;

	void Run() override
	{
		if(m_AbortFlag.load(std::memory_order_relaxed) || !m_pStorage || !m_pGraphics)
			return;

		m_pMap = CreateMap();
		if(!m_pMap || !m_pMap->Load(m_MapName.c_str(), m_pStorage, m_MapPath.c_str(), m_StorageType))
		{
			m_pMap.reset();
			return;
		}
		if(m_AbortFlag.load(std::memory_order_relaxed))
		{
			m_pMap->Unload();
			m_pMap.reset();
			return;
		}

		m_pLayers = std::make_unique<CLayers>();
		m_pLayers->Init(m_pMap.get(), false, true);
		if(m_AbortFlag.load(std::memory_order_relaxed))
		{
			m_pLayers->Unload();
			m_pLayers.reset();
			m_pMap->Unload();
			m_pMap.reset();
			return;
		}

		m_InitialCamera = ComputeInitialCameraForMap(m_pMap.get(), m_pLayers.get(), m_MapWidth, m_MapHeight);
		if(!m_ComputeSpawnCamera)
			m_InitialCamera = vec2(m_MapWidth * 0.5f, m_MapHeight * 0.5f);

		if(m_AbortFlag.load(std::memory_order_relaxed))
		{
			m_pLayers->Unload();
			m_pLayers.reset();
			m_pMap->Unload();
			m_pMap.reset();
			return;
		}

		CMapImages::PrepareImagesCpu(m_pGraphics, m_pStorage, m_pLayers.get(), m_pMap.get(), m_IsSixup, m_TextureLoadFlags, m_HasTextureArrays, m_PreparedImages, &m_AbortFlag);
		if(m_AbortFlag.load(std::memory_order_relaxed))
		{
			m_PreparedImages.Free();
			m_pLayers->Unload();
			m_pLayers.reset();
			m_pMap->Unload();
			m_pMap.reset();
			return;
		}

		m_Success = true;
	}

public:
	std::atomic<bool> m_AbortFlag{false};
	std::unique_ptr<IMap> m_pMap;
	std::unique_ptr<CLayers> m_pLayers;
	CMapImages::SPreparedMapImages m_PreparedImages;
	vec2 m_InitialCamera{};
	float m_MapWidth = 0.0f;
	float m_MapHeight = 0.0f;
	bool m_Success = false;

	CMapPreviewLoadJob(const char *pMapName, const char *pMapPath, int StorageType, IStorage *pStorage, IGraphics *pGraphics, bool IsSixup, int TextureLoadFlags, bool HasTextureArrays, bool ComputeSpawnCamera) :
		m_MapName(pMapName ? pMapName : ""),
		m_MapPath(pMapPath ? pMapPath : ""),
		m_StorageType(StorageType),
		m_pStorage(pStorage),
		m_pGraphics(pGraphics),
		m_IsSixup(IsSixup),
		m_TextureLoadFlags(TextureLoadFlags),
		m_HasTextureArrays(HasTextureArrays),
		m_ComputeSpawnCamera(ComputeSpawnCamera)
	{
		Abortable(true);
	}

	~CMapPreviewLoadJob() override
	{
		m_PreparedImages.Free();
		if(m_pLayers)
			m_pLayers->Unload();
		m_pLayers.reset();
		if(m_pMap)
			m_pMap->Unload();
		m_pMap.reset();
	}

	void RequestAbort()
	{
		m_AbortFlag.store(true, std::memory_order_relaxed);
		Abort();
	}
};

struct SPreviewSlot
{
	CMapImages m_Images;
	CMapRenderer m_Renderer;
	std::unique_ptr<IMap> m_pMap;
	std::unique_ptr<CLayers> m_pLayers;
	std::unique_ptr<CEnvelopeState> m_pEnvelope;
	char m_aKey[MAX_MAP_LENGTH + SHA256_MAXSTRSIZE]{};
	char m_aMapName[MAX_MAP_LENGTH]{};
	char m_aMapPath[IO_MAX_PATH_LENGTH]{};
	vec2 m_Camera{};
	float m_Zoom = 2.0f;
	float m_MapWidth = 0.0f;
	float m_MapHeight = 0.0f;

	~SPreviewSlot()
	{
		m_Renderer.Clear();
		m_pEnvelope.reset();
		if(m_pLayers)
			m_pLayers->Unload();
		m_pLayers.reset();
		if(m_pMap)
			m_pMap->Unload();
		m_pMap.reset();
	}
};

struct SPreviewCache
{
	std::vector<std::unique_ptr<SPreviewSlot>> m_vpSlots;
};

struct SMapDifficulty
{
	std::string m_Name;
	char m_aType[32]{};
	int m_Stars = 0;
	int m_Points = -1;
	int m_VoteStars = -1;
	std::string m_Mapper;
	std::string m_ThumbnailSlug;
};

namespace
{
	using TMapCatalog = std::unordered_map<std::string, SMapDifficulty>;

	bool ParseMapCatalog(const char *pJsonData, unsigned Length, TMapCatalog &Entries);

	std::string MapCatalogCachePath(IStorage *pStorage)
	{
		char aPath[IO_MAX_PATH_LENGTH];
		pStorage->GetCompletePath(IStorage::TYPE_SAVE, MAPINFO_CACHE_PATH, aPath, sizeof(aPath));
		return aPath;
	}

	class CMapCatalogJob : public IJob
	{
		std::string m_Path;
		std::shared_ptr<const char> m_pData;
		unsigned m_Length = 0;

		void Run() override
		{
			if(m_pData)
			{
				if(ParseMapCatalog(m_pData.get(), m_Length, m_Entries) && !m_Path.empty() && State() != STATE_ABORTED)
				{
					if(IOHANDLE File = io_open(m_Path.c_str(), IOFLAG_WRITE))
					{
						io_write(File, m_pData.get(), m_Length);
						io_close(File);
					}
				}
				m_pData.reset();
				return;
			}

			IOHANDLE File = io_open(m_Path.c_str(), IOFLAG_READ);
			if(!File)
				return;
			const int64_t Length = io_length(File);
			if(Length > 0 && Length <= MAX_MAPINFO_BYTES)
			{
				const unsigned Size = static_cast<unsigned>(Length);
				std::vector<char> vData(Size);
				const bool Read = io_read(File, vData.data(), Size) == Size;
				io_close(File);
				if(Read && State() != STATE_ABORTED)
					ParseMapCatalog(vData.data(), Size, m_Entries);
			}
			else
				io_close(File);
		}

	public:
		TMapCatalog m_Entries;

		explicit CMapCatalogJob(std::string Path, std::shared_ptr<const char> pData = {}, unsigned Length = 0) :
			m_Path(std::move(Path)),
			m_pData(std::move(pData)),
			m_Length(Length)
		{
			Abortable(true);
		}
	};
}

struct SMapDatabase
{
	TMapCatalog m_Entries;
	TMapCatalog m_CachedEntries;
	std::shared_ptr<CMapCatalogJob> m_pCacheJob;
	std::shared_ptr<CMapCatalogJob> m_pHttpJob;

	const SMapDifficulty *Find(const char *pName) const
	{
		char aKey[MAX_MAP_LENGTH];
		str_utf8_tolower(pName, aKey, sizeof(aKey));
		const std::string Key(aKey);
		const auto It = m_Entries.find(Key);
		if(It != m_Entries.end())
			return &It->second;
		const auto Cached = m_CachedEntries.find(Key);
		return Cached != m_CachedEntries.end() ? &Cached->second : nullptr;
	}

	~SMapDatabase()
	{
		if(m_pCacheJob)
			m_pCacheJob->Abort();
		if(m_pHttpJob)
			m_pHttpJob->Abort();
	}
};

CServerMapPreview::CServerMapPreview() = default;

CServerMapPreview::~CServerMapPreview() = default;

void CServerMapPreview::OnInterfacesInit(CGameClient *pClient)
{
	CComponentInterfaces::OnInterfacesInit(pClient);
	m_pMapDatabase = std::make_unique<SMapDatabase>();
	m_pCache = std::make_unique<SPreviewCache>();
	m_pDownloadedIndex = std::make_unique<SDownloadedMapsIndex>();
}

void CServerMapPreview::Shutdown()
{
	AbortDownload();
	AbortAsyncLoad();
	if(m_pIndexJob)
	{
		m_pIndexJob->RequestAbort();
		m_pIndexJob.reset();
	}
	m_pDownloadedIndex.reset();
	if(m_pMapInfoRequest)
	{
		m_pMapInfoRequest->Abort();
		m_pMapInfoRequest.reset();
	}
	m_pMapDatabase.reset();
	UnloadMap();
	if(m_pCache)
	{
		for(auto &pSlot : m_pCache->m_vpSlots)
			pSlot->m_Images.Unload();
		m_pCache.reset();
	}
}

void CServerMapPreview::Open()
{
	m_Expanded = true;
}

void CServerMapPreview::Collapse()
{
	m_Expanded = false;
	m_OpenAt = -1.0f;
	m_aPendingAddress[0] = '\0';
}

void CServerMapPreview::ScheduleOpen()
{
	m_OpenAt = Client()->GlobalTime() + CUi::ms_DoubleClickTime;
}

void CServerMapPreview::CancelScheduledOpen()
{
	m_OpenAt = -1.0f;
	m_aPendingAddress[0] = '\0';
}

void CServerMapPreview::SwitchTo(const char *pAddress)
{
	if(pAddress == nullptr || pAddress[0] == '\0')
		return;

	if(str_comp(m_aShownAddress, pAddress) == 0)
	{
		m_aPendingAddress[0] = '\0';
		if(m_Expanded || m_Expand > 0.001f)
			Open();
		else
			ScheduleOpen();
		return;
	}

	if(m_Expanded || m_Expand > 0.001f || m_aPendingAddress[0] != '\0')
	{
		m_Expanded = false;
		str_copy(m_aPendingAddress, pAddress);
		m_OpenAt = Client()->GlobalTime() + CUi::ms_DoubleClickTime;
		return;
	}

	str_copy(m_aShownAddress, pAddress);
	m_aPendingAddress[0] = '\0';
	ScheduleOpen();
}

bool CServerMapPreview::ShowsAddress(const char *pAddress) const
{
	return pAddress != nullptr && m_aShownAddress[0] != '\0' && str_comp(m_aShownAddress, pAddress) == 0;
}

bool CServerMapPreview::TakeReveal()
{
	const bool Reveal = m_Reveal;
	m_Reveal = false;
	return Reveal;
}

void CServerMapPreview::TickCatalog()
{
	EnsureMapDatabase(true);
	PollMapDatabase();
}

bool CServerMapPreview::LookupCatalog(const char *pName, SMapCatalogInfo &Out) const
{
	if(pName == nullptr || pName[0] == '\0' || m_pMapDatabase == nullptr)
		return false;
	const SMapDifficulty *pEntry = m_pMapDatabase->Find(pName);
	if(pEntry == nullptr)
		return false;
	Out.m_Name = pEntry->m_Name;
	Out.m_Type = pEntry->m_aType;
	Out.m_Stars = pEntry->m_Stars;
	Out.m_Points = pEntry->m_Points;
	Out.m_Mapper = pEntry->m_Mapper;
	return true;
}

ColorRGBA CServerMapPreview::GetCategoryColor(const char *pCategory)
{
	return CategoryColor(pCategory);
}

void CServerMapPreview::Tick()
{
	const float Now = Client()->LocalTime();
	float Dt = 0.0f;
	if(m_HasExpandTime)
		Dt = std::clamp(Now - m_LastExpandTime, 0.0f, 0.05f);
	m_HasExpandTime = true;
	m_LastExpandTime = Now;

	const float Target = m_Expanded ? 1.0f : 0.0f;
	if(m_Expand < Target)
		m_Expand = std::min(Target, m_Expand + Dt / EXPAND_SECONDS);
	else if(m_Expand > Target)
		m_Expand = std::max(Target, m_Expand - Dt / EXPAND_SECONDS);

	const bool Closed = !m_Expanded && m_Expand <= 0.0f;
	if(Closed && m_OpenAt >= 0.0f && Client()->GlobalTime() >= m_OpenAt)
	{
		if(m_aPendingAddress[0] != '\0')
		{
			str_copy(m_aShownAddress, m_aPendingAddress);
			m_aPendingAddress[0] = '\0';
			AbortDownload();
			ParkSlot();
			m_State = EState::EMPTY;
			m_aKey[0] = '\0';
		}
		m_OpenAt = -1.0f;
		m_Reveal = true;
		Open();
		m_Expand = std::max(m_Expand, std::min(1.0f, std::max(Dt, 0.001f) / EXPAND_SECONDS));
	}

	const bool Settled = m_Expanded && m_Expand >= 1.0f;
	m_LoadArmed = Settled && m_SettledFrame;
	m_SettledFrame = Settled;

	EnsureMapDatabase(true);
	PollMapDatabase();
	EnsureDownloadedMapsIndex();
	PollDownloadedMapsIndex();
	PollDownload();
	PollAsyncLoad();
}

float CServerMapPreview::RowHeight() const
{
	const float Smooth = m_Expand * m_Expand * (3.0f - 2.0f * m_Expand);
	return m_PreviewHeight * Smooth;
}

void CServerMapPreview::Clear()
{
	m_OpenAt = -1.0f;
	m_Reveal = false;
	m_aPendingAddress[0] = '\0';
	m_aShownAddress[0] = '\0';
	m_Expanded = false;
	m_Expand = 0.0f;
	m_SettledFrame = false;
	m_LoadArmed = false;
	m_PendingDownloadAt = -1.0f;
	m_PendingHasLocal = false;
	m_TriedNameFallback = false;
	m_aPendingLocalPath[0] = '\0';
	m_aPendingDownloadKey[0] = '\0';
	m_aPendingDownloadMap[0] = '\0';
	if(m_State == EState::EMPTY && m_pDownload == nullptr && m_pLoadJob == nullptr && m_pUploadState == nullptr && m_pSlot == nullptr)
		return;

	AbortDownload();
	AbortAsyncLoad();
	ParkSlot();
	m_State = EState::EMPTY;
	m_aKey[0] = '\0';
	m_aMapName[0] = '\0';
	m_aMapPath[0] = '\0';
	m_Camera = vec2(0.0f, 0.0f);
	m_Zoom = ZOOM_MAX;
	m_MapWidth = 0.0f;
	m_MapHeight = 0.0f;
}

void CServerMapPreview::UnloadMap()
{
	if(m_pSlot && GameClient() != nullptr)
		m_pSlot->m_Images.Unload();
	m_pSlot.reset();
}

void CServerMapPreview::ParkSlot()
{
	if(m_pSlot == nullptr)
		return;
	if(m_State != EState::READY || m_pSlot->m_aKey[0] == '\0')
	{
		UnloadMap();
		return;
	}

	m_pSlot->m_Camera = m_Camera;
	m_pSlot->m_Zoom = m_Zoom;
	m_pSlot->m_MapWidth = m_MapWidth;
	m_pSlot->m_MapHeight = m_MapHeight;
	str_copy(m_pSlot->m_aMapName, m_aMapName);
	str_copy(m_pSlot->m_aMapPath, m_aMapPath);

	if(m_pCache == nullptr)
		m_pCache = std::make_unique<SPreviewCache>();
	for(auto It = m_pCache->m_vpSlots.begin(); It != m_pCache->m_vpSlots.end(); ++It)
	{
		if(str_comp((*It)->m_aKey, m_pSlot->m_aKey) == 0)
		{
			if(GameClient() != nullptr)
				(*It)->m_Images.Unload();
			m_pCache->m_vpSlots.erase(It);
			break;
		}
	}
	m_pCache->m_vpSlots.push_back(std::move(m_pSlot));
	while((int)m_pCache->m_vpSlots.size() > MAX_CACHED_MAPS)
	{
		if(GameClient() != nullptr)
			m_pCache->m_vpSlots.front()->m_Images.Unload();
		m_pCache->m_vpSlots.erase(m_pCache->m_vpSlots.begin());
	}
}

bool CServerMapPreview::TakeCached(const char *pKey)
{
	if(pKey == nullptr || pKey[0] == '\0' || m_pCache == nullptr)
		return false;

	std::unique_ptr<SPreviewSlot> pTaken;
	for(auto It = m_pCache->m_vpSlots.begin(); It != m_pCache->m_vpSlots.end(); ++It)
	{
		if(str_comp((*It)->m_aKey, pKey) != 0)
			continue;
		pTaken = std::move(*It);
		m_pCache->m_vpSlots.erase(It);
		break;
	}
	if(pTaken == nullptr)
		return false;

	ParkSlot();
	m_pSlot = std::move(pTaken);
	m_State = EState::READY;
	str_copy(m_aKey, m_pSlot->m_aKey);
	str_copy(m_aMapName, m_pSlot->m_aMapName);
	str_copy(m_aMapPath, m_pSlot->m_aMapPath);
	m_Camera = m_pSlot->m_Camera;
	m_Zoom = m_pSlot->m_Zoom;
	m_MapWidth = m_pSlot->m_MapWidth;
	m_MapHeight = m_pSlot->m_MapHeight;
	return true;
}

bool CServerMapPreview::HasMap(const CServerInfo *pInfo) const
{
	if(pInfo == nullptr)
		return false;
	char aKey[sizeof(m_aKey)];
	FormatKey(aKey, sizeof(aKey), pInfo);
	if(m_State == EState::READY && str_comp(aKey, m_aKey) == 0)
		return true;
	if(m_pCache == nullptr)
		return false;
	for(const auto &pSlot : m_pCache->m_vpSlots)
	{
		if(str_comp(pSlot->m_aKey, aKey) == 0)
			return true;
	}
	return false;
}

void CServerMapPreview::AbortDownload()
{
	if(m_pDownload)
	{
		m_pDownload->Abort();
		m_pDownload.reset();
	}
	m_DownloadIsPreviewFile = false;
}

void CServerMapPreview::AbortAsyncLoad()
{
	if(m_pLoadJob)
	{
		m_pLoadJob->RequestAbort();
		m_pLoadJob.reset();
	}
	if(m_pUploadState)
	{
		m_pUploadState->m_Prepared.Free();
		m_pUploadState.reset();
		UnloadMap();
	}
}

void CServerMapPreview::EnsureDownloadedMapsIndex()
{
	if(m_DownloadedIndexStarted || !m_pDownloadedIndex || !Engine() || !Storage())
		return;
	m_DownloadedIndexStarted = true;
	m_pIndexJob = std::make_shared<CDownloadedMapsIndexJob>(Storage());
	Engine()->AddJob(m_pIndexJob);
}

void CServerMapPreview::PollDownloadedMapsIndex()
{
	if(!m_pIndexJob || !m_pIndexJob->Done() || !m_pDownloadedIndex)
		return;
	if(m_pIndexJob->State() == IJob::STATE_DONE && !m_pIndexJob->m_AbortFlag.load(std::memory_order_relaxed))
	{
		for(auto &Entry : m_pIndexJob->m_Entries)
			m_pDownloadedIndex->m_ByLowerName.emplace(Entry.first, std::move(Entry.second));
		m_pDownloadedIndex->m_Ready = true;
	}
	m_pIndexJob.reset();
}

void CServerMapPreview::IndexDownloadedMap(const char *pMapName, const char *pRelPath)
{
	if(!m_pDownloadedIndex || !pMapName || pMapName[0] == '\0' || !pRelPath || pRelPath[0] == '\0')
		return;
	char aLower[MAX_MAP_LENGTH];
	str_utf8_tolower(pMapName, aLower, sizeof(aLower));
	m_pDownloadedIndex->m_ByLowerName[aLower] = pRelPath;
}

void CServerMapPreview::StartAsyncLoad(const char *pMapName, const char *pMapPath, int StorageType)
{
	AbortAsyncLoad();
	ParkSlot();
	if(!Engine() || !Storage() || !Graphics() || !pMapName || !pMapPath || pMapPath[0] == '\0')
	{
		m_State = EState::FAILED;
		return;
	}

	m_pLoadJob = std::make_shared<CMapPreviewLoadJob>(
		pMapName,
		pMapPath,
		StorageType,
		Storage(),
		Graphics(),
		Client()->IsSixup(),
		Graphics()->TextureLoadFlags(),
		Graphics()->HasTextureArraysSupport(),
		m_aKey[0] != '\0');
	Engine()->AddJob(m_pLoadJob);
	m_State = EState::LOADING_CPU;
}

void CServerMapPreview::PollAsyncLoad()
{
	if(m_State == EState::LOADING_CPU)
	{
		if(!m_pLoadJob || !m_pLoadJob->Done())
			return;

		std::shared_ptr<CMapPreviewLoadJob> pJob = std::move(m_pLoadJob);
		if(!pJob->m_Success || pJob->State() != IJob::STATE_DONE || !pJob->m_pMap || !pJob->m_pLayers)
		{
			m_State = EState::FAILED;
			return;
		}

		m_pSlot = std::make_unique<SPreviewSlot>();
		m_pSlot->m_Images.OnInterfacesInit(GameClient());
		m_pSlot->m_Images.SetTextureScale(g_Config.m_ClTextEntitiesSize);
		str_copy(m_pSlot->m_aKey, m_aKey);
		str_copy(m_pSlot->m_aMapName, m_aMapName);
		str_copy(m_pSlot->m_aMapPath, m_aMapPath);
		m_pSlot->m_pMap = std::move(pJob->m_pMap);
		m_pSlot->m_pLayers = std::move(pJob->m_pLayers);

		m_pUploadState = std::make_unique<SAsyncUploadState>();
		m_pUploadState->m_Prepared = std::move(pJob->m_PreparedImages);
		m_pUploadState->m_NextIndex = 0;
		m_pUploadState->m_InitialCamera = pJob->m_InitialCamera;
		m_pUploadState->m_MapWidth = pJob->m_MapWidth;
		m_pUploadState->m_MapHeight = pJob->m_MapHeight;

		m_pSlot->m_Images.BeginPreparedUpload(m_pUploadState->m_Prepared.m_Count);
		m_State = EState::UPLOADING_GPU;
	}

	if(m_State == EState::UPLOADING_GPU)
	{
		if(!m_pSlot || !m_pUploadState)
		{
			AbortAsyncLoad();
			m_State = EState::FAILED;
			return;
		}

		const bool Done = m_pSlot->m_Images.UploadPreparedStep(
			m_pUploadState->m_Prepared,
			m_pUploadState->m_NextIndex,
			PREVIEW_UPLOAD_BUDGET_US);
		if(!Done)
			return;

		m_MapWidth = m_pUploadState->m_MapWidth;
		m_MapHeight = m_pUploadState->m_MapHeight;
		m_Camera = m_pUploadState->m_InitialCamera;
		m_Zoom = ZOOM_MAX;
		m_pUploadState->m_Prepared.Free();
		m_pUploadState.reset();

		m_pSlot->m_pEnvelope = std::make_unique<CEnvelopeState>(m_pSlot->m_pMap.get(), false);
		m_pSlot->m_pEnvelope->OnInterfacesInit(GameClient());
		m_pSlot->m_Renderer.OnInit(Graphics(), TextRender(), GameClient()->RenderMap());
		m_pSlot->m_Renderer.Load(ERenderType::RENDERTYPE_FULL_DESIGN, m_pSlot->m_pLayers.get(), &m_pSlot->m_Images, m_pSlot->m_pEnvelope.get(), std::nullopt);
		m_pSlot->m_Camera = m_Camera;
		m_pSlot->m_Zoom = m_Zoom;
		m_pSlot->m_MapWidth = m_MapWidth;
		m_pSlot->m_MapHeight = m_MapHeight;
		m_State = EState::READY;
	}
}

void CServerMapPreview::FormatKey(char *pKey, int KeySize, const CServerInfo *pInfo)
{
	if(pInfo->m_HasMapSha256)
	{
		char aSha256[SHA256_MAXSTRSIZE];
		sha256_str(pInfo->m_MapSha256, aSha256, sizeof(aSha256));
		str_format(pKey, KeySize, "%s\n%s", pInfo->m_aMap, aSha256);
	}
	else
	{
		str_format(pKey, KeySize, "%s\n%08x", pInfo->m_aMap, (unsigned)pInfo->m_MapCrc);
	}
}

int CServerMapPreview::FindLocalMap(const CServerInfo *pInfo)
{
	if(pInfo->m_HasMapSha256)
	{
		char aSha256[SHA256_MAXSTRSIZE];
		sha256_str(pInfo->m_MapSha256, aSha256, sizeof(aSha256));
		str_format(m_aMapPath, sizeof(m_aMapPath), "downloadedmaps/%s_%s.map", pInfo->m_aMap, aSha256);
		if(BestClient::IsSafeCachePath(Storage(), IStorage::TYPE_SAVE, m_aMapPath, false))
			return IStorage::TYPE_SAVE;
	}

	str_format(m_aMapPath, sizeof(m_aMapPath), "maps/%s.map", pInfo->m_aMap);
	for(int Type = 0; Type < Storage()->NumPaths(); ++Type)
	{
		if(BestClient::IsSafeCachePath(Storage(), Type, m_aMapPath, false))
			return Type;
	}
	return -1;
}

bool CServerMapPreview::BuildUrl(char *pUrl, int UrlSize, const CServerInfo *pInfo) const
{
	if(!pInfo->m_HasMapSha256 || str_has_cc(g_Config.m_ClMapDownloadUrl) || !str_startswith(g_Config.m_ClMapDownloadUrl, "https://"))
		return false;

	char aSha256[SHA256_MAXSTRSIZE];
	sha256_str(pInfo->m_MapSha256, aSha256, sizeof(aSha256));
	char aFilename[IO_MAX_PATH_LENGTH];
	str_format(aFilename, sizeof(aFilename), "%s_%s.map", pInfo->m_aMap, aSha256);
	char aEscaped[3 * (MAX_MAP_LENGTH + SHA256_MAXSTRSIZE + 5)];
	EscapeUrl(aEscaped, aFilename);

	char aBase[128];
	str_copy(aBase, g_Config.m_ClMapDownloadUrl);
	int Length = str_length(aBase);
	while(Length > 0 && aBase[Length - 1] == '/')
	{
		aBase[Length - 1] = '\0';
		--Length;
	}
	if(Length + 1 + str_length(aEscaped) >= UrlSize)
		return false;
	str_format(pUrl, UrlSize, "%s/%s", aBase, aEscaped);
	return str_startswith(pUrl, "https://") != nullptr;
}

bool CServerMapPreview::StartDownload(const CServerInfo *pInfo)
{
	char aUrl[256];
	if(!BuildUrl(aUrl, sizeof(aUrl), pInfo))
		return false;

	char aSha256[SHA256_MAXSTRSIZE];
	sha256_str(pInfo->m_MapSha256, aSha256, sizeof(aSha256));
	Storage()->CreateFolder("downloadedmaps", IStorage::TYPE_SAVE);
	str_format(m_aMapPath, sizeof(m_aMapPath), "downloadedmaps/%s_%s.map", pInfo->m_aMap, aSha256);

	if(!BestClient::IsSafeCachePath(Storage(), IStorage::TYPE_SAVE, m_aMapPath, true))
		return false;
	const int64_t MaxSize = pInfo->m_MapSize > 0 ? std::min<int64_t>(pInfo->m_MapSize, MAX_MAP_BYTES) : MAX_MAP_BYTES;
	m_DownloadIsPreviewFile = false;
	m_pDownload = HttpGetFile(aUrl, Storage(), m_aMapPath, IStorage::TYPE_SAVE);
	m_pDownload->Timeout(CTimeout{g_Config.m_ClMapDownloadConnectTimeoutMs, 0, g_Config.m_ClMapDownloadLowSpeedLimit, g_Config.m_ClMapDownloadLowSpeedTime});
	m_pDownload->MaxResponseSize(MaxSize);
	m_pDownload->FollowRedirects(false);
	m_pDownload->ExpectSha256(pInfo->m_MapSha256);
	m_pDownload->SkipByFileTime(false);
	m_pDownload->LogProgress(HTTPLOG::NONE);
	Http()->Run(m_pDownload);
	return true;
}

bool CServerMapPreview::FindLocalMapByName(const char *pMapName)
{
	if(!IsSafeMapName(pMapName))
		return false;

	const char *pCanonical = pMapName;
	if(m_pMapDatabase != nullptr)
	{
		if(const SMapDifficulty *pEntry = m_pMapDatabase->Find(pMapName))
		{
			if(!pEntry->m_Name.empty() && IsSafeMapName(pEntry->m_Name.c_str()))
				pCanonical = pEntry->m_Name.c_str();
		}
	}

	const auto CheckName = [&](const char *pCandidate) {
		if(!IsSafeMapName(pCandidate))
			return false;

		str_format(m_aMapPath, sizeof(m_aMapPath), "maps/%s.map", pCandidate);
		if(Storage()->FileExists(m_aMapPath, IStorage::TYPE_ALL))
			return true;

		char aSanitized[MAX_MAP_LENGTH];
		str_copy(aSanitized, pCandidate, sizeof(aSanitized));
		str_sanitize_filename(aSanitized);

		str_format(m_aMapPath, sizeof(m_aMapPath), "downloadedmaps/previews/%s.map", aSanitized);
		if(Storage()->FileExists(m_aMapPath, IStorage::TYPE_SAVE))
			return true;

		if(m_pDownloadedIndex)
		{
			char aLowerRaw[MAX_MAP_LENGTH];
			str_utf8_tolower(pCandidate, aLowerRaw, sizeof(aLowerRaw));
			auto It = m_pDownloadedIndex->m_ByLowerName.find(aLowerRaw);
			if(It != m_pDownloadedIndex->m_ByLowerName.end())
			{
				str_copy(m_aMapPath, It->second.c_str(), sizeof(m_aMapPath));
				return true;
			}
			char aLowerSan[MAX_MAP_LENGTH];
			str_utf8_tolower(aSanitized, aLowerSan, sizeof(aLowerSan));
			It = m_pDownloadedIndex->m_ByLowerName.find(aLowerSan);
			if(It != m_pDownloadedIndex->m_ByLowerName.end())
			{
				str_copy(m_aMapPath, It->second.c_str(), sizeof(m_aMapPath));
				return true;
			}
		}
		return false;
	};

	if(str_comp(pCanonical, pMapName) != 0 && CheckName(pCanonical))
		return true;
	return CheckName(pMapName);
}

bool CServerMapPreview::StartDownloadByName(const char *pMapName)
{
	if(!IsSafeMapName(pMapName))
		return false;

	const char *pDownloadName = pMapName;
	if(m_pMapDatabase != nullptr)
	{
		if(const SMapDifficulty *pEntry = m_pMapDatabase->Find(pMapName))
		{
			if(!pEntry->m_Name.empty() && IsSafeMapName(pEntry->m_Name.c_str()))
				pDownloadName = pEntry->m_Name.c_str();
		}
	}

	char aFilename[IO_MAX_PATH_LENGTH];
	str_format(aFilename, sizeof(aFilename), "%s.map", pDownloadName);
	char aEscaped[256];
	EscapeUrl(aEscaped, aFilename);

	// DDNet's official unhashed .map endpoint (used by https://ddnet.org/mappreview/)
	static constexpr const char *MAPPREVIEW_BASE_URL = "https://ddnet.org/mappreview";
	char aUrl[512];
	str_format(aUrl, sizeof(aUrl), "%s/%s", MAPPREVIEW_BASE_URL, aEscaped);
	if(str_startswith(aUrl, "https://") == nullptr)
		return false;

	char aSanitized[MAX_MAP_LENGTH];
	str_copy(aSanitized, pDownloadName, sizeof(aSanitized));
	str_sanitize_filename(aSanitized);
	Storage()->CreateFolder("downloadedmaps", IStorage::TYPE_SAVE);
	Storage()->CreateFolder("downloadedmaps/previews", IStorage::TYPE_SAVE);
	str_format(m_aMapPath, sizeof(m_aMapPath), "downloadedmaps/previews/%s.map", aSanitized);

	if(!BestClient::IsSafeCachePath(Storage(), IStorage::TYPE_SAVE, m_aMapPath, true))
		return false;

	m_DownloadIsPreviewFile = true;
	m_pDownload = HttpGetFile(aUrl, Storage(), m_aMapPath, IStorage::TYPE_SAVE);
	m_pDownload->Timeout(CTimeout{g_Config.m_ClMapDownloadConnectTimeoutMs, 0, g_Config.m_ClMapDownloadLowSpeedLimit, g_Config.m_ClMapDownloadLowSpeedTime});
	m_pDownload->MaxResponseSize(MAX_MAP_BYTES);
	m_pDownload->FollowRedirects(false);
	m_pDownload->SkipByFileTime(false);
	m_pDownload->FailOnErrorStatus(false);
	m_pDownload->LogProgress(HTTPLOG::NONE);
	Http()->Run(m_pDownload);
	return true;
}

void CServerMapPreview::ResetCamera()
{
	m_Zoom = ZOOM_MAX;
	m_Camera = vec2(m_MapWidth * 0.5f, m_MapHeight * 0.5f);
	CMapItemLayerTilemap *pGame = m_pSlot && m_pSlot->m_pLayers ? m_pSlot->m_pLayers->GameLayer() : nullptr;
	if(pGame == nullptr || pGame->m_Width <= 0 || pGame->m_Height <= 0 || pGame->m_Data < 0)
		return;

	const CTile *pTiles = static_cast<const CTile *>(m_pSlot->m_pMap->GetData(pGame->m_Data));
	const int DataSize = m_pSlot->m_pMap->GetDataSize(pGame->m_Data);
	const size_t Need = (size_t)pGame->m_Width * pGame->m_Height * sizeof(CTile);
	if(pTiles == nullptr || DataSize < 0 || (size_t)DataSize < Need)
	{
		m_pSlot->m_pMap->UnloadData(pGame->m_Data);
		return;
	}

	std::vector<std::pair<int, int>> Spawns;
	std::vector<std::pair<int, int>> TeamSpawns;
	int MinX = pGame->m_Width;
	int MinY = pGame->m_Height;
	int MaxX = -1;
	int MaxY = -1;
	for(int y = 0; y < pGame->m_Height; ++y)
	{
		for(int x = 0; x < pGame->m_Width; ++x)
		{
			const CTile &Tile = pTiles[(size_t)y * pGame->m_Width + x];
			if(Tile.m_Index >= ENTITY_OFFSET)
			{
				const int Entity = Tile.m_Index - ENTITY_OFFSET;
				if(Entity == ENTITY_SPAWN)
					Spawns.emplace_back(x, y);
				else if(Entity == ENTITY_SPAWN_RED || Entity == ENTITY_SPAWN_BLUE)
					TeamSpawns.emplace_back(x, y);
			}
			if(Tile.m_Index != 0)
			{
				MinX = std::min(MinX, x);
				MinY = std::min(MinY, y);
				MaxX = std::max(MaxX, x);
				MaxY = std::max(MaxY, y);
			}
		}
	}
	m_pSlot->m_pMap->UnloadData(pGame->m_Data);

	const std::vector<std::pair<int, int>> &PickFrom = !Spawns.empty() ? Spawns : TeamSpawns;
	if(!PickFrom.empty())
	{
		const std::pair<int, int> Spawn = PickFrom[secure_rand_below((int)PickFrom.size())];
		m_Camera = vec2(Spawn.first * 32.0f + 16.0f, Spawn.second * 32.0f + 16.0f);
	}
	else if(MaxX >= MinX && MaxY >= MinY)
		m_Camera = vec2((MinX + MaxX + 1) * 16.0f, (MinY + MaxY + 1) * 16.0f);
}

void CServerMapPreview::ClampCamera(float Aspect)
{
	if(m_MapWidth <= 0.0f || m_MapHeight <= 0.0f)
		return;

	float ViewW = 0.0f;
	float ViewH = 0.0f;
	Graphics()->CalcScreenParams(Aspect, m_Zoom, &ViewW, &ViewH);
	if(m_MapWidth <= ViewW)
		m_Camera.x = m_MapWidth * 0.5f;
	else
		m_Camera.x = std::clamp(m_Camera.x, 0.0f, m_MapWidth);
	if(m_MapHeight <= ViewH)
		m_Camera.y = m_MapHeight * 0.5f;
	else
		m_Camera.y = std::clamp(m_Camera.y, 0.0f, m_MapHeight);
}

bool CServerMapPreview::LoadLocal(const char *pName, const char *pPath)
{
	Clear();
	str_copy(m_aMapName, pName);
	str_copy(m_aMapPath, pPath);
	if(!LoadMap(IStorage::TYPE_ALL))
		return false;
	m_State = EState::READY;
	return true;
}

void CServerMapPreview::RoundCorners(const CUIRect &Rect, ColorRGBA Surface, float Radius)
{
	DrawOutsideRoundedCorners(Graphics(), Rect.x, Rect.y, Rect.w, Rect.h, Radius, Surface);
}

void CServerMapPreview::RenderLocal(const CUIRect &Rect, vec2 Center, float TileSize)
{
	if(Rect.w <= 0 || Rect.h <= 0 || TileSize <= 0)
		return;
	m_Camera = Center;
	m_Zoom = ZoomForView(Rect.w / Rect.h, Rect.h * 32.0f / TileSize);
	RenderMap(Rect);
}

bool CServerMapPreview::LoadMap(int StorageType)
{
	ParkSlot();
	m_pSlot = std::make_unique<SPreviewSlot>();
	m_pSlot->m_Images.OnInterfacesInit(GameClient());
	m_pSlot->m_Images.SetTextureScale(g_Config.m_ClTextEntitiesSize);
	str_copy(m_pSlot->m_aKey, m_aKey);
	str_copy(m_pSlot->m_aMapName, m_aMapName);
	str_copy(m_pSlot->m_aMapPath, m_aMapPath);

	m_pSlot->m_pMap = CreateMap();
	if(!m_pSlot->m_pMap->Load(m_aMapName, Storage(), m_aMapPath, StorageType))
	{
		UnloadMap();
		return false;
	}

	m_pSlot->m_pLayers = std::make_unique<CLayers>();
	m_pSlot->m_pLayers->Init(m_pSlot->m_pMap.get(), false, true);
	m_pSlot->m_Images.LoadBackground(m_pSlot->m_pLayers.get(), m_pSlot->m_pMap.get());
	m_pSlot->m_pEnvelope = std::make_unique<CEnvelopeState>(m_pSlot->m_pMap.get(), false);
	m_pSlot->m_pEnvelope->OnInterfacesInit(GameClient());
	m_pSlot->m_Renderer.OnInit(Graphics(), TextRender(), GameClient()->RenderMap());
	m_pSlot->m_Renderer.Load(ERenderType::RENDERTYPE_FULL_DESIGN, m_pSlot->m_pLayers.get(), &m_pSlot->m_Images, m_pSlot->m_pEnvelope.get(), std::nullopt);

	m_MapWidth = 0.0f;
	m_MapHeight = 0.0f;
	if(m_pSlot->m_pLayers->GameLayer() != nullptr)
	{
		m_MapWidth = m_pSlot->m_pLayers->GameLayer()->m_Width * 32.0f;
		m_MapHeight = m_pSlot->m_pLayers->GameLayer()->m_Height * 32.0f;
	}
	if(m_aKey[0] != '\0')
		ResetCamera();
	m_pSlot->m_Camera = m_Camera;
	m_pSlot->m_Zoom = m_Zoom;
	m_pSlot->m_MapWidth = m_MapWidth;
	m_pSlot->m_MapHeight = m_MapHeight;
	return true;
}

void CServerMapPreview::PollDownload()
{
	if(m_State != EState::DOWNLOADING || m_pDownload == nullptr || !m_pDownload->Done())
		return;

	const bool Ok = m_pDownload->State() == EHttpState::DONE && m_pDownload->StatusCode() == 200 && BestClient::IsSafeCachePath(Storage(), IStorage::TYPE_SAVE, m_aMapPath, false);
	const bool IsPreviewFile = m_DownloadIsPreviewFile;
	m_DownloadIsPreviewFile = false;
	m_pDownload.reset();
	if(Ok)
	{
		IndexDownloadedMap(m_aMapName, m_aMapPath);
		StartAsyncLoad(m_aMapName, m_aMapPath, IStorage::TYPE_SAVE);
	}
	else
	{
		if(IsPreviewFile && m_aMapPath[0] != '\0')
			Storage()->RemoveFile(m_aMapPath, IStorage::TYPE_SAVE);
		if(!IsPreviewFile && !m_TriedNameFallback && m_aMapName[0] != '\0')
		{
			m_TriedNameFallback = true;
			if(StartDownloadByName(m_aMapName))
			{
				m_State = EState::DOWNLOADING;
				return;
			}
		}
		m_State = EState::FAILED;
	}
}

void CServerMapPreview::MarkUnavailable(const CServerInfo *pInfo)
{
	if(pInfo == nullptr)
		return;

	char aKey[sizeof(m_aKey)];
	FormatKey(aKey, sizeof(aKey), pInfo);
	if(str_comp(aKey, m_aKey) == 0 && m_State != EState::EMPTY)
		return;
	if(str_valid_filename(pInfo->m_aMap) && (pInfo->m_HasMapSha256 || FindLocalMap(pInfo) >= 0))
		return;

	AbortDownload();
	AbortAsyncLoad();
	ParkSlot();
	str_copy(m_aKey, aKey);
	str_copy(m_aMapName, pInfo->m_aMap);
	m_aMapPath[0] = '\0';
	m_State = EState::FAILED;
}

void CServerMapPreview::SetServer(const CServerInfo *pInfo)
{
	m_PendingDownloadAt = -1.0f;
	m_PendingHasLocal = false;
	m_TriedNameFallback = false;
	m_aPendingLocalPath[0] = '\0';
	m_aPendingDownloadKey[0] = '\0';
	m_aPendingDownloadMap[0] = '\0';

	if(pInfo == nullptr || !str_valid_filename(pInfo->m_aMap))
	{
		MarkUnavailable(pInfo);
		return;
	}

	PollAsyncLoad();

	char aKey[sizeof(m_aKey)];
	FormatKey(aKey, sizeof(aKey), pInfo);
	if(str_comp(aKey, m_aKey) == 0)
	{
		if(m_State == EState::DOWNLOADING)
		{
			PollDownload();
			return;
		}
		if(m_State == EState::LOADING_CPU || m_State == EState::UPLOADING_GPU || m_State == EState::READY || m_State == EState::FAILED)
			return;
	}
	if(TakeCached(aKey))
		return;

	AbortDownload();
	AbortAsyncLoad();
	ParkSlot();
	str_copy(m_aKey, aKey);
	str_copy(m_aMapName, pInfo->m_aMap);
	m_Zoom = ZOOM_MAX;

	const int StorageType = FindLocalMap(pInfo);
	if(StorageType >= 0)
	{
		StartAsyncLoad(m_aMapName, m_aMapPath, StorageType);
		return;
	}
	if(pInfo->m_HasMapSha256 && StartDownload(pInfo))
	{
		m_State = EState::DOWNLOADING;
		return;
	}
	m_aMapPath[0] = '\0';
	m_State = EState::FAILED;
}

void CServerMapPreview::SetMapByName(const char *pMapName)
{
	TickCatalog();
	EnsureDownloadedMapsIndex();
	PollDownloadedMapsIndex();
	PollAsyncLoad();

	m_Expanded = false;
	m_Expand = 0.0f;
	m_OpenAt = -1.0f;
	m_aPendingAddress[0] = '\0';
	m_aShownAddress[0] = '\0';

	if(pMapName == nullptr || pMapName[0] == '\0')
	{
		AbortDownload();
		AbortAsyncLoad();
		ParkSlot();
		m_State = EState::EMPTY;
		m_aKey[0] = '\0';
		m_aMapName[0] = '\0';
		m_aMapPath[0] = '\0';
		m_PendingDownloadAt = -1.0f;
		m_PendingHasLocal = false;
		m_aPendingLocalPath[0] = '\0';
		m_aPendingDownloadKey[0] = '\0';
		m_aPendingDownloadMap[0] = '\0';
		return;
	}

	const CServerInfo *pMatchedServer = nullptr;
	if(ServerBrowser() != nullptr)
	{
		for(int i = 0; i < ServerBrowser()->NumServers(); ++i)
		{
			const CServerInfo *pInfo = ServerBrowser()->Get(i);
			if(pInfo != nullptr && str_comp_nocase(pInfo->m_aMap, pMapName) == 0 && pInfo->m_HasMapSha256)
			{
				pMatchedServer = pInfo;
				break;
			}
		}
	}

	char aKey[sizeof(m_aKey)];
	if(pMatchedServer != nullptr)
	{
		FormatKey(aKey, sizeof(aKey), pMatchedServer);
	}
	else
	{
		char aLower[MAX_MAP_LENGTH];
		str_utf8_tolower(pMapName, aLower, sizeof(aLower));
		str_format(aKey, sizeof(aKey), "name\n%s", aLower);
	}

	// Instant LRU cache hit without debounce
	if(str_comp(aKey, m_aKey) == 0)
	{
		if(m_State == EState::DOWNLOADING)
		{
			PollDownload();
			return;
		}
		if(m_State == EState::LOADING_CPU || m_State == EState::UPLOADING_GPU || m_State == EState::READY || m_State == EState::FAILED)
			return;
		if(m_State == EState::EMPTY && m_PendingDownloadAt >= 0.0f && str_comp(m_aPendingDownloadKey, aKey) == 0)
		{
			// Wait for the initial background index of downloadedmaps/ before falling back to HTTP
			if(Client()->GlobalTime() >= m_PendingDownloadAt && m_pIndexJob == nullptr)
			{
				m_PendingDownloadAt = -1.0f;
				m_aPendingDownloadKey[0] = '\0';

				// Re-check local disk/index now that background indexing has completed
				if(!m_PendingHasLocal)
				{
					if(pMatchedServer != nullptr)
					{
						const int StorageType = FindLocalMap(pMatchedServer);
						if(StorageType >= 0)
						{
							m_PendingHasLocal = true;
							m_PendingLocalStorageType = StorageType;
							str_copy(m_aPendingLocalPath, m_aMapPath, sizeof(m_aPendingLocalPath));
						}
					}
					if(!m_PendingHasLocal && FindLocalMapByName(m_aPendingDownloadMap))
					{
						m_PendingHasLocal = true;
						m_PendingLocalStorageType = IStorage::TYPE_ALL;
						str_copy(m_aPendingLocalPath, m_aMapPath, sizeof(m_aPendingLocalPath));
					}
				}

				if(m_PendingHasLocal)
				{
					m_PendingHasLocal = false;
					str_copy(m_aMapPath, m_aPendingLocalPath, sizeof(m_aMapPath));
					m_aPendingLocalPath[0] = '\0';
					StartAsyncLoad(m_aMapName, m_aMapPath, m_PendingLocalStorageType);
				}
				else if(pMatchedServer != nullptr && StartDownload(pMatchedServer))
				{
					m_TriedNameFallback = false;
					m_State = EState::DOWNLOADING;
				}
				else
				{
					m_TriedNameFallback = true;
					if(StartDownloadByName(m_aPendingDownloadMap))
						m_State = EState::DOWNLOADING;
					else
						m_State = EState::FAILED;
				}
				m_aPendingDownloadMap[0] = '\0';
			}
			return;
		}
	}

	m_PendingDownloadAt = -1.0f;
	m_PendingHasLocal = false;
	m_TriedNameFallback = false;
	m_aPendingLocalPath[0] = '\0';
	m_aPendingDownloadKey[0] = '\0';
	m_aPendingDownloadMap[0] = '\0';

	if(TakeCached(aKey))
		return;

	AbortDownload();
	AbortAsyncLoad();
	ParkSlot();
	str_copy(m_aKey, aKey);
	str_copy(m_aMapName, pMatchedServer ? pMatchedServer->m_aMap : pMapName);
	m_Zoom = ZOOM_MAX;

	if(pMatchedServer != nullptr)
	{
		const int StorageType = FindLocalMap(pMatchedServer);
		if(StorageType >= 0)
		{
			m_PendingHasLocal = true;
			m_PendingLocalStorageType = StorageType;
			str_copy(m_aPendingLocalPath, m_aMapPath, sizeof(m_aPendingLocalPath));
		}
	}
	else if(FindLocalMapByName(pMapName))
	{
		m_PendingHasLocal = true;
		m_PendingLocalStorageType = IStorage::TYPE_ALL;
		str_copy(m_aPendingLocalPath, m_aMapPath, sizeof(m_aPendingLocalPath));
	}
	else if(!IsSafeMapName(pMapName))
	{
		m_aMapPath[0] = '\0';
		m_State = EState::FAILED;
		return;
	}

	// Debounce BOTH local loads and remote downloads so rapid scrolling never stalls or spams requests
	str_copy(m_aPendingDownloadKey, aKey);
	str_copy(m_aPendingDownloadMap, pMapName);
	m_PendingDownloadAt = Client()->GlobalTime() + PREVIEW_DEBOUNCE_SECONDS;
	m_aMapPath[0] = '\0';
	m_State = EState::EMPTY;
}

const char *CServerMapPreview::StatusText() const
{
	switch(m_State)
	{
	case EState::DOWNLOADING:
	case EState::LOADING_CPU:
	case EState::UPLOADING_GPU:
	case EState::EMPTY:
		return Localize("Loading map");
	case EState::FAILED:
		return Localize("Preview unavailable");
	default:
		return "";
	}
}

bool CServerMapPreview::VisibleSlice(const CUIRect &Rect, CUIRect *pVisible) const
{
	*pVisible = Rect;
	if(!Ui()->IsClipped())
		return Rect.w > 0.5f && Rect.h > 0.5f;
	const CUIRect *pClip = Ui()->ClipArea();
	const float X0 = std::max(Rect.x, pClip->x);
	const float Y0 = std::max(Rect.y, pClip->y);
	const float X1 = std::min(Rect.x + Rect.w, pClip->x + pClip->w);
	const float Y1 = std::min(Rect.y + Rect.h, pClip->y + pClip->h);
	pVisible->x = X0;
	pVisible->y = Y0;
	pVisible->w = X1 - X0;
	pVisible->h = Y1 - Y0;
	return pVisible->w > 0.5f && pVisible->h > 0.5f;
}

void CServerMapPreview::HandleInput(const CUIRect &MapRect, const CUIRect &WheelRect, const CUIRect &Ignore)
{
	if(MapRect.w <= 0.0f || MapRect.h <= 0.0f)
		return;

	const float Aspect = MapRect.w / MapRect.h;
	static CButtonContainer s_Drag;
	if(!Ui()->MouseHovered(&Ignore) || Ui()->CheckActiveItem(&s_Drag))
		Ui()->DoButtonLogic(&s_Drag, 0, &MapRect, BUTTONFLAG_LEFT);
	if(m_State == EState::READY && Ui()->CheckActiveItem(&s_Drag) && Ui()->MouseButton(0))
	{
		const CUIRect *pScreen = Ui()->Screen();
		const float WindowW = std::max(1, Graphics()->WindowWidth());
		const float WindowH = std::max(1, Graphics()->WindowHeight());
		const float Dx = Ui()->MouseDeltaX() * pScreen->w / WindowW;
		const float Dy = Ui()->MouseDeltaY() * pScreen->h / WindowH;
		float ViewW = 0.0f;
		float ViewH = 0.0f;
		Graphics()->CalcScreenParams(Aspect, m_Zoom, &ViewW, &ViewH);
		m_Camera.x -= Dx * ViewW / MapRect.w;
		m_Camera.y -= Dy * ViewH / MapRect.h;
	}
	if(Ui()->MouseHovered(&WheelRect))
	{
		if(Ui()->ConsumeHotkey(CUi::HOTKEY_SCROLL_UP))
			m_Zoom /= ZOOM_STEP;
		else if(Ui()->ConsumeHotkey(CUi::HOTKEY_SCROLL_DOWN))
			m_Zoom *= ZOOM_STEP;
	}
	m_Zoom = std::clamp(m_Zoom, ZOOM_MIN, ZOOM_MAX);
	if(m_State == EState::READY)
		ClampCamera(Aspect);
}

void CServerMapPreview::RenderMap(const CUIRect &Rect)
{
	CUIRect Visible;
	if(m_State != EState::READY || m_pSlot == nullptr || m_pSlot->m_pLayers == nullptr || !VisibleSlice(Rect, &Visible))
		return;

	const CUIRect *pUiScreen = Ui()->Screen();
	if(pUiScreen->w <= 0.0f || pUiScreen->h <= 0.0f || Graphics()->ScreenWidth() <= 0 || Graphics()->ScreenHeight() <= 0)
		return;

	const float XScale = Graphics()->ScreenWidth() / pUiScreen->w;
	const float YScale = Graphics()->ScreenHeight() / pUiScreen->h;
	const int Left = (int)std::lround(Visible.x * XScale);
	const int Y = (int)std::lround(Visible.y * YScale);
	const int X = Left + Graphics()->ViewportX();
	const int W = std::max(1, (int)std::lround((Visible.x + Visible.w) * XScale) - Left);
	const int H = std::max(1, (int)std::lround((Visible.y + Visible.h) * YScale) - Y);
	const float FullAspect = std::max(Rect.w / std::max(Rect.h, 0.001f), 0.001f);
	float FullW = 0.0f;
	float FullH = 0.0f;
	Graphics()->CalcScreenParams(FullAspect, m_Zoom, &FullW, &FullH);
	const float U = (Visible.x + Visible.w * 0.5f - Rect.x) / Rect.w;
	const float V = (Visible.y + Visible.h * 0.5f - Rect.y) / Rect.h;
	const vec2 SliceCenter(m_Camera.x + (U - 0.5f) * FullW, m_Camera.y + (V - 0.5f) * FullH);
	const float SliceZoom = ZoomForView(Visible.w / std::max(Visible.h, 0.001f), FullH * Visible.h / Rect.h);

	const bool WasClipped = Ui()->IsClipped();
	CUIRect SavedClip;
	if(WasClipped)
	{
		SavedClip = *Ui()->ClipArea();
		Ui()->ClipDisable();
	}
	{
		CPreviewViewport Viewport(Graphics());
		Viewport.Push(X, Y, W, H);

		CRenderLayerParams Params;
		Params.m_RenderType = ERenderType::RENDERTYPE_FULL_DESIGN;
		Params.m_EntityOverlayVal = 0;
		Params.m_Center = SliceCenter;
		Params.m_Zoom = SliceZoom;
		Params.m_RenderText = false;
		Params.m_RenderInvalidTiles = false;
		Params.m_TileAndQuadBuffering = true;
		Params.m_RenderTileBorder = false;
		Params.m_DebugRenderGroupClips = false;
		Params.m_DebugRenderQuadClips = false;
		Params.m_DebugRenderClusterClips = false;
		Params.m_DebugRenderTileClips = false;
		Params.m_FpsFogEnabled = false;
		Params.m_FpsFogCullMapTiles = false;
		Params.m_FpsFogHalfW = 0.0f;
		Params.m_FpsFogHalfH = 0.0f;
		Params.m_DisableMapQuads = false;
		Params.m_MapPreview = true;
		m_pSlot->m_Renderer.Render(Params);
	}

	Graphics()->BlendNormal();
	Graphics()->WrapNormal();
	if(WasClipped)
		Ui()->ClipEnable(&SavedClip);
}

void CServerMapPreview::Render(CUIRect Rect, ColorRGBA FrameColor, bool AllowResize, bool ShowDifficulty)
{
	PollDownloadedMapsIndex();
	PollDownload();
	PollAsyncLoad();

	if(Rect.h < 4.0f || Rect.w < 16.0f)
		return;

	CUIRect Map = Rect;
	const float Pad = std::min(4.0f, Rect.h * 0.08f);
	Map.Margin(Pad, &Map);
	if(Map.h < 12.0f || Map.w < 28.0f)
		return;

	CUIRect PanRect = Map;
	CUIRect ZoomHit;
	PanRect.VSplitLeft(16.0f, &ZoomHit, &PanRect);
	const float SliderGap = std::min(16.0f, ZoomHit.h * 0.12f);
	if(ZoomHit.h > SliderGap * 2.0f + 24.0f)
		ZoomHit.HMargin(SliderGap, &ZoomHit);

	static CButtonContainer s_Zoom;
	const float LogMin = std::log(ZOOM_MIN);
	const float LogMax = std::log(ZOOM_MAX);
	const float LogSpan = LogMax - LogMin;
	float ZoomT = LogSpan > 0.0f ? (std::log(std::clamp(m_Zoom, ZOOM_MIN, ZOOM_MAX)) - LogMin) / LogSpan : 0.0f;
	CUIRect Handle;
	ZoomT = DoZoomHandle(Ui(), &s_Zoom, ZoomHit, ZoomT, &Handle);
	m_Zoom = std::clamp(std::exp(LogMin + ZoomT * LogSpan), ZOOM_MIN, ZOOM_MAX);

	CUIRect Grip{};
	bool Resizing = false;
	if(AllowResize)
	{
		Grip.w = RESIZE_GRIP;
		Grip.h = RESIZE_GRIP;
		Grip.x = Map.x + Map.w - Grip.w;
		Grip.y = Map.y + Map.h - Grip.h;
		static CButtonContainer s_Resize;
		Ui()->DoDraggableButtonLogic(&s_Resize, 0, &Grip, nullptr, nullptr);
		Resizing = Ui()->CheckActiveItem(&s_Resize);
		if(Resizing && Ui()->MouseButton(0))
		{
			const CUIRect *pScreen = Ui()->Screen();
			const float WindowH = std::max(1, Graphics()->WindowHeight());
			m_PreviewHeight = std::clamp(m_PreviewHeight + Ui()->MouseDeltaY() * pScreen->h / WindowH, HEIGHT_MIN, HEIGHT_MAX);
		}
	}

	if(!Resizing)
		HandleInput(PanRect, Map, Grip);
	const float Radius = std::min(CORNER_RADIUS, Map.h * 0.5f);
	if(m_State == EState::READY)
	{
		RenderMap(Map);
		const ColorRGBA Backdrop(0.10f, 0.10f, 0.11f, 1.0f);
		DrawOutsideRoundedCorners(Graphics(), Map.x, Map.y, Map.w, Map.h, Radius, Backdrop);
		DrawOutsideRoundedCorners(Graphics(), Map.x, Map.y, Map.w, Map.h, Radius, FrameColor);
	}
	else if(!AllowResize)
	{
		Map.Draw(ColorRGBA(0.08f, 0.08f, 0.10f, 0.85f), IGraphics::CORNER_ALL, Radius);
	}
	CUIRect Rail;
	ZoomHit.VMargin(std::max(0.0f, (ZoomHit.w - 6.0f) * 0.5f), &Rail);
	Rail.Draw(ColorRGBA(1.0f, 1.0f, 1.0f, 0.25f), IGraphics::CORNER_ALL, Rail.w * 0.5f);
	Handle.Draw(CUi::ms_ScrollBarColorFunction.GetColor(Ui()->CheckActiveItem(&s_Zoom), Ui()->HotItem() == &s_Zoom), IGraphics::CORNER_ALL, Handle.w * 0.5f);
	if(ShowDifficulty)
		RenderDifficulty(Map);
	if(AllowResize && Map.h >= RESIZE_GRIP && Map.w >= RESIZE_GRIP * 2.0f)
		DrawResizeGrip(Graphics(), Map.x + Map.w, Map.y + Map.h);
	if(m_State != EState::READY)
	{
		const char *pStatus = StatusText();
		const bool IsBusy = m_State != EState::FAILED;
		const float FontSize = 14.0f;
		const float SpinnerSpace = IsBusy ? 18.0f : 0.0f;
		const float TextW = TextRender()->TextWidth(FontSize, pStatus, -1);
		CUIRect Chip;
		Chip.w = std::min(std::max(8.0f, PanRect.w - 8.0f), TextW + 16.0f + SpinnerSpace);
		Chip.h = std::min(std::max(8.0f, Map.h - 8.0f), FontSize + 8.0f);
		Chip.x = PanRect.x + (PanRect.w - Chip.w) * 0.5f;
		Chip.y = Map.y + (Map.h - Chip.h) * 0.5f;
		Chip.Draw(ColorRGBA(0.93f, 0.93f, 0.94f, 1.0f), IGraphics::CORNER_ALL, Chip.h * 0.5f);

		CUIRect LabelRect = Chip;
		if(IsBusy && Chip.w > 28.0f)
		{
			CUIRect SpinnerRect;
			LabelRect.VSplitLeft(Chip.h, &SpinnerRect, &LabelRect);
			LabelRect.VSplitRight(4.0f, &LabelRect, nullptr);
			SProgressSpinnerProperties SpinnerProps;
			SpinnerProps.m_Progress = std::fmod(Client()->GlobalTime() * 1.15f, 1.0f);
			SpinnerProps.m_Color = ColorRGBA(0.18f, 0.45f, 0.80f, 0.95f);
			Ui()->RenderProgressSpinner(SpinnerRect.Center(), std::min(SpinnerRect.w, SpinnerRect.h) * 0.28f, SpinnerProps);
		}
		TextRender()->TextColor(ColorRGBA(0.08f, 0.08f, 0.09f, 1.0f));
		TextRender()->TextOutlineColor(ColorRGBA(0.93f, 0.93f, 0.94f, 1.0f));
		Ui()->DoLabel(&LabelRect, pStatus, FontSize, TEXTALIGN_MC);
		TextRender()->TextOutlineColor(TextRender()->DefaultTextOutlineColor());
		TextRender()->TextColor(TextRender()->DefaultTextColor());
	}
}

void CServerMapPreview::EnsureMapDatabase(bool Browser)
{
	m_MapInfoSaveToDisk |= Browser;
	if(m_MapInfoStarted || m_pMapDatabase == nullptr)
		return;
	m_MapInfoStarted = true;

	m_pMapDatabase->m_pCacheJob = std::make_shared<CMapCatalogJob>(MapCatalogCachePath(Storage()));
	Engine()->AddJob(m_pMapDatabase->m_pCacheJob);

	if(str_startswith(MAPINFO_URL, "https://") == nullptr)
		return;

	m_pMapInfoRequest = HttpGet(MAPINFO_URL);
	m_pMapInfoRequest->Timeout(CTimeout{5000, 15000, 500, 5});
	m_pMapInfoRequest->MaxResponseSize(MAX_MAPINFO_BYTES);
	m_pMapInfoRequest->FollowRedirects(false);
	m_pMapInfoRequest->LogProgress(HTTPLOG::NONE);
	Http()->Run(m_pMapInfoRequest);
}

void CServerMapPreview::PollMapDatabase()
{
	if(m_pMapDatabase == nullptr)
		return;
	const auto Publish = [](std::shared_ptr<CMapCatalogJob> &pJob, TMapCatalog &Entries) {
		if(pJob && pJob->Done())
		{
			if(pJob->State() == IJob::STATE_DONE)
				Entries.swap(pJob->m_Entries);
			pJob.reset();
		}
	};
	Publish(m_pMapDatabase->m_pCacheJob, m_pMapDatabase->m_CachedEntries);
	Publish(m_pMapDatabase->m_pHttpJob, m_pMapDatabase->m_Entries);
	if(m_pMapDatabase->m_pCacheJob || m_pMapInfoRequest == nullptr || !m_pMapInfoRequest->Done())
		return;

	if(m_pMapInfoRequest->State() == EHttpState::DONE && m_pMapInfoRequest->StatusCode() == 200)
	{
		unsigned char *pData = nullptr;
		size_t Length = 0;
		m_pMapInfoRequest->Result(&pData, &Length);
		if(pData != nullptr && Length > 0 && Length <= (size_t)MAX_MAPINFO_BYTES)
			ParseMapDatabase(reinterpret_cast<const char *>(pData), static_cast<unsigned>(Length));
	}
	m_pMapInfoRequest.reset();
}

bool CServerMapPreview::ResolveVoteThumbnail(const char *pName, const char *pMapper, int Stars, std::string &Url)
{
	EnsureMapDatabase(false);
	PollMapDatabase();
	if(m_pMapDatabase != nullptr)
	{
		const SMapDifficulty *pEntry = m_pMapDatabase->Find(pName);
		if(pEntry != nullptr && !pEntry->m_ThumbnailSlug.empty() &&
			(Stars < 0 || (pEntry->m_Mapper == pMapper && pEntry->m_VoteStars == Stars)))
		{
			char aEscaped[63 * 3 + 1];
			EscapeUrl(aEscaped, pEntry->m_ThumbnailSlug.c_str());
			if(aEscaped[0] != '\0')
				Url = std::string(VOTE_THUMBNAIL_PREFIX) + aEscaped + ".png";
			return true;
		}
	}
	return m_pMapInfoRequest == nullptr &&
	       (m_pMapDatabase == nullptr || (!m_pMapDatabase->m_pCacheJob && !m_pMapDatabase->m_pHttpJob));
}

void CServerMapPreview::ParseMapDatabase(const char *pJsonData, unsigned Length)
{
	const std::shared_ptr<const char> pBody(m_pMapInfoRequest, pJsonData);
	m_pMapDatabase->m_pHttpJob = std::make_shared<CMapCatalogJob>(m_MapInfoSaveToDisk ? MapCatalogCachePath(Storage()) : std::string{}, pBody, Length);
	Engine()->AddJob(m_pMapDatabase->m_pHttpJob);
}

namespace
{
	bool ParseMapCatalog(const char *pJsonData, unsigned Length, TMapCatalog &Entries)
	{
		json_value *pJson = BestClient::ParseBoundedJson(pJsonData, Length, 64 * 1024 * 1024);
		if(pJson == nullptr)
			return false;

		int Added = 0;
		const auto ParseItem = [&](const json_value &Item) {
			if(Added >= MAX_MAPINFO_ENTRIES || Item.type != json_object)
				return;
			const json_value &Name = Item["name"];
			if(Name.type != json_string || Name.u.string.ptr == nullptr || Name.u.string.ptr[0] == '\0')
				return;
			if(str_has_cc(Name.u.string.ptr) || str_length(Name.u.string.ptr) >= MAX_MAP_LENGTH)
				return;

			SMapDifficulty Entry;
			Entry.m_Name = Name.u.string.ptr;
			const json_value &Type = Item["type"];
			const json_value &Server = Item["server"];
			const json_value *pType = Type.type == json_string ? &Type : (Server.type == json_string ? &Server : nullptr);
			if(pType != nullptr && pType->u.string.ptr != nullptr && !str_has_cc(pType->u.string.ptr))
				str_copy(Entry.m_aType, pType->u.string.ptr);

			const json_value &Stars = Item["stars"];
			const json_value &Difficulty = Item["difficulty"];
			if(Difficulty.type == json_integer && Difficulty.u.integer >= 0 && Difficulty.u.integer <= 5)
				Entry.m_VoteStars = static_cast<int>(Difficulty.u.integer);
			const json_value &Mapper = Item["mapper"];
			if(Mapper.type == json_string && Mapper.u.string.ptr != nullptr && Mapper.u.string.length < 64 &&
				static_cast<unsigned>(str_length(Mapper.u.string.ptr)) == Mapper.u.string.length && !str_has_cc(Mapper.u.string.ptr))
				Entry.m_Mapper = Mapper.u.string.ptr;
			Entry.m_ThumbnailSlug = VoteThumbnailSlug(Item["thumbnail"]);
			const json_value *pStars = nullptr;
			if(Stars.type == json_integer || Stars.type == json_double || Stars.type == json_string)
				pStars = &Stars;
			else if(Difficulty.type == json_integer || Difficulty.type == json_double || Difficulty.type == json_string)
				pStars = &Difficulty;
			if(pStars != nullptr)
			{
				int StarsValue = 0;
				if(pStars->type == json_integer)
					StarsValue = (int)pStars->u.integer;
				else if(pStars->type == json_double)
					StarsValue = (int)std::lround(pStars->u.dbl);
				else if(pStars->u.string.ptr != nullptr)
					StarsValue = str_toint(pStars->u.string.ptr);
				Entry.m_Stars = std::clamp(StarsValue, 0, 5);
			}

			const json_value &Points = Item["points"];
			if(Points.type == json_integer)
				Entry.m_Points = std::max(0, (int)Points.u.integer);
			else if(Points.type == json_double)
				Entry.m_Points = std::max(0, (int)std::lround(Points.u.dbl));
			else if(Points.type == json_string && Points.u.string.ptr != nullptr)
				Entry.m_Points = std::max(0, str_toint(Points.u.string.ptr));

			char aKey[MAX_MAP_LENGTH];
			str_utf8_tolower(Name.u.string.ptr, aKey, sizeof(aKey));
			Entries[aKey] = std::move(Entry);
			++Added;
		};

		if(pJson->type == json_array)
		{
			for(unsigned i = 0; i < pJson->u.array.length && Added < MAX_MAPINFO_ENTRIES; ++i)
				ParseItem((*pJson)[i]);
		}
		else if(pJson->type == json_object)
		{
			const json_value &Maps = (*pJson)["maps"];
			const json_value &Releases = (*pJson)["releases"];
			const json_value *pArr = Maps.type == json_array ? &Maps : (Releases.type == json_array ? &Releases : nullptr);
			if(pArr != nullptr)
			{
				for(unsigned i = 0; i < pArr->u.array.length && Added < MAX_MAPINFO_ENTRIES; ++i)
					ParseItem((*pArr)[i]);
			}
			else
			{
				for(unsigned i = 0; i < pJson->u.object.length && Added < MAX_MAPINFO_ENTRIES; ++i)
				{
					const json_value *pValue = pJson->u.object.values[i].value;
					if(pValue != nullptr)
						ParseItem(*pValue);
				}
			}
		}

		json_value_free(pJson);
		return Added != 0;
	}
}

bool CServerMapPreview::DifficultyText(char *pText, int TextSize, ColorRGBA *pColor) const
{
	pText[0] = '\0';
	if(m_pMapDatabase == nullptr || m_aMapName[0] == '\0')
		return false;

	const SMapDifficulty *pEntry = m_pMapDatabase->Find(m_aMapName);
	if(pEntry == nullptr)
		return false;

	const char *pCategory = pEntry->m_aType;
	const int Stars = std::clamp(pEntry->m_Stars, 0, 5);
	const int Points = pEntry->m_Points;

	char aStars[32];
	aStars[0] = '\0';
	for(int i = 0; i < 5; ++i)
		str_append(aStars, i < Stars ? "★" : "☆", sizeof(aStars));

	if(pCategory[0] != '\0' && Points >= 0)
		str_format(pText, TextSize, "%s %s  %d pts", pCategory, aStars, Points);
	else if(pCategory[0] != '\0')
		str_format(pText, TextSize, "%s %s", pCategory, aStars);
	else if(Points >= 0)
		str_format(pText, TextSize, "%s  %d pts", aStars, Points);
	else
		str_copy(pText, aStars, TextSize);

	*pColor = CategoryColor(pCategory);
	return pText[0] != '\0';
}

void CServerMapPreview::RenderDifficulty(const CUIRect &Rect)
{
	char aText[128];
	ColorRGBA Color;
	if(Rect.h < 24.0f || !DifficultyText(aText, sizeof(aText), &Color))
		return;

	CUIRect Label;
	Rect.HSplitBottom(18.0f, nullptr, &Label);
	if(Label.h <= 0.0f || Label.w <= 0.0f)
		return;
	TextRender()->TextColor(Color);
	TextRender()->TextOutlineColor(ColorRGBA(0.0f, 0.0f, 0.0f, 0.85f));
	Ui()->DoLabel(&Label, aText, 11.0f, TEXTALIGN_MC);
	TextRender()->TextOutlineColor(TextRender()->DefaultTextOutlineColor());
	TextRender()->TextColor(TextRender()->DefaultTextColor());
}

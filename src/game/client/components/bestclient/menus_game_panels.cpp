/* Copyright © 2026 FClient / BestProject Team */
#include "recent_maps.h"
#include "saved_maps.h"

#include <base/color.h>
#include <base/io.h>
#include <base/str.h>

#include <engine/client.h>
#include <engine/font_icons.h>
#include <engine/graphics.h>
#include <engine/input.h>
#include <engine/keys.h>
#include <engine/map.h>
#include <engine/serverbrowser.h>
#include <engine/shared/config.h>
#include <engine/storage.h>
#include <engine/textrender.h>

#include <game/client/components/chat.h>
#include <game/client/components/menus.h>
#include <game/client/gameclient.h>
#include <game/client/lineinput.h>
#include <game/client/ui.h>
#include <game/client/ui_scrollregion.h>

#include <algorithm>
#include <atomic>
#include <ctime>
#include <string>
#include <vector>

namespace
{
std::atomic<uint64_t> s_SavesFileGeneration{1};

struct SGameSaveEntry
{
	std::string m_Time;
	std::string m_Players;
	std::string m_Map;
	std::string m_Code;
};

const char *ParseCsvField(const char *pCursor, std::string &Out)
{
	Out.clear();
	if(!pCursor)
		return nullptr;
	if(*pCursor == '\0' || *pCursor == '\n' || *pCursor == '\r')
		return pCursor;

	if(*pCursor == '"')
	{
		++pCursor;
		while(*pCursor)
		{
			if(*pCursor == '"')
			{
				if(pCursor[1] == '"')
				{
					Out.push_back('"');
					pCursor += 2;
					continue;
				}
				++pCursor;
				break;
			}
			Out.push_back(*pCursor);
			++pCursor;
		}
		if(*pCursor == ',')
			++pCursor;
		return pCursor;
	}

	while(*pCursor && *pCursor != ',' && *pCursor != '\n' && *pCursor != '\r')
	{
		Out.push_back(*pCursor);
		++pCursor;
	}
	if(*pCursor == ',')
		++pCursor;
	return pCursor;
}

bool ParseSaveLine(const char *pLine, SGameSaveEntry &Out)
{
	std::string *apCols[] = {&Out.m_Time, &Out.m_Players, &Out.m_Map, &Out.m_Code};
	const char *pCursor = pLine;
	for(std::string *pCol : apCols)
	{
		pCursor = ParseCsvField(pCursor, *pCol);
		if(!pCursor)
			return false;
	}

	if(Out.m_Time.empty() || Out.m_Map.empty() || Out.m_Code.empty())
		return false;
	if(str_comp_nocase(Out.m_Time.c_str(), "Time") == 0)
		return false;
	return true;
}

void LoadSavesFromStorage(IStorage *pStorage, std::vector<SGameSaveEntry> &vOut)
{
	vOut.clear();
	if(!pStorage || !pStorage->FileExists(SAVES_FILE, IStorage::TYPE_SAVE))
		return;

	IOHANDLE File = pStorage->OpenFile(SAVES_FILE, IOFLAG_READ, IStorage::TYPE_SAVE);
	if(!File)
		return;

	char *pData = io_read_all_str(File);
	io_close(File);
	if(!pData)
		return;

	const char *pLine = pData;
	while(pLine && *pLine)
	{
		const char *pNext = pLine;
		while(*pNext && *pNext != '\n' && *pNext != '\r')
			++pNext;

		std::string Line(pLine, pNext);
		SGameSaveEntry Entry;
		if(ParseSaveLine(Line.c_str(), Entry))
			vOut.push_back(std::move(Entry));

		pLine = pNext;
		if(*pLine == '\r')
			++pLine;
		if(*pLine == '\n')
			++pLine;
	}

	free(pData);
	std::reverse(vOut.begin(), vOut.end());
}

void FormatSaveTimeCompact(const std::string &RawTime, char *pBuf, size_t BufSize)
{
	// Expected format from DDNet StoreSave: "YYYY-MM-DD HH:MM:SS"
	if(RawTime.size() >= 16 && RawTime[4] == '-' && RawTime[7] == '-' && RawTime[10] == ' ' && RawTime[13] == ':')
	{
		str_format(pBuf, BufSize, "%.2s/%.2s %.5s", RawTime.c_str() + 8, RawTime.c_str() + 5, RawTime.c_str() + 11);
		return;
	}
	str_copy(pBuf, RawTime.c_str(), BufSize);
}

void FormatRelativePlayedTime(int64_t PlayedAt, char *pBuf, size_t BufSize)
{
	if(PlayedAt <= 0)
	{
		str_copy(pBuf, "-", BufSize);
		return;
	}

	const int64_t Now = static_cast<int64_t>(std::time(nullptr));
	const int64_t Diff = Now - PlayedAt;
	if(Diff < 60)
	{
		str_copy(pBuf, "ahora", BufSize);
	}
	else if(Diff < 3600)
	{
		str_format(pBuf, BufSize, "hace %lldm", static_cast<long long>(Diff / 60));
	}
	else if(Diff < 86400)
	{
		str_format(pBuf, BufSize, "hace %lldh", static_cast<long long>(Diff / 3600));
	}
	else if(Diff < 86400 * 7)
	{
		str_format(pBuf, BufSize, "hace %lldd", static_cast<long long>(Diff / 86400));
	}
	else
	{
		const std::time_t Ts = static_cast<std::time_t>(PlayedAt);
		std::tm LocalTm{};
#if defined(_WIN32)
		const bool TimeOk = localtime_s(&LocalTm, &Ts) == 0;
#else
		const bool TimeOk = localtime_r(&Ts, &LocalTm) != nullptr;
#endif
		if(TimeOk)
			str_format(pBuf, BufSize, "%02d/%02d", LocalTm.tm_mday, LocalTm.tm_mon + 1);
		else
			str_copy(pBuf, "-", BufSize);
	}
}

std::string TrimCopy(const char *pStr)
{
	if(!pStr)
		return {};
	const char *pStart = pStr;
	while(*pStart && (*pStart == ' ' || *pStart == '\t'))
		++pStart;
	const char *pEnd = pStart + str_length(pStart);
	while(pEnd > pStart && (pEnd[-1] == ' ' || pEnd[-1] == '\t'))
		--pEnd;
	return std::string(pStart, pEnd);
}

bool ContainsNoCase(const std::string &Haystack, const char *pNeedle)
{
	if(!pNeedle || pNeedle[0] == '\0')
		return true;
	return str_utf8_find_nocase(Haystack.c_str(), pNeedle) != nullptr;
}

const char *GetActiveMapName(const CGameClient *pGameClient, const IClient *pClient)
{
	const char *pMap = (pGameClient && pGameClient->Map()) ? pGameClient->Map()->BaseName() : "";
	if(!pMap || pMap[0] == '\0')
		pMap = pClient ? pClient->ServerInfo().m_aMap : "";
	return pMap ? pMap : "";
}

bool MatchesCurrentServer(const CRecentMaps::SRecentMapEntry &Entry, const char *pCurAddr, const char *pCurServerName)
{
	if(pCurAddr && pCurAddr[0] != '\0' && !Entry.m_ServerAddress.empty())
		return str_comp_nocase(Entry.m_ServerAddress.c_str(), pCurAddr) == 0;
	if(pCurServerName && pCurServerName[0] != '\0' && !Entry.m_ServerName.empty())
		return str_comp_nocase(Entry.m_ServerName.c_str(), pCurServerName) == 0;
	return false;
}
}

void CMenus::NotifySavesFileUpdated()
{
	s_SavesFileGeneration.fetch_add(1, std::memory_order_relaxed);
}

void CMenus::RenderGameSidePanels(CUIRect MainView)
{
	const bool ShowSaves = g_Config.m_FcGameSavesPanel != 0;
	const bool ShowRecent = g_Config.m_FcGameRecentMapsPanel != 0;
	if(!ShowSaves && !ShowRecent)
		return;

	MainView.HSplitTop(10.0f, nullptr, &MainView);
	MainView.HSplitBottom(34.0f, &MainView, nullptr);
	MainView.VMargin(10.0f, &MainView);

	if(MainView.w < 250.0f || MainView.h < 90.0f)
		return;

	float PanelW = std::clamp(MainView.w * 0.30f, 240.0f, 320.0f);
	if(ShowSaves && ShowRecent && PanelW * 2.0f + 16.0f > MainView.w)
		PanelW = (MainView.w - 16.0f) * 0.5f;

	if(ShowSaves)
	{
		CUIRect LeftPanel = MainView;
		LeftPanel.w = PanelW;
		RenderGameSavesPanel(LeftPanel);
	}

	if(ShowRecent)
	{
		CUIRect RightPanel = MainView;
		RightPanel.x = MainView.x + MainView.w - PanelW;
		RightPanel.w = PanelW;
		RenderGameRecentMapsPanel(RightPanel);
	}
}

void CMenus::RenderGameSavesPanel(CUIRect Panel)
{
	const char *pCurMap = GetActiveMapName(GameClient(), Client());
	const bool Collapsed = g_Config.m_FcGameSavesCollapsed != 0;
	if(Collapsed)
		Panel.h = 30.0f;

	static std::vector<SGameSaveEntry> s_vSaves;
	static uint64_t s_LoadedGen = 0;
	static std::string s_LastMapLoaded;
	static bool s_PendingSaveFeedback = false;
	static float s_FeedbackUntil = -1.0f;
	static char s_aFeedbackText[128] = "";
	static ColorRGBA s_FeedbackColor(0.35f, 0.78f, 0.45f, 0.95f);

	const auto SetFeedback = [&](const char *pMsg, ColorRGBA Col) {
		str_copy(s_aFeedbackText, pMsg, sizeof(s_aFeedbackText));
		s_FeedbackColor = Col;
		s_FeedbackUntil = Client()->GlobalTime() + 4.0f;
	};

	const uint64_t CurrentGen = s_SavesFileGeneration.load(std::memory_order_relaxed);
	if(s_LoadedGen != CurrentGen || s_LastMapLoaded != pCurMap)
	{
		const bool WasGenChanged = (s_LoadedGen != 0 && s_LoadedGen != CurrentGen);
		LoadSavesFromStorage(Storage(), s_vSaves);
		s_LoadedGen = CurrentGen;
		s_LastMapLoaded = pCurMap;
		if(WasGenChanged && s_PendingSaveFeedback)
		{
			s_PendingSaveFeedback = false;
			SetFeedback("¡Save guardado y actualizado!", ColorRGBA(0.28f, 0.82f, 0.45f, 0.95f));
		}
	}

	// Filter counts for header & tabs
	int CurrentMapCount = 0;
	for(const auto &Entry : s_vSaves)
	{
		if(pCurMap[0] != '\0' && str_comp_nocase(Entry.m_Map.c_str(), pCurMap) == 0)
			++CurrentMapCount;
	}

	static int s_FilterMode = 0; // 0 = Este mapa, 1 = Todos
	const int ActiveScopeCount = (s_FilterMode == 0 && pCurMap[0] != '\0') ? CurrentMapCount : static_cast<int>(s_vSaves.size());

	Panel.Draw(ColorRGBA(0.08f, 0.09f, 0.12f, 0.86f), IGraphics::CORNER_ALL, 8.0f);

	CUIRect Header, Body;
	Panel.HSplitTop(30.0f, &Header, &Body);
	Header.Draw(ColorRGBA(0.14f, 0.17f, 0.23f, 0.92f), Collapsed ? IGraphics::CORNER_ALL : IGraphics::CORNER_T, 8.0f);

	CUIRect HeaderContent;
	Header.Margin(5.0f, &HeaderContent);

	CUIRect CollapseBtn, RefreshBtn, OpenFileBtn, IconRect, TitleRect;
	HeaderContent.VSplitRight(22.0f, &HeaderContent, &CollapseBtn);
	HeaderContent.VSplitRight(4.0f, &HeaderContent, nullptr);
	HeaderContent.VSplitRight(22.0f, &HeaderContent, &RefreshBtn);
	HeaderContent.VSplitRight(4.0f, &HeaderContent, nullptr);
	HeaderContent.VSplitRight(22.0f, &HeaderContent, &OpenFileBtn);
	HeaderContent.VSplitRight(4.0f, &HeaderContent, nullptr);

	HeaderContent.VSplitLeft(18.0f, &IconRect, &TitleRect);
	TitleRect.VSplitLeft(4.0f, nullptr, &TitleRect);

	TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
	TextRender()->TextColor(ColorRGBA(0.45f, 0.78f, 1.0f, 0.95f));
	Ui()->DoLabel(&IconRect, FontIcon::FLOPPY_DISK, 12.0f, TEXTALIGN_MC);
	TextRender()->TextColor(TextRender()->DefaultTextColor());
	TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);

	char aTitle[64];
	str_format(aTitle, sizeof(aTitle), "Saves (%d)", ActiveScopeCount);
	Ui()->DoLabel(&TitleRect, aTitle, 12.5f, TEXTALIGN_ML);

	static CButtonContainer s_OpenSavesFileBtn, s_RefreshSavesBtn, s_CollapseSavesBtn;
	TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
	if(DoButton_Menu(&s_OpenSavesFileBtn, FontIcon::FOLDER_OPEN, 0, &OpenFileBtn, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 4.0f))
	{
		char aPath[IO_MAX_PATH_LENGTH];
		Storage()->GetCompletePath(IStorage::TYPE_SAVE, SAVES_FILE, aPath, sizeof(aPath));
		Client()->ViewFile(aPath);
	}
	if(DoButton_Menu(&s_RefreshSavesBtn, FontIcon::ARROWS_ROTATE, 0, &RefreshBtn, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 4.0f))
	{
		LoadSavesFromStorage(Storage(), s_vSaves);
		SetFeedback("Lista de saves actualizada", ColorRGBA(0.45f, 0.78f, 1.0f, 0.95f));
	}
	if(DoButton_Menu(&s_CollapseSavesBtn, Collapsed ? FontIcon::CHEVRON_RIGHT : FontIcon::CHEVRON_DOWN, 0, &CollapseBtn, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 4.0f))
	{
		g_Config.m_FcGameSavesCollapsed = Collapsed ? 0 : 1;
	}
	TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
	Ui()->DoToolTip(&s_OpenSavesFileBtn, &OpenFileBtn, "Abrir ddnet-saves.txt");
	Ui()->DoToolTip(&s_RefreshSavesBtn, &RefreshBtn, "Recargar saves");
	Ui()->DoToolTip(&s_CollapseSavesBtn, &CollapseBtn, Collapsed ? "Expandir Saves" : "Contraer Saves");

	if(Collapsed)
		return;

	Body.Margin(8.0f, &Body);

	// --- Create Save Row ---
	static CLineInputBuffered<64> s_SaveCodeInput;
	CUIRect SaveRow, SaveInputRect, SaveBtnRect;
	Body.HSplitTop(24.0f, &SaveRow, &Body);
	Body.HSplitTop(6.0f, nullptr, &Body);
	SaveRow.VSplitRight(74.0f, &SaveInputRect, &SaveBtnRect);
	SaveInputRect.VSplitRight(5.0f, &SaveInputRect, nullptr);

	const bool SaveInputActive = s_SaveCodeInput.IsActive();
	s_SaveCodeInput.SetEmptyText("Código opcional (vacío = auto)...");
	Ui()->DoEditBox(&s_SaveCodeInput, &SaveInputRect, 10.5f);

	static CButtonContainer s_CreateSaveBtn;
	const bool TriggerSave = DoButton_Menu(&s_CreateSaveBtn, "Guardar", 0, &SaveBtnRect, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 4.0f, 0.0f, ColorRGBA(0.18f, 0.52f, 0.26f, 0.85f)) ||
				 (SaveInputActive && (Input()->KeyPress(KEY_RETURN) || Input()->KeyPress(KEY_KP_ENTER)));
	Ui()->DoToolTip(&s_CreateSaveBtn, &SaveBtnRect, "Envía /save al servidor sin cerrar esta ventana");
	if(TriggerSave)
	{
		const std::string CustomCode = TrimCopy(s_SaveCodeInput.GetString());
		if(CustomCode.empty())
		{
			GameClient()->m_Chat.SendChat(0, "/save");
		}
		else
		{
			char aCmd[128];
			str_format(aCmd, sizeof(aCmd), "/save %s", CustomCode.c_str());
			GameClient()->m_Chat.SendChat(0, aCmd);
		}
		s_SaveCodeInput.Clear();
		s_PendingSaveFeedback = true;
		SetFeedback("Solicitud /save enviada al servidor...", ColorRGBA(0.45f, 0.78f, 1.0f, 0.95f));
	}

	// --- Inline Status Banner ---
	if(s_FeedbackUntil > Client()->GlobalTime() && s_aFeedbackText[0] != '\0')
	{
		CUIRect FeedbackRect;
		Body.HSplitTop(18.0f, &FeedbackRect, &Body);
		Body.HSplitTop(5.0f, nullptr, &Body);
		FeedbackRect.Draw(ColorRGBA(s_FeedbackColor.r, s_FeedbackColor.g, s_FeedbackColor.b, 0.18f), IGraphics::CORNER_ALL, 4.0f);
		TextRender()->TextColor(s_FeedbackColor);
		SLabelProperties Props;
		Props.m_MaxWidth = FeedbackRect.w - 8.0f;
		Props.m_EllipsisAtEnd = true;
		Ui()->DoLabel(&FeedbackRect, s_aFeedbackText, 10.0f, TEXTALIGN_MC, Props);
		TextRender()->TextColor(TextRender()->DefaultTextColor());
	}

	// --- Filter Tabs ---
	CUIRect FilterRow, FilterMapBtn, FilterAllBtn;
	Body.HSplitTop(20.0f, &FilterRow, &Body);
	Body.HSplitTop(5.0f, nullptr, &Body);
	FilterRow.VSplitMid(&FilterMapBtn, &FilterAllBtn, 4.0f);

	char aMapTabLabel[48], aAllTabLabel[48];
	str_format(aMapTabLabel, sizeof(aMapTabLabel), "Este mapa (%d)", CurrentMapCount);
	str_format(aAllTabLabel, sizeof(aAllTabLabel), "Todos (%d)", static_cast<int>(s_vSaves.size()));

	static CButtonContainer s_FilterMapBtn, s_FilterAllBtn;
	const ColorRGBA ActiveTabCol(0.20f, 0.45f, 0.72f, 0.80f);
	if(DoButton_Menu(&s_FilterMapBtn, aMapTabLabel, s_FilterMode == 0 ? 1 : 0, &FilterMapBtn, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 4.0f, 0.0f, s_FilterMode == 0 ? ActiveTabCol : ColorRGBA(0.0f, 0.0f, 0.0f, 0.30f)))
		s_FilterMode = 0;
	if(DoButton_Menu(&s_FilterAllBtn, aAllTabLabel, s_FilterMode == 1 ? 1 : 0, &FilterAllBtn, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 4.0f, 0.0f, s_FilterMode == 1 ? ActiveTabCol : ColorRGBA(0.0f, 0.0f, 0.0f, 0.30f)))
		s_FilterMode = 1;

	// --- Search Input ---
	static CLineInputBuffered<64> s_SavesSearchInput;
	CUIRect SearchRect;
	Body.HSplitTop(20.0f, &SearchRect, &Body);
	Body.HSplitTop(6.0f, nullptr, &Body);
	s_SavesSearchInput.SetEmptyText("Buscar jugador, mapa o fecha...");
	Ui()->DoEditBox(&s_SavesSearchInput, &SearchRect, 10.0f);

	// --- Filter Entries ---
	const char *pSearch = s_SavesSearchInput.GetString();
	std::vector<const SGameSaveEntry *> vpFiltered;
	vpFiltered.reserve(s_vSaves.size());
	for(const auto &Entry : s_vSaves)
	{
		if(s_FilterMode == 0 && pCurMap[0] != '\0' && str_comp_nocase(Entry.m_Map.c_str(), pCurMap) != 0)
			continue;
		if(pSearch[0] != '\0')
		{
			if(!ContainsNoCase(Entry.m_Players, pSearch) && !ContainsNoCase(Entry.m_Map, pSearch) && !ContainsNoCase(Entry.m_Time, pSearch))
				continue;
		}
		vpFiltered.push_back(&Entry);
	}

	if(vpFiltered.empty())
	{
		SLabelProperties EmptyProps;
		EmptyProps.m_MaxWidth = Body.w - 12.0f;
		TextRender()->TextColor(ColorRGBA(0.68f, 0.72f, 0.78f, 0.9f));
		const char *pEmptyMsg = s_vSaves.empty() ? "Todavía no tienes saves registrados en ddnet-saves.txt." : (s_FilterMode == 0 ? "No hay saves para este mapa." : "Ningún save coincide con la búsqueda.");
		Ui()->DoLabel(&Body, pEmptyMsg, 11.0f, TEXTALIGN_MC, EmptyProps);
		TextRender()->TextColor(TextRender()->DefaultTextColor());
		return;
	}

	// --- Scrollable List ---
	static CScrollRegion s_SavesScroll;
	CScrollRegionParams ScrollParams;
	ScrollParams.m_ScrollUnit = 42.0f;
	s_SavesScroll.Begin(&Body, &ScrollParams);

	static std::vector<CButtonContainer> s_vLoadBtns, s_vCopyBtns;
	if(s_vLoadBtns.size() < vpFiltered.size())
		s_vLoadBtns.resize(vpFiltered.size());
	if(s_vCopyBtns.size() < vpFiltered.size())
		s_vCopyBtns.resize(vpFiltered.size());

	const float CardH = (s_FilterMode == 1) ? 62.0f : 50.0f;
	for(size_t i = 0; i < vpFiltered.size(); ++i)
	{
		const SGameSaveEntry &Entry = *vpFiltered[i];
		CUIRect CardRect;
		Body.HSplitTop(CardH, &CardRect, &Body);
		Body.HSplitTop(5.0f, nullptr, &Body);

		if(!s_SavesScroll.AddRect(CardRect))
			continue;

		const bool SameMap = pCurMap[0] != '\0' && str_comp_nocase(Entry.m_Map.c_str(), pCurMap) == 0;
		const ColorRGBA CardBg = (s_FilterMode == 1 && SameMap) ? ColorRGBA(0.22f, 0.42f, 0.70f, 0.18f) : ColorRGBA(1.0f, 1.0f, 1.0f, 0.06f);
		CardRect.Draw(CardBg, IGraphics::CORNER_ALL, 5.0f);

		CUIRect Inner;
		CardRect.Margin(6.0f, &Inner);

		// Top row: Players + Date
		CUIRect TopRow, PlayersRect, DateRect;
		Inner.HSplitTop(15.0f, &TopRow, &Inner);
		char aCompactTime[32];
		FormatSaveTimeCompact(Entry.m_Time, aCompactTime, sizeof(aCompactTime));
		const float TimeW = std::min(78.0f, TextRender()->TextWidth(9.5f, aCompactTime) + 4.0f);
		TopRow.VSplitRight(TimeW, &PlayersRect, &DateRect);
		PlayersRect.VSplitRight(4.0f, &PlayersRect, nullptr);

		SLabelProperties PlayersProps;
		PlayersProps.m_MaxWidth = PlayersRect.w;
		PlayersProps.m_EllipsisAtEnd = true;
		TextRender()->TextColor(ColorRGBA(0.95f, 0.97f, 1.0f, 0.98f));
		Ui()->DoLabel(&PlayersRect, Entry.m_Players.c_str(), 10.5f, TEXTALIGN_ML, PlayersProps);
		TextRender()->TextColor(ColorRGBA(0.68f, 0.76f, 0.86f, 0.9f));
		Ui()->DoLabel(&DateRect, aCompactTime, 9.5f, TEXTALIGN_MR);
		TextRender()->TextColor(TextRender()->DefaultTextColor());

		if(Ui()->MouseInside(&TopRow))
		{
			char aTooltip[320];
			str_format(aTooltip, sizeof(aTooltip), "Equipo: %s\nFecha: %s", Entry.m_Players.c_str(), Entry.m_Time.c_str());
			Ui()->DoToolTip(&s_vLoadBtns[i], &TopRow, aTooltip);
		}

		if(s_FilterMode == 1)
		{
			CUIRect MapRow;
			Inner.HSplitTop(13.0f, &MapRow, &Inner);
			SLabelProperties MapProps;
			MapProps.m_MaxWidth = MapRow.w;
			MapProps.m_EllipsisAtEnd = true;
			TextRender()->TextColor(SameMap ? ColorRGBA(0.55f, 0.85f, 1.0f, 0.95f) : ColorRGBA(0.75f, 0.78f, 0.84f, 0.85f));
			char aMapLine[160];
			str_format(aMapLine, sizeof(aMapLine), "Mapa: %s", Entry.m_Map.c_str());
			Ui()->DoLabel(&MapRow, aMapLine, 9.5f, TEXTALIGN_ML, MapProps);
			TextRender()->TextColor(TextRender()->DefaultTextColor());
		}

		// Bottom row: Code + Copy + Load/Vote
		CUIRect BottomRow, CodeRect, CopyBtnRect, ActionBtnRect;
		Inner.HSplitBottom(20.0f, nullptr, &BottomRow);
		BottomRow.VSplitRight(52.0f, &BottomRow, &ActionBtnRect);
		BottomRow.VSplitRight(4.0f, &BottomRow, nullptr);
		BottomRow.VSplitRight(22.0f, &CodeRect, &CopyBtnRect);
		CodeRect.VSplitRight(4.0f, &CodeRect, nullptr);

		const char *pDisplayCode = g_Config.m_ClStreamerMode ? "***" : Entry.m_Code.c_str();
		SLabelProperties CodeProps;
		CodeProps.m_MaxWidth = CodeRect.w;
		CodeProps.m_EllipsisAtEnd = true;
		TextRender()->TextColor(ColorRGBA(0.98f, 0.86f, 0.45f, 0.95f));
		Ui()->DoLabel(&CodeRect, pDisplayCode, 10.0f, TEXTALIGN_ML, CodeProps);
		TextRender()->TextColor(TextRender()->DefaultTextColor());

		TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
		if(DoButton_Menu(&s_vCopyBtns[i], FontIcon::COPY, 0, &CopyBtnRect, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 3.0f))
		{
			char aLoadCmd[128];
			str_format(aLoadCmd, sizeof(aLoadCmd), "/load %s", Entry.m_Code.c_str());
			Input()->SetClipboardText(aLoadCmd);
			SetFeedback("¡Comando /load copiado al portapapeles!", ColorRGBA(0.45f, 0.82f, 0.65f, 0.95f));
		}
		TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
		Ui()->DoToolTip(&s_vCopyBtns[i], &CopyBtnRect, "Copiar comando /load");

		if(SameMap)
		{
			if(DoButton_Menu(&s_vLoadBtns[i], "Cargar", 0, &ActionBtnRect, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 3.0f, 0.0f, ColorRGBA(0.18f, 0.48f, 0.78f, 0.85f)))
			{
				char aLoadCmd[128];
				str_format(aLoadCmd, sizeof(aLoadCmd), "/load %s", Entry.m_Code.c_str());
				GameClient()->m_Chat.SendChat(0, aLoadCmd);
				SetFeedback("Solicitud /load enviada al servidor", ColorRGBA(0.45f, 0.78f, 1.0f, 0.95f));
			}
			Ui()->DoToolTip(&s_vLoadBtns[i], &ActionBtnRect, "Cargar este save (/load) sin cerrar el menú");
		}
		else
		{
			if(DoButton_Menu(&s_vLoadBtns[i], "Votar", 0, &ActionBtnRect, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 3.0f, 0.0f, ColorRGBA(0.55f, 0.42f, 0.16f, 0.75f)))
			{
				VoteMapFromSaved(Entry.m_Map.c_str());
			}
			Ui()->DoToolTip(&s_vLoadBtns[i], &ActionBtnRect, "Votar este mapa para poder cargar el save");
		}
	}

	s_SavesScroll.End();
}

void CMenus::RenderGameRecentMapsPanel(CUIRect Panel)
{
	CRecentMaps &RecentMaps = GameClient()->m_RecentMaps;
	CSavedMaps &SavedMaps = GameClient()->m_SavedMaps;
	const char *pCurMap = GetActiveMapName(GameClient(), Client());
	const char *pCurAddr = Client()->ConnectAddressString();
	const char *pCurServer = Client()->ServerInfo().m_aName;

	const bool Collapsed = g_Config.m_FcGameRecentMapsCollapsed != 0;
	if(Collapsed)
		Panel.h = 30.0f;

	const auto &vEntries = RecentMaps.Entries();
	int ServerCount = 0;
	for(const auto &Entry : vEntries)
	{
		if(MatchesCurrentServer(Entry, pCurAddr, pCurServer))
			++ServerCount;
	}

	Panel.Draw(ColorRGBA(0.08f, 0.09f, 0.12f, 0.86f), IGraphics::CORNER_ALL, 8.0f);

	CUIRect Header, Body;
	Panel.HSplitTop(30.0f, &Header, &Body);
	Header.Draw(ColorRGBA(0.14f, 0.17f, 0.23f, 0.92f), Collapsed ? IGraphics::CORNER_ALL : IGraphics::CORNER_T, 8.0f);

	CUIRect HeaderContent;
	Header.Margin(5.0f, &HeaderContent);

	CUIRect CollapseBtn, ClearBtn, IconRect, TitleRect;
	HeaderContent.VSplitRight(22.0f, &HeaderContent, &CollapseBtn);
	HeaderContent.VSplitRight(4.0f, &HeaderContent, nullptr);
	HeaderContent.VSplitRight(22.0f, &HeaderContent, &ClearBtn);
	HeaderContent.VSplitRight(4.0f, &HeaderContent, nullptr);

	HeaderContent.VSplitLeft(18.0f, &IconRect, &TitleRect);
	TitleRect.VSplitLeft(4.0f, nullptr, &TitleRect);

	TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
	TextRender()->TextColor(ColorRGBA(0.95f, 0.78f, 0.30f, 0.95f));
	Ui()->DoLabel(&IconRect, FontIcon::ARROW_ROTATE_LEFT, 12.0f, TEXTALIGN_MC);
	TextRender()->TextColor(TextRender()->DefaultTextColor());
	TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);

	char aTitle[64];
	str_format(aTitle, sizeof(aTitle), "Recientes (%d/%d)", static_cast<int>(vEntries.size()), static_cast<int>(CRecentMaps::MAX_RECENT_MAPS));
	Ui()->DoLabel(&TitleRect, aTitle, 12.0f, TEXTALIGN_ML);

	static float s_ConfirmClearUntil = -1.0f;
	const bool ConfirmClear = s_ConfirmClearUntil > Client()->GlobalTime();
	static CButtonContainer s_ClearRecentBtn, s_CollapseRecentBtn;
	TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
	const ColorRGBA TrashCol = ConfirmClear ? ColorRGBA(0.78f, 0.22f, 0.22f, 0.90f) : ColorRGBA(0.0f, 0.0f, 0.0f, 0.30f);
	if(DoButton_Menu(&s_ClearRecentBtn, FontIcon::TRASH, 0, &ClearBtn, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 4.0f, 0.0f, TrashCol))
	{
		if(ConfirmClear)
		{
			RecentMaps.Clear();
			s_ConfirmClearUntil = -1.0f;
		}
		else if(!vEntries.empty())
		{
			s_ConfirmClearUntil = Client()->GlobalTime() + 3.0f;
		}
	}
	if(DoButton_Menu(&s_CollapseRecentBtn, Collapsed ? FontIcon::CHEVRON_LEFT : FontIcon::CHEVRON_DOWN, 0, &CollapseBtn, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 4.0f))
	{
		g_Config.m_FcGameRecentMapsCollapsed = Collapsed ? 0 : 1;
	}
	TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
	Ui()->DoToolTip(&s_ClearRecentBtn, &ClearBtn, ConfirmClear ? "Pulsa otra vez para confirmar borrado" : "Limpiar historial de mapas recientes");
	Ui()->DoToolTip(&s_CollapseRecentBtn, &CollapseBtn, Collapsed ? "Expandir Recientes" : "Contraer Recientes");

	if(Collapsed)
		return;

	Body.Margin(8.0f, &Body);

	// --- Filter Tabs ---
	static int s_RecentFilterMode = 0; // 0 = Todos, 1 = Este servidor
	CUIRect FilterRow, FilterAllBtn, FilterSrvBtn;
	Body.HSplitTop(20.0f, &FilterRow, &Body);
	Body.HSplitTop(5.0f, nullptr, &Body);
	FilterRow.VSplitMid(&FilterAllBtn, &FilterSrvBtn, 4.0f);

	char aAllLabel[48], aSrvLabel[48];
	str_format(aAllLabel, sizeof(aAllLabel), "Todos (%d)", static_cast<int>(vEntries.size()));
	str_format(aSrvLabel, sizeof(aSrvLabel), "Este servidor (%d)", ServerCount);

	static CButtonContainer s_RecentAllBtn, s_RecentSrvBtn;
	const ColorRGBA ActiveTabCol(0.20f, 0.45f, 0.72f, 0.80f);
	if(DoButton_Menu(&s_RecentAllBtn, aAllLabel, s_RecentFilterMode == 0 ? 1 : 0, &FilterAllBtn, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 4.0f, 0.0f, s_RecentFilterMode == 0 ? ActiveTabCol : ColorRGBA(0.0f, 0.0f, 0.0f, 0.30f)))
		s_RecentFilterMode = 0;
	if(DoButton_Menu(&s_RecentSrvBtn, aSrvLabel, s_RecentFilterMode == 1 ? 1 : 0, &FilterSrvBtn, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 4.0f, 0.0f, s_RecentFilterMode == 1 ? ActiveTabCol : ColorRGBA(0.0f, 0.0f, 0.0f, 0.30f)))
		s_RecentFilterMode = 1;

	// --- Search Input ---
	static CLineInputBuffered<64> s_RecentSearchInput;
	CUIRect SearchRect;
	Body.HSplitTop(20.0f, &SearchRect, &Body);
	Body.HSplitTop(6.0f, nullptr, &Body);
	s_RecentSearchInput.SetEmptyText("Buscar mapa o servidor...");
	Ui()->DoEditBox(&s_RecentSearchInput, &SearchRect, 10.0f);

	// --- Filter Entries ---
	const char *pSearch = s_RecentSearchInput.GetString();
	std::vector<const CRecentMaps::SRecentMapEntry *> vpFiltered;
	vpFiltered.reserve(vEntries.size());
	for(const auto &Entry : vEntries)
	{
		if(s_RecentFilterMode == 1 && !MatchesCurrentServer(Entry, pCurAddr, pCurServer))
			continue;
		if(pSearch[0] != '\0')
		{
			if(!ContainsNoCase(Entry.m_MapName, pSearch) && !ContainsNoCase(Entry.m_ServerName, pSearch))
				continue;
		}
		vpFiltered.push_back(&Entry);
	}

	if(vpFiltered.empty())
	{
		SLabelProperties EmptyProps;
		EmptyProps.m_MaxWidth = Body.w - 12.0f;
		TextRender()->TextColor(ColorRGBA(0.68f, 0.72f, 0.78f, 0.9f));
		const char *pEmptyMsg = vEntries.empty() ? "Aún no hay mapas en el historial." : "Ningún mapa reciente coincide con el filtro.";
		Ui()->DoLabel(&Body, pEmptyMsg, 11.0f, TEXTALIGN_MC, EmptyProps);
		TextRender()->TextColor(TextRender()->DefaultTextColor());
		return;
	}

	// --- Scrollable List ---
	static CScrollRegion s_RecentScroll;
	CScrollRegionParams ScrollParams;
	ScrollParams.m_ScrollUnit = 42.0f;
	s_RecentScroll.Begin(&Body, &ScrollParams);

	static std::vector<CButtonContainer> s_vStarBtns, s_vVoteBtns;
	if(s_vStarBtns.size() < vpFiltered.size())
		s_vStarBtns.resize(vpFiltered.size());
	if(s_vVoteBtns.size() < vpFiltered.size())
		s_vVoteBtns.resize(vpFiltered.size());

	for(size_t i = 0; i < vpFiltered.size(); ++i)
	{
		const CRecentMaps::SRecentMapEntry &Entry = *vpFiltered[i];
		CUIRect CardRect;
		Body.HSplitTop(46.0f, &CardRect, &Body);
		Body.HSplitTop(5.0f, nullptr, &Body);

		if(!s_RecentScroll.AddRect(CardRect))
			continue;

		const bool IsCurrent = pCurMap[0] != '\0' && str_comp_nocase(Entry.m_MapName.c_str(), pCurMap) == 0;
		const bool IsSaved = SavedMaps.IsSaved(Entry.m_MapName.c_str());
		const auto *pStatus = SavedMaps.GetPlayerMapStatus(Entry.m_MapName.c_str());
		const bool IsFinished = pStatus && pStatus->m_Finished;

		const ColorRGBA CardBg = IsCurrent ? ColorRGBA(0.22f, 0.42f, 0.70f, 0.22f) : ColorRGBA(1.0f, 1.0f, 1.0f, 0.06f);
		CardRect.Draw(CardBg, IGraphics::CORNER_ALL, 5.0f);

		CUIRect Inner, InfoCol, ActionsCol, StarBtnRect, VoteBtnRect;
		CardRect.Margin(6.0f, &Inner);
		Inner.VSplitRight(70.0f, &InfoCol, &ActionsCol);
		InfoCol.VSplitRight(6.0f, &InfoCol, nullptr);

		ActionsCol.HMargin((ActionsCol.h - 22.0f) * 0.5f, &ActionsCol);
		ActionsCol.VSplitLeft(22.0f, &StarBtnRect, &VoteBtnRect);
		VoteBtnRect.VSplitLeft(4.0f, nullptr, &VoteBtnRect);

		// Map title row
		CUIRect TitleRow, NameRect;
		InfoCol.HSplitTop(17.0f, &TitleRow, &InfoCol);
		NameRect = TitleRow;

		if(IsFinished)
		{
			CUIRect CheckRect;
			NameRect.VSplitRight(12.0f, &NameRect, &CheckRect);
			TextRender()->TextColor(ColorRGBA(0.35f, 0.88f, 0.48f, 0.95f));
			Ui()->DoLabel(&CheckRect, "✓", 10.5f, TEXTALIGN_MC);
			TextRender()->TextColor(TextRender()->DefaultTextColor());
		}

		if(IsCurrent)
		{
			CUIRect BadgeRect;
			NameRect.VSplitRight(38.0f, &NameRect, &BadgeRect);
			NameRect.VSplitRight(4.0f, &NameRect, nullptr);
			BadgeRect.HMargin(1.0f, &BadgeRect);
			BadgeRect.Draw(ColorRGBA(0.22f, 0.55f, 0.85f, 0.45f), IGraphics::CORNER_ALL, 3.0f);
			TextRender()->TextColor(ColorRGBA(0.85f, 0.95f, 1.0f, 0.95f));
			Ui()->DoLabel(&BadgeRect, "Actual", 8.5f, TEXTALIGN_MC);
			TextRender()->TextColor(TextRender()->DefaultTextColor());
		}

		SLabelProperties MapNameProps;
		MapNameProps.m_MaxWidth = NameRect.w;
		MapNameProps.m_EllipsisAtEnd = true;
		TextRender()->TextColor(ColorRGBA(0.95f, 0.97f, 1.0f, 0.98f));
		Ui()->DoLabel(&NameRect, Entry.m_MapName.c_str(), 11.0f, TEXTALIGN_ML, MapNameProps);
		TextRender()->TextColor(TextRender()->DefaultTextColor());

		// Server + relative time row
		CUIRect SubRow, ServerRect, RelTimeRect;
		InfoCol.HSplitBottom(14.0f, nullptr, &SubRow);
		char aRelTime[32];
		FormatRelativePlayedTime(Entry.m_LastPlayedAt, aRelTime, sizeof(aRelTime));
		const float RelW = std::min(62.0f, TextRender()->TextWidth(9.0f, aRelTime) + 4.0f);
		SubRow.VSplitRight(RelW, &ServerRect, &RelTimeRect);
		ServerRect.VSplitRight(4.0f, &ServerRect, nullptr);

		const char *pServerLabel = !Entry.m_ServerName.empty() ? Entry.m_ServerName.c_str() : "Servidor local / desconocido";
		SLabelProperties SrvProps;
		SrvProps.m_MaxWidth = ServerRect.w;
		SrvProps.m_EllipsisAtEnd = true;
		TextRender()->TextColor(ColorRGBA(0.68f, 0.74f, 0.82f, 0.88f));
		Ui()->DoLabel(&ServerRect, pServerLabel, 9.5f, TEXTALIGN_ML, SrvProps);
		Ui()->DoLabel(&RelTimeRect, aRelTime, 9.0f, TEXTALIGN_MR);
		TextRender()->TextColor(TextRender()->DefaultTextColor());

		// Quick-save star button
		const ColorRGBA StarCol = IsSaved ? ColorRGBA(0.85f, 0.65f, 0.12f, 0.85f) : ColorRGBA(0.0f, 0.0f, 0.0f, 0.35f);
		TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
		if(DoButton_Menu(&s_vStarBtns[i], FontIcon::STAR, 0, &StarBtnRect, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 4.0f, 0.0f, StarCol))
		{
			SavedMaps.ToggleSaveMap(Entry.m_MapName.c_str());
		}
		TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
		Ui()->DoToolTip(&s_vStarBtns[i], &StarBtnRect, IsSaved ? "Quitar de Mapas Guardados" : "Guardar rápido en Mapas Guardados");

		// Vote button
		const ColorRGBA VoteCol = IsCurrent ? ColorRGBA(0.25f, 0.28f, 0.34f, 0.45f) : ColorRGBA(0.20f, 0.45f, 0.75f, 0.70f);
		if(DoButton_Menu(&s_vVoteBtns[i], "Votar", 0, &VoteBtnRect, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 4.0f, 0.0f, VoteCol))
		{
			VoteMapFromSaved(Entry.m_MapName.c_str());
		}
		Ui()->DoToolTip(&s_vVoteBtns[i], &VoteBtnRect, "Votar este mapa en el servidor actual");
	}

	s_RecentScroll.End();
}

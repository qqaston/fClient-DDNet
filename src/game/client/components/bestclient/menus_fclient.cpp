/* Copyright © 2026 FClient / BestProject Team */
#include "saved_maps.h"
#include "version.h"

#include <base/color.h>
#include <base/str.h>

#include <engine/client.h>
#include <engine/font_icons.h>
#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/storage.h>
#include <engine/textrender.h>
#include <engine/updater.h>

#include <game/client/components/bestclient/ui_theme/style.h>
#include <game/client/components/menus.h>
#include <game/client/gameclient.h>
#include <game/client/ui.h>
#include <game/localization.h>

#include <algorithm>

namespace
{
enum
{
	FCLIENT_TAB_GENERAL = 0,
	FCLIENT_TAB_INFO,
	NUM_FCLIENT_TABS,
};

int s_CurFClientTab = FCLIENT_TAB_GENERAL;
}

int CMenus::GetFClientSettingsTab() const
{
	return s_CurFClientTab;
}

void CMenus::SetFClientSettingsTab(int Tab)
{
	s_CurFClientTab = std::clamp(Tab, 0, NUM_FCLIENT_TABS - 1);
}

void CMenus::RenderSettingsFClient(CUIRect MainView)
{
	if(!BestClientUiTheme::IsNewTabOption())
	{
		CUIRect TabBar, TabButton;
		MainView.HSplitTop(24.0f, &TabBar, &MainView);
		MainView.HSplitTop(10.0f, nullptr, &MainView);

		static CButtonContainer s_aTabs[NUM_FCLIENT_TABS];
		const char *apTabNames[NUM_FCLIENT_TABS] = {"General", "Información"};
		const float TabWidth = TabBar.w / static_cast<float>(NUM_FCLIENT_TABS);
		for(int i = 0; i < NUM_FCLIENT_TABS; ++i)
		{
			TabBar.VSplitLeft(TabWidth, &TabButton, &TabBar);
			const int Corners = i == 0 ? IGraphics::CORNER_L : IGraphics::CORNER_R;
			if(DoButton_MenuTab(&s_aTabs[i], apTabNames[i], s_CurFClientTab == i, &TabButton, Corners, nullptr, nullptr, nullptr, nullptr, 4.0f))
				s_CurFClientTab = i;
		}
	}

	if(s_CurFClientTab == FCLIENT_TAB_INFO)
		RenderSettingsFClientInfo(MainView);
	else
		RenderSettingsFClientGeneral(MainView);
}

void CMenus::RenderSettingsFClientGeneral(CUIRect MainView)
{
	const float LineSize = 20.0f;
	const float MarginSmall = 6.0f;
	const float MarginBetween = 20.0f;
	const float HeadlineFontSize = 18.0f;

	CUIRect LeftCol, RightCol;
	MainView.VSplitMid(&LeftCol, &RightCol, MarginBetween);

	// --- Left Column: Mapas Guardados & Votación ---
	{
		CUIRect CardBg, Card;
		LeftCol.HSplitTop(250.0f, &CardBg, &LeftCol);
		BestClientUiTheme::DrawUiBlock(&CardBg, IGraphics::CORNER_ALL, 10.0f);
		CardBg.Margin(12.0f, &Card);

		CUIRect Label, Row;
		Card.HSplitTop(HeadlineFontSize + 2.0f, &Label, &Card);
		Ui()->DoLabel(&Label, "Mapas Guardados y Votación", HeadlineFontSize, TEXTALIGN_ML);
		Card.HSplitTop(MarginSmall, nullptr, &Card);

		CSavedMaps &SavedMaps = GameClient()->m_SavedMaps;
		char aStats[128];
		str_format(aStats, sizeof(aStats), "Mapas guardados: %d   |   Etiquetas: %d", static_cast<int>(SavedMaps.Entries().size()), static_cast<int>(SavedMaps.Tags().size()));
		Card.HSplitTop(LineSize, &Row, &Card);
		TextRender()->TextColor(ColorRGBA(0.8f, 0.88f, 0.96f, 0.95f));
		Ui()->DoLabel(&Row, aStats, 12.0f, TEXTALIGN_ML);
		TextRender()->TextColor(TextRender()->DefaultTextColor());
		Card.HSplitTop(MarginSmall, nullptr, &Card);

		CUIRect BtnLeft, BtnRight;
		Card.HSplitTop(26.0f, &Row, &Card);
		Row.VSplitMid(&BtnLeft, &BtnRight, MarginSmall);

		static CButtonContainer s_OpenSavedMapsBtn;
		if(DoButton_Menu(&s_OpenSavedMapsBtn, "Abrir Mapas Guardados", 0, &BtnLeft, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 5.0f, 0.0f, ColorRGBA(0.2f, 0.45f, 0.75f, 0.65f)))
		{
			if(Client()->State() == IClient::STATE_OFFLINE)
				SetMenuPage(PAGE_SAVED_MAPS);
			else
				m_GamePage = PAGE_SAVED_MAPS;
		}

		static CButtonContainer s_OpenSavedCfgBtn;
		if(DoButton_Menu(&s_OpenSavedCfgBtn, "Abrir saved_maps.cfg", 0, &BtnRight, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 5.0f))
		{
			char aBuf[IO_MAX_PATH_LENGTH];
			Storage()->GetCompletePath(IStorage::TYPE_SAVE, "saved_maps.cfg", aBuf, sizeof(aBuf));
			Client()->ViewFile(aBuf);
		}

		Card.HSplitTop(MarginSmall, nullptr, &Card);
		Card.HSplitTop(24.0f, &Row, &Card);
		static CButtonContainer s_RefreshDDNetBtn;
		if(DoButton_Menu(&s_RefreshDDNetBtn, "Actualizar datos y finalizados de DDNet", 0, &Row, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 5.0f))
		{
			SavedMaps.RefreshPlayerFinishes(true);
			for(const auto &Entry : SavedMaps.Entries())
				SavedMaps.RequestMapDetails(Entry.m_Name.c_str(), true);
		}

		Card.HSplitTop(10.0f, nullptr, &Card);
		Card.HSplitTop(18.0f, &Label, &Card);
		TextRender()->TextColor(ColorRGBA(0.85f, 0.85f, 0.9f, 0.9f));
		Ui()->DoLabel(&Label, "Comandos de consola (.cfg / binds):", 11.5f, TEXTALIGN_ML);
		TextRender()->TextColor(TextRender()->DefaultTextColor());

		const char *apCmds[] = {
			"bc_quick_save_map  (bind para guardar/quitar mapa actual)",
			"add_saved_map / remove_saved_map <mapa>",
			"add_saved_tag / tag_saved_map <mapa> <etiqueta>",
		};
		for(const char *pCmd : apCmds)
		{
			Card.HSplitTop(16.0f, &Row, &Card);
			TextRender()->TextColor(ColorRGBA(0.7f, 0.76f, 0.84f, 0.9f));
			SLabelProperties Props;
			Props.m_EllipsisAtEnd = true;
			Props.m_MaxWidth = Row.w;
			Ui()->DoLabel(&Row, pCmd, 10.5f, TEXTALIGN_ML, Props);
			TextRender()->TextColor(TextRender()->DefaultTextColor());
		}
	}

	// --- Right Column: Launcher FClient ---
	{
		CUIRect CardBg, Card;
		RightCol.HSplitTop(330.0f, &CardBg, &RightCol);
		BestClientUiTheme::DrawUiBlock(&CardBg, IGraphics::CORNER_ALL, 10.0f);
		CardBg.Margin(12.0f, &Card);

		CUIRect Label, Row;
		Card.HSplitTop(HeadlineFontSize + 2.0f, &Label, &Card);
		Ui()->DoLabel(&Label, "Launcher FClient", HeadlineFontSize, TEXTALIGN_ML);
		Card.HSplitTop(MarginSmall, nullptr, &Card);

		Card.HSplitTop(LineSize, &Row, &Card);
		static int s_FClientMapPreviewId = 0;
		DoButton_CheckBoxAutoVMarginAndSet(&s_FClientMapPreviewId, "Vista previa interactiva de mapas en navegador", &g_Config.m_BcServerMapPreview, &Row, LineSize);

		Card.HSplitTop(4.0f, nullptr, &Card);
		Card.HSplitTop(LineSize, &Row, &Card);
		static int s_FClientSavesPanelId = 0;
		DoButton_CheckBoxAutoVMarginAndSet(&s_FClientSavesPanelId, "Mini ventana de Saves en menú Juego (izquierda)", &g_Config.m_FcGameSavesPanel, &Row, LineSize);

		Card.HSplitTop(4.0f, nullptr, &Card);
		Card.HSplitTop(LineSize, &Row, &Card);
		static int s_FClientRecentPanelId = 0;
		DoButton_CheckBoxAutoVMarginAndSet(&s_FClientRecentPanelId, "Mini ventana de Mapas Recientes en menú Juego (derecha)", &g_Config.m_FcGameRecentMapsPanel, &Row, LineSize);

		Card.HSplitTop(12.0f, nullptr, &Card);
		Card.HSplitTop(LineSize, &Row, &Card);
		Ui()->DoLabel(&Row, "Seguridad de Chat Media", 12.5f, TEXTALIGN_ML);

		Card.HSplitTop(2.0f, nullptr, &Card);
		Card.HSplitTop(LineSize, &Row, &Card);
		static int s_FClientChatMediaEnableId = 0;
		DoButton_CheckBoxAutoVMarginAndSet(&s_FClientChatMediaEnableId, "Mostrar previews de imágenes/GIFs en chat", &g_Config.m_BcChatMediaPreview, &Row, LineSize);

		Card.HSplitTop(4.0f, nullptr, &Card);
		Card.HSplitTop(LineSize, &Row, &Card);
		static int s_FClientChatMediaAutoLoadId = 0;
		DoButton_CheckBoxAutoVMarginAndSet(&s_FClientChatMediaAutoLoadId, "Carga automática sin clic (OFF = Click-to-Load seguro)", &g_Config.m_FcChatMediaAutoLoad, &Row, LineSize);

		Card.HSplitTop(4.0f, nullptr, &Card);
		Card.HSplitTop(LineSize, &Row, &Card);
		static int s_FClientChatMediaFilterId = 0;
		DoButton_CheckBoxAutoVMarginAndSet(&s_FClientChatMediaFilterId, "Filtro estricto de dominios permitidos (HTTPS)", &g_Config.m_BcChatMediaContentFilter, &Row, LineSize);

		Card.HSplitTop(16.0f, nullptr, &Card);
		Card.HSplitTop(LineSize, &Row, &Card);
		char aVer[64];
		str_format(aVer, sizeof(aVer), "Versión actual: fClient %s", BESTCLIENT_VERSION);
		Ui()->DoLabel(&Row, aVer, 12.0f, TEXTALIGN_ML);

#if defined(CONF_AUTOUPDATE)
		Card.HSplitTop(MarginSmall, nullptr, &Card);
		Card.HSplitTop(26.0f, &Row, &Card);
		static CButtonContainer s_CheckUpdateBtn;
		if(DoButton_Menu(&s_CheckUpdateBtn, "Buscar actualizaciones", 0, &Row, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 5.0f, 0.0f, ColorRGBA(0.2f, 0.55f, 0.3f, 0.65f)))
			Updater()->CheckForUpdate();
#endif
	}
}

void CMenus::RenderSettingsFClientInfo(CUIRect MainView)
{
	const float LineSize = 20.0f;
	const float MarginSmall = 5.0f;
	const float MarginBetweenViews = 30.0f;
	const float HeadlineFontSize = 20.0f;
	const float HeadlineHeight = HeadlineFontSize;

	CUIRect LeftView, RightView, Button, Label, LowerLeftView;
	MainView.VSplitMid(&LeftView, &RightView, MarginBetweenViews);
	LeftView.VSplitLeft(MarginSmall, nullptr, &LeftView);
	RightView.VSplitRight(MarginSmall, &RightView, nullptr);
	LeftView.HSplitMid(&LeftView, &LowerLeftView, 0.0f);

	// --- Enlaces de FClient ---
	LeftView.HSplitTop(HeadlineHeight, &Label, &LeftView);
	Ui()->DoLabel(&Label, "Enlaces de FClient", HeadlineFontSize, TEXTALIGN_ML);
	LeftView.HSplitTop(MarginSmall, nullptr, &LeftView);

	static CButtonContainer s_GithubButton, s_ReleasesButton;
	CUIRect ButtonLeft, ButtonRight;

	LeftView.HSplitTop(LineSize * 2.0f, &Button, &LeftView);
	Button.VSplitMid(&ButtonLeft, &ButtonRight, MarginSmall);
	if(DoButtonLineSize_Menu(&s_GithubButton, "GitHub", 0, &ButtonLeft, LineSize, false, nullptr, IGraphics::CORNER_ALL, 5.0f, 0.0f, ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f)))
		Client()->ViewLink("https://github.com/qqaston/fClient-DDNet");
	if(DoButtonLineSize_Menu(&s_ReleasesButton, "Releases", 0, &ButtonRight, LineSize, false, nullptr, IGraphics::CORNER_ALL, 5.0f, 0.0f, ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f)))
		Client()->ViewLink("https://github.com/qqaston/fClient-DDNet/releases/latest");

#if defined(CONF_AUTOUPDATE)
	LeftView.HSplitTop(MarginSmall, nullptr, &LeftView);
	LeftView.HSplitTop(LineSize * 2.0f, &Button, &LeftView);
	static CButtonContainer s_CheckUpdateButton;
	if(DoButtonLineSize_Menu(&s_CheckUpdateButton, "Buscar actualización", 0, &Button, LineSize, false, nullptr, IGraphics::CORNER_ALL, 5.0f, 0.0f, ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f)))
		Updater()->CheckForUpdate();
#endif

	// --- Archivos de Configuración (anclado abajo a la izquierda) ---
	LeftView = LowerLeftView;
	LeftView.HSplitBottom(LineSize * 2.0f + MarginSmall * 2.0f + HeadlineFontSize, nullptr, &LeftView);
	LeftView.HSplitTop(HeadlineHeight, &Label, &LeftView);
	Ui()->DoLabel(&Label, "Archivos de Configuración", HeadlineFontSize, TEXTALIGN_ML);
	LeftView.HSplitTop(MarginSmall, nullptr, &LeftView);

	char aBuf[128 + IO_MAX_PATH_LENGTH];
	LeftView.HSplitTop(LineSize * 2.0f, &Button, &LeftView);
	CUIRect ButtonMid;
	Button.VSplitLeft(Button.w * 0.34f, &ButtonLeft, &Button);
	Button.VSplitLeft(MarginSmall, nullptr, &Button);
	Button.VSplitMid(&ButtonMid, &ButtonRight, MarginSmall);

	static CButtonContainer s_SavedMapsCfgBtn, s_NotesCfgBtn, s_ConfigDirBtn;
	if(DoButtonLineSize_Menu(&s_SavedMapsCfgBtn, "saved_maps.cfg", 0, &ButtonLeft, LineSize, false, nullptr, IGraphics::CORNER_ALL, 5.0f, 0.0f, ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f)))
	{
		Storage()->GetCompletePath(IStorage::TYPE_SAVE, "saved_maps.cfg", aBuf, sizeof(aBuf));
		Client()->ViewFile(aBuf);
	}
	if(DoButtonLineSize_Menu(&s_NotesCfgBtn, "notes.cfg", 0, &ButtonMid, LineSize, false, nullptr, IGraphics::CORNER_ALL, 5.0f, 0.0f, ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f)))
	{
		Storage()->GetCompletePath(IStorage::TYPE_SAVE, "notes.cfg", aBuf, sizeof(aBuf));
		Client()->ViewFile(aBuf);
	}
	if(DoButtonLineSize_Menu(&s_ConfigDirBtn, "Carpeta config", 0, &ButtonRight, LineSize, false, nullptr, IGraphics::CORNER_ALL, 5.0f, 0.0f, ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f)))
	{
		Storage()->GetCompletePath(IStorage::TYPE_SAVE, "", aBuf, sizeof(aBuf));
		Client()->ViewFile(aBuf);
	}

	// --- Información y Créditos ---
	RightView.HSplitTop(HeadlineHeight, &Label, &RightView);
	Ui()->DoLabel(&Label, "Información de FClient", HeadlineFontSize, TEXTALIGN_ML);
	RightView.HSplitTop(MarginSmall, nullptr, &RightView);

	RightView.HSplitTop(20.0f, &Label, &RightView);
	char aVerText[64];
	str_format(aVerText, sizeof(aVerText), "FClient v%s", BESTCLIENT_VERSION);
	TextRender()->TextColor(ColorRGBA(0.45f, 0.85f, 1.0f, 1.0f));
	Ui()->DoLabel(&Label, aVerText, 14.0f, TEXTALIGN_ML);
	TextRender()->TextColor(TextRender()->DefaultTextColor());

	RightView.HSplitTop(MarginSmall, nullptr, &RightView);
	CUIRect DescRect;
	RightView.HSplitTop(54.0f, &DescRect, &RightView);
	SLabelProperties DescProps;
	DescProps.m_MaxWidth = DescRect.w;
	TextRender()->TextColor(ColorRGBA(0.85f, 0.88f, 0.92f, 0.95f));
	Ui()->DoLabel(&DescRect, "Launcher y cliente personalizado de DDNet con guardado de mapas (.cfg), vista previa interactiva y mejoras en votación.", 12.0f, TEXTALIGN_ML, DescProps);
	TextRender()->TextColor(TextRender()->DefaultTextColor());

	RightView.HSplitTop(12.0f, nullptr, &RightView);
	RightView.HSplitTop(HeadlineHeight, &Label, &RightView);
	Ui()->DoLabel(&Label, "Creador / Créditos", HeadlineFontSize, TEXTALIGN_ML);
	RightView.HSplitTop(MarginSmall, nullptr, &RightView);

	const float TeeSize = 64.0f;
	const float DevNameFontSize = 22.0f;
	const float CardSize = TeeSize + MarginSmall * 2.0f;
	CUIRect DevCardRect, TeeRect, InfoCol, NameRow, SubRow;
	RightView.HSplitTop(CardSize, &DevCardRect, &RightView);
	DevCardRect.VSplitLeft(CardSize, &TeeRect, &InfoCol);
	InfoCol.HMargin(12.0f, &InfoCol);
	InfoCol.HSplitTop(28.0f, &NameRow, &SubRow);

	NameRow.VSplitLeft(TextRender()->TextWidth(DevNameFontSize, "Fachita"), &Label, &Button);
	Button.VSplitLeft(MarginSmall, nullptr, &Button);
	Button.w = DevNameFontSize;
	Button.h = DevNameFontSize;
	Button.y = Label.y + (Label.h / 2.0f - Button.h / 2.0f);
	Ui()->DoLabel(&Label, "Fachita", DevNameFontSize, TEXTALIGN_ML);
	static CButtonContainer s_CreatorLinkBtn;
	if(Ui()->DoButton_FontIcon(&s_CreatorLinkBtn, FontIcon::ARROW_UP_RIGHT_FROM_SQUARE, 0, &Button, IGraphics::CORNER_ALL))
		Client()->ViewLink("https://github.com/qqaston");
	RenderDevSkin(TeeRect.Center(), TeeSize, "mermydon_glow", "default", true, 255, 9109329, 0, false, true);

	TextRender()->TextColor(ColorRGBA(0.75f, 0.8f, 0.85f, 0.9f));
	Ui()->DoLabel(&SubRow, "Creador y mantenedor de FClient", 11.5f, TEXTALIGN_ML);
	TextRender()->TextColor(TextRender()->DefaultTextColor());

	RightView.HSplitBottom(22.0f, nullptr, &Label);
	TextRender()->TextColor(ColorRGBA(0.7f, 0.74f, 0.8f, 0.85f));
	Ui()->DoLabel(&Label, "Basado en DDNet, TClient y BestClient.", 11.5f, TEXTALIGN_ML);
	TextRender()->TextColor(TextRender()->DefaultTextColor());
}

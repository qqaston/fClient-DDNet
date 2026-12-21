/* Copyright © 2026 FClient / BestProject Team */
#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_RECENT_MAPS_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_RECENT_MAPS_H

#include <engine/console.h>

#include <game/client/component.h>

#include <cstdint>
#include <string>
#include <vector>

/**
 * Tracks up to 30 recently played maps and their server metadata in recent_maps.cfg.
 */
class CRecentMaps : public CComponent
{
public:
	struct SRecentMapEntry
	{
		std::string m_MapName;
		std::string m_ServerName;
		std::string m_ServerAddress;
		int64_t m_LastPlayedAt = 0;
	};

	static constexpr const char *CONFIG_FILENAME = "recent_maps.cfg";
	static constexpr size_t MAX_RECENT_MAPS = 30;

	int Sizeof() const override { return sizeof(*this); }

	void OnInit() override;
	void OnConsoleInit() override;
	void OnMapLoad() override;
	void OnUpdate() override;
	void OnShutdown() override;

	const std::vector<SRecentMapEntry> &Entries() const { return m_vEntries; }
	void RecordMap(const char *pMapName, const char *pServerName, const char *pServerAddress, int64_t PlayedAt = 0);
	void Clear();

private:
	std::vector<SRecentMapEntry> m_vEntries;
	bool m_LoadingConfig = false;

	void Load();
	void Save() const;

	static void ConAddRecentMap(IConsole::IResult *pResult, void *pUserData);
	static void ConClearRecentMaps(IConsole::IResult *pResult, void *pUserData);
};

#endif

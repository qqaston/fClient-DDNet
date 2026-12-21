/* Copyright © 2026 FClient / BestProject Team */
#include "recent_maps.h"

#include <base/io.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/client.h>
#include <engine/console.h>
#include <engine/map.h>
#include <engine/serverbrowser.h>
#include <engine/storage.h>

#include <game/client/gameclient.h>

#include <algorithm>
#include <cstdlib>
#include <ctime>

namespace
{
std::string TrimRecentStr(const char *pStr)
{
	if(!pStr)
		return {};
	const char *pStart = pStr;
	while(*pStart && (*pStart == ' ' || *pStart == '\t' || *pStart == '\r' || *pStart == '\n'))
		++pStart;
	const char *pEnd = pStart + str_length(pStart);
	while(pEnd > pStart && (pEnd[-1] == ' ' || pEnd[-1] == '\t' || pEnd[-1] == '\r' || pEnd[-1] == '\n'))
		--pEnd;
	return std::string(pStart, pEnd);
}

void AppendEscapedQuoted(char *pBuf, size_t BufSize, const char *pStr)
{
	str_append(pBuf, "\"", BufSize);
	char *pDst = pBuf + str_length(pBuf);
	str_escape(&pDst, pStr, pBuf + BufSize - 2);
	str_append(pBuf, "\"", BufSize);
}
}

void CRecentMaps::OnInit()
{
	Load();
}

void CRecentMaps::OnConsoleInit()
{
	Console()->Register("add_recent_map", "s[map] ?s[server] ?s[address] ?s[played_at]", CFGFLAG_CLIENT, ConAddRecentMap, this, "Add a recent map entry to recent_maps.cfg");
	Console()->Register("clear_recent_maps", "", CFGFLAG_CLIENT, ConClearRecentMaps, this, "Clear recent map history");
}

void CRecentMaps::OnMapLoad()
{
	if(Client()->State() == IClient::STATE_DEMOPLAYBACK)
		return;

	const char *pMapName = GameClient()->Map() ? GameClient()->Map()->BaseName() : "";
	if(!pMapName || pMapName[0] == '\0')
		pMapName = Client()->ServerInfo().m_aMap;
	if(!pMapName || pMapName[0] == '\0')
		return;

	const char *pServerName = Client()->ServerInfo().m_aName;
	const char *pServerAddress = Client()->ConnectAddressString();
	RecordMap(pMapName, pServerName, pServerAddress, static_cast<int64_t>(std::time(nullptr)));
}

void CRecentMaps::OnUpdate()
{
	if(Client()->State() != IClient::STATE_ONLINE || m_vEntries.empty())
		return;

	const char *pMapName = GameClient()->Map() ? GameClient()->Map()->BaseName() : "";
	if(!pMapName || pMapName[0] == '\0')
		pMapName = Client()->ServerInfo().m_aMap;
	if(!pMapName || pMapName[0] == '\0')
		return;

	auto &Front = m_vEntries.front();
	if(str_comp_nocase(Front.m_MapName.c_str(), pMapName) != 0)
		return;

	bool Updated = false;
	const std::string ServerName = TrimRecentStr(Client()->ServerInfo().m_aName);
	if(Front.m_ServerName.empty() && !ServerName.empty())
	{
		Front.m_ServerName = ServerName;
		Updated = true;
	}
	const std::string ServerAddr = TrimRecentStr(Client()->ConnectAddressString());
	if(Front.m_ServerAddress.empty() && !ServerAddr.empty())
	{
		Front.m_ServerAddress = ServerAddr;
		Updated = true;
	}
	if(Updated)
		Save();
}

void CRecentMaps::OnShutdown()
{
	Save();
}

void CRecentMaps::ConAddRecentMap(IConsole::IResult *pResult, void *pUserData)
{
	auto *pSelf = static_cast<CRecentMaps *>(pUserData);
	const char *pMapName = pResult->GetString(0);
	const char *pServerName = pResult->NumArguments() > 1 ? pResult->GetString(1) : "";
	const char *pServerAddr = pResult->NumArguments() > 2 ? pResult->GetString(2) : "";
	int64_t PlayedAt = 0;
	if(pResult->NumArguments() > 3)
		PlayedAt = std::strtoll(pResult->GetString(3), nullptr, 10);
	pSelf->RecordMap(pMapName, pServerName, pServerAddr, PlayedAt);
}

void CRecentMaps::ConClearRecentMaps(IConsole::IResult *pResult, void *pUserData)
{
	static_cast<CRecentMaps *>(pUserData)->Clear();
}

void CRecentMaps::RecordMap(const char *pMapName, const char *pServerName, const char *pServerAddress, int64_t PlayedAt)
{
	std::string CleanMap = TrimRecentStr(pMapName);
	if(CleanMap.empty())
		return;

	SRecentMapEntry Entry;
	Entry.m_MapName = std::move(CleanMap);
	Entry.m_ServerName = TrimRecentStr(pServerName);
	Entry.m_ServerAddress = TrimRecentStr(pServerAddress);
	Entry.m_LastPlayedAt = PlayedAt > 0 ? PlayedAt : static_cast<int64_t>(std::time(nullptr));

	if(m_LoadingConfig)
	{
		for(const auto &Existing : m_vEntries)
		{
			if(str_comp_nocase(Existing.m_MapName.c_str(), Entry.m_MapName.c_str()) == 0)
				return;
		}
		if(m_vEntries.size() < MAX_RECENT_MAPS)
			m_vEntries.push_back(std::move(Entry));
		return;
	}

	m_vEntries.erase(
		std::remove_if(m_vEntries.begin(), m_vEntries.end(), [&](const SRecentMapEntry &Existing) {
			return str_comp_nocase(Existing.m_MapName.c_str(), Entry.m_MapName.c_str()) == 0;
		}),
		m_vEntries.end());

	m_vEntries.insert(m_vEntries.begin(), std::move(Entry));
	if(m_vEntries.size() > MAX_RECENT_MAPS)
		m_vEntries.resize(MAX_RECENT_MAPS);
	Save();
}

void CRecentMaps::Clear()
{
	if(m_vEntries.empty())
		return;
	m_vEntries.clear();
	if(!m_LoadingConfig)
		Save();
}

void CRecentMaps::Load()
{
	m_vEntries.clear();
	if(Storage()->FileExists(CONFIG_FILENAME, IStorage::TYPE_ALL))
	{
		m_LoadingConfig = true;
		Console()->ExecuteFile(CONFIG_FILENAME, IConsole::CLIENT_ID_UNSPECIFIED, false, IStorage::TYPE_ALL);
		m_LoadingConfig = false;
	}
}

void CRecentMaps::Save() const
{
	if(m_LoadingConfig)
		return;

	IOHANDLE File = Storage()->OpenFile(CONFIG_FILENAME, IOFLAG_WRITE, IStorage::TYPE_SAVE);
	if(!File)
		return;

	const auto WriteLine = [&](const char *pLine) {
		io_write(File, pLine, str_length(pLine));
		io_write_newline(File);
	};

	WriteLine("# fClient Recent Maps");
	for(const auto &Entry : m_vEntries)
	{
		char aLine[IConsole::CMDLINE_LENGTH];
		str_copy(aLine, "add_recent_map ");
		AppendEscapedQuoted(aLine, sizeof(aLine), Entry.m_MapName.c_str());
		str_append(aLine, " ");
		AppendEscapedQuoted(aLine, sizeof(aLine), Entry.m_ServerName.c_str());
		str_append(aLine, " ");
		AppendEscapedQuoted(aLine, sizeof(aLine), Entry.m_ServerAddress.c_str());
		char aTs[48];
		str_format(aTs, sizeof(aTs), " \"%lld\"", static_cast<long long>(Entry.m_LastPlayedAt));
		str_append(aLine, aTs);
		WriteLine(aLine);
	}

	io_close(File);
}

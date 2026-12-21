/* Copyright © 2026 BestProject Team */
#include "cache_path.h"

#include <base/io.h>
#include <base/str.h>
#include <base/windows.h>

#include <engine/storage.h>

#include <cstring>

#if defined(CONF_FAMILY_WINDOWS)
#include <windows.h>
#else
#include <cerrno>
#include <sys/stat.h>
#endif

namespace
{
	bool IsSafeComponent(const char *pPath, bool Directory, bool AllowMissing)
	{
#if defined(CONF_FAMILY_WINDOWS)
		const auto WidePath = windows_utf8_to_wide(pPath);
		const DWORD Attributes = GetFileAttributesW(WidePath.c_str());
		if(Attributes == INVALID_FILE_ATTRIBUTES)
			return AllowMissing && GetLastError() == ERROR_FILE_NOT_FOUND;
		return !(Attributes & FILE_ATTRIBUTE_REPARSE_POINT) && ((Attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) == Directory;
#else
		struct stat Stat;
		if(lstat(pPath, &Stat) != 0)
			return AllowMissing && errno == ENOENT;
		return Directory ? S_ISDIR(Stat.st_mode) : S_ISREG(Stat.st_mode);
#endif
	}
}

bool BestClient::IsSafeCachePath(IStorage *pStorage, int StorageType, const char *pPath, bool ForDownload)
{
	if(!pStorage || !pPath || pPath[0] == '\0' || pPath[0] == '/')
		return false;

	// Split relative path into safe segments (at least dir/file, at most 4 segments, e.g. downloadedmaps/previews/foo.map)
	constexpr int MAX_SEGMENTS = 4;
	const char *apSegStart[MAX_SEGMENTS];
	size_t aSegLen[MAX_SEGMENTS];
	int NumSegments = 0;

	const char *pCur = pPath;
	while(true)
	{
		if(NumSegments >= MAX_SEGMENTS)
			return false;
		const char *pSlash = std::strchr(pCur, '/');
		const size_t Len = pSlash ? (size_t)(pSlash - pCur) : std::strlen(pCur);
		if(Len == 0)
			return false;
		apSegStart[NumSegments] = pCur;
		aSegLen[NumSegments] = Len;
		++NumSegments;
		if(!pSlash)
			break;
		pCur = pSlash + 1;
	}
	if(NumSegments < 2)
		return false;

	char aSegment[IO_MAX_PATH_LENGTH];
	for(int i = 0; i < NumSegments; ++i)
	{
		if(aSegLen[i] >= sizeof(aSegment))
			return false;
		str_truncate(aSegment, sizeof(aSegment), apSegStart[i], aSegLen[i]);
		if(!str_valid_filename(aSegment))
			return false;
	}

	// Verify first directory and every intermediate directory component (no symlinks / reparse points)
	char aFullPath[IO_MAX_PATH_LENGTH];
	str_truncate(aSegment, sizeof(aSegment), apSegStart[0], aSegLen[0]);
	pStorage->GetCompletePath(StorageType, aSegment, aFullPath, sizeof(aFullPath));
	if(!IsSafeComponent(aFullPath, true, false))
		return false;

	for(int i = 1; i < NumSegments - 1; ++i)
	{
		str_truncate(aSegment, sizeof(aSegment), apSegStart[i], aSegLen[i]);
		if(str_length(aFullPath) + 1 + (int)aSegLen[i] >= (int)sizeof(aFullPath))
			return false;
		str_append(aFullPath, "/");
		str_append(aFullPath, aSegment);
		if(!IsSafeComponent(aFullPath, true, false))
			return false;
	}

	// Verify final filename component
	str_truncate(aSegment, sizeof(aSegment), apSegStart[NumSegments - 1], aSegLen[NumSegments - 1]);
	if(str_length(aFullPath) + 1 + (int)aSegLen[NumSegments - 1] >= (int)sizeof(aFullPath))
		return false;
	str_append(aFullPath, "/");
	str_append(aFullPath, aSegment);
	if(!IsSafeComponent(aFullPath, false, ForDownload))
		return false;
	if(!ForDownload)
		return true;

	char aSuffix[32];
	IStorage::FormatTmpPath(aSuffix, sizeof(aSuffix), "");
	if(str_length(aFullPath) + str_length(aSuffix) >= (int)sizeof(aFullPath))
		return false;
	str_append(aFullPath, aSuffix);
	return IsSafeComponent(aFullPath, false, true);
}

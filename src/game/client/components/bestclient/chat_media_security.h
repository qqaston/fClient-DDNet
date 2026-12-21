/* Copyright © 2026 FClient / BestProject Team */
#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_CHAT_MEDIA_SECURITY_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_CHAT_MEDIA_SECURITY_H

#include <base/str.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <string>

namespace ChatMediaSecurity
{
	constexpr const char *DEFAULT_ALLOWED_DOMAINS = "tenor.com; imgur.com; giphy.com";
	constexpr size_t MAX_URL_LENGTH = 240;
	constexpr size_t MAX_MEDIA_RESPONSE_BYTES = 10ull * 1024ull * 1024ull;
	constexpr size_t MAX_HTML_RESPONSE_BYTES = 512ull * 1024ull;
	constexpr unsigned MAX_UNTRUSTED_DIMENSION = 2048;
	constexpr size_t MAX_UNTRUSTED_SINGLE_FRAME_BYTES = 16ull * 1024ull * 1024ull;
	constexpr int MAX_REDIRECT_HOPS = 2;

	enum class EMediaPayloadKind
	{
		UNKNOWN = 0,
		PHOTO,
		ANIMATED,
		VIDEO,
	};

	inline bool IsPublicIpv4(uint32_t AddrHostOrder)
	{
		const uint8_t A = (AddrHostOrder >> 24) & 0xFF;
		const uint8_t B = (AddrHostOrder >> 16) & 0xFF;
		const uint8_t C = (AddrHostOrder >> 8) & 0xFF;
		// 0.0.0.0/8 (unspecified / "this network")
		if(A == 0)
			return false;
		// 10.0.0.0/8 (RFC1918 private)
		if(A == 10)
			return false;
		// 100.64.0.0/10 (RFC6598 CGNAT)
		if(A == 100 && B >= 64 && B <= 127)
			return false;
		// 127.0.0.0/8 (loopback)
		if(A == 127)
			return false;
		// 169.254.0.0/16 (link-local / cloud metadata)
		if(A == 169 && B == 254)
			return false;
		// 172.16.0.0/12 (RFC1918 private)
		if(A == 172 && B >= 16 && B <= 31)
			return false;
		// 192.0.0.0/24 (IETF protocol assignments)
		if(A == 192 && B == 0 && C == 0)
			return false;
		// 192.0.2.0/24 (TEST-NET-1)
		if(A == 192 && B == 0 && C == 2)
			return false;
		// 192.88.99.0/24 (deprecated 6to4 relay)
		if(A == 192 && B == 88 && C == 99)
			return false;
		// 192.168.0.0/16 (RFC1918 private)
		if(A == 192 && B == 168)
			return false;
		// 198.18.0.0/15 (benchmarking)
		if(A == 198 && (B == 18 || B == 19))
			return false;
		// 198.51.100.0/24 (TEST-NET-2)
		if(A == 198 && B == 51 && C == 100)
			return false;
		// 203.0.113.0/24 (TEST-NET-3)
		if(A == 203 && B == 0 && C == 113)
			return false;
		// 224.0.0.0/4 (multicast) and 240.0.0.0/4 (reserved / broadcast)
		if(A >= 224)
			return false;
		return true;
	}

	inline bool IsPublicIpv6(const uint8_t aAddr[16])
	{
		if(!aAddr)
			return false;

		bool AllZero = true;
		for(int i = 0; i < 16; ++i)
		{
			if(aAddr[i] != 0)
			{
				AllZero = false;
				break;
			}
		}
		// ::/128 (unspecified)
		if(AllZero)
			return false;

		// ::1/128 (loopback)
		bool Loopback = true;
		for(int i = 0; i < 15; ++i)
		{
			if(aAddr[i] != 0)
			{
				Loopback = false;
				break;
			}
		}
		if(Loopback && aAddr[15] == 1)
			return false;

		// ::ffff:0:0/96 (IPv4-mapped IPv6)
		bool IsV4Mapped = true;
		for(int i = 0; i < 10; ++i)
		{
			if(aAddr[i] != 0)
			{
				IsV4Mapped = false;
				break;
			}
		}
		if(IsV4Mapped && aAddr[10] == 0xFF && aAddr[11] == 0xFF)
		{
			const uint32_t V4 = (uint32_t(aAddr[12]) << 24) | (uint32_t(aAddr[13]) << 16) | (uint32_t(aAddr[14]) << 8) | uint32_t(aAddr[15]);
			return IsPublicIpv4(V4);
		}

		// 64:ff9b::/96 (NAT64 well-known prefix)
		if(aAddr[0] == 0x00 && aAddr[1] == 0x64 && aAddr[2] == 0xFF && aAddr[3] == 0x9B)
		{
			bool Nat64ZeroPad = true;
			for(int i = 4; i < 12; ++i)
			{
				if(aAddr[i] != 0)
				{
					Nat64ZeroPad = false;
					break;
				}
			}
			if(Nat64ZeroPad)
			{
				const uint32_t V4 = (uint32_t(aAddr[12]) << 24) | (uint32_t(aAddr[13]) << 16) | (uint32_t(aAddr[14]) << 8) | uint32_t(aAddr[15]);
				return IsPublicIpv4(V4);
			}
		}

		// fc00::/7 (Unique Local Address)
		if((aAddr[0] & 0xFE) == 0xFC)
			return false;
		// fe80::/10 (Link-Local)
		if(aAddr[0] == 0xFE && (aAddr[1] & 0xC0) == 0x80)
			return false;
		// fec0::/10 (deprecated Site-Local)
		if(aAddr[0] == 0xFE && (aAddr[1] & 0xC0) == 0xC0)
			return false;
		// ff00::/8 (Multicast)
		if(aAddr[0] == 0xFF)
			return false;
		// 2001:db8::/32 (Documentation)
		if(aAddr[0] == 0x20 && aAddr[1] == 0x01 && aAddr[2] == 0x0D && aAddr[3] == 0xB8)
			return false;
		return true;
	}

	inline std::string ToLowerAscii(std::string Value)
	{
		std::transform(Value.begin(), Value.end(), Value.begin(), [](unsigned char c) { return (char)std::tolower(c); });
		return Value;
	}

	inline std::string TrimAscii(std::string Value)
	{
		while(!Value.empty() && std::isspace((unsigned char)Value.front()))
			Value.erase(Value.begin());
		while(!Value.empty() && std::isspace((unsigned char)Value.back()))
			Value.pop_back();
		return Value;
	}

	inline bool IsValidDnsHostname(const std::string &HostLower)
	{
		if(HostLower.empty() || HostLower.size() > 253)
			return false;
		if(HostLower.front() == '.' || HostLower.back() == '.')
			return false;

		size_t LabelLen = 0;
		bool PrevDot = false;
		for(unsigned char c : HostLower)
		{
			if(c == '.')
			{
				if(PrevDot || LabelLen == 0 || LabelLen > 63)
					return false;
				PrevDot = true;
				LabelLen = 0;
				continue;
			}
			if(!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'))
				return false;
			if(LabelLen == 0 && c == '-')
				return false;
			PrevDot = false;
			++LabelLen;
		}
		if(PrevDot || LabelLen == 0 || LabelLen > 63)
			return false;

		// Reject IPv4 literals, decimal/octal/hex encoded IP hosts, and single-label hosts (e.g. "localhost")
		const size_t LastDot = HostLower.rfind('.');
		if(LastDot == std::string::npos)
			return false;
		const std::string Tld = HostLower.substr(LastDot + 1);
		if(Tld.size() < 2)
			return false;
		bool TldHasAlpha = false;
		for(unsigned char c : Tld)
		{
			if(c >= 'a' && c <= 'z')
			{
				TldHasAlpha = true;
				break;
			}
		}
		if(!TldHasAlpha)
			return false;
		if(HostLower == "localhost" || (HostLower.size() > 10 && HostLower.compare(HostLower.size() - 10, 10, ".localhost") == 0))
			return false;
		if(HostLower.size() > 6 && HostLower.compare(HostLower.size() - 6, 6, ".local") == 0)
			return false;
		if(HostLower.size() > 9 && HostLower.compare(HostLower.size() - 9, 9, ".internal") == 0)
			return false;
		return true;
	}

	/**
	 * Strict RFC-3986 URL gate for untrusted chat media URLs:
	 * - HTTPS only (rejects http://, file://, data:, etc.)
	 * - Length <= MAX_URL_LENGTH, no control chars, no spaces, no backslashes, no fragments
	 * - No userinfo (@) in authority (prevents https://tenor.com@evil.com confusion)
	 * - Default port 443 only (no arbitrary ports)
	 * - Valid public-style DNS hostname (rejects IPv4/IPv6/decimal/hex literals & localhost)
	 */
	inline bool ValidateUrl(const char *pUrl, std::string &OutHostLower)
	{
		OutHostLower.clear();
		if(!pUrl || pUrl[0] == '\0')
			return false;

		const std::string Url(pUrl);
		if(Url.size() > MAX_URL_LENGTH)
			return false;

		// Case-insensitive HTTPS scheme requirement
		if(Url.size() < 9 || ToLowerAscii(Url.substr(0, 8)) != "https://")
			return false;

		for(unsigned char c : Url)
		{
			if(c <= 0x20 || c >= 0x7F || c == '\\' || c == '#')
				return false;
		}

		const size_t AuthStart = 8;
		const size_t AuthEnd = Url.find_first_of("/?", AuthStart);
		const std::string Authority = Url.substr(AuthStart, AuthEnd == std::string::npos ? std::string::npos : AuthEnd - AuthStart);
		if(Authority.empty())
			return false;

		// Block userinfo bypasses (https://trusted.com@attacker.com/...)
		if(Authority.find('@') != std::string::npos)
			return false;
		// Block IPv6 literals
		if(Authority.find('[') != std::string::npos || Authority.find(']') != std::string::npos)
			return false;

		std::string Host = Authority;
		const size_t ColonPos = Authority.find(':');
		if(ColonPos != std::string::npos)
		{
			// Only allow explicit :443
			if(Authority.find(':', ColonPos + 1) != std::string::npos)
				return false;
			const std::string Port = Authority.substr(ColonPos + 1);
			if(Port != "443")
				return false;
			Host = Authority.substr(0, ColonPos);
		}

		Host = ToLowerAscii(Host);
		if(!IsValidDnsHostname(Host))
			return false;

		OutHostLower = std::move(Host);
		return true;
	}

	inline std::string NormalizeDomainEntry(std::string Domain)
	{
		Domain = TrimAscii(ToLowerAscii(std::move(Domain)));
		const size_t SchemePos = Domain.find("://");
		if(SchemePos != std::string::npos)
			Domain = Domain.substr(SchemePos + 3);
		const size_t AtPos = Domain.rfind('@');
		if(AtPos != std::string::npos)
			Domain = Domain.substr(AtPos + 1);
		const size_t CutPos = Domain.find_first_of("/?#:");
		if(CutPos != std::string::npos)
			Domain.resize(CutPos);
		while(!Domain.empty() && Domain.front() == '.')
			Domain.erase(Domain.begin());
		while(!Domain.empty() && Domain.back() == '.')
			Domain.pop_back();
		return Domain;
	}

	inline bool HostMatchesAllowlist(const std::string &HostLower, const char *pList, bool &HasDomains)
	{
		HasDomains = false;
		if(!pList || pList[0] == '\0')
			return false;

		const char *pCur = pList;
		while(true)
		{
			const char *pSep = str_find(pCur, ";");
			const size_t Len = pSep ? (size_t)(pSep - pCur) : (size_t)str_length(pCur);
			const std::string Domain = NormalizeDomainEntry(std::string(pCur, Len));
			if(!Domain.empty())
			{
				HasDomains = true;
				if(HostLower == Domain)
					return true;
				if(HostLower.size() > Domain.size())
				{
					const size_t Start = HostLower.size() - Domain.size();
					if(HostLower.compare(Start, Domain.size(), Domain) == 0 && HostLower[Start - 1] == '.')
						return true;
				}
			}
			if(!pSep)
				break;
			pCur = pSep + 1;
		}
		return false;
	}

	inline bool IsAllowedHost(const std::string &HostLower, const char *pConfiguredList, bool EnforceFilter)
	{
		if(!IsValidDnsHostname(HostLower))
			return false;
		if(!EnforceFilter)
			return true;

		bool HasConfigured = false;
		if(HostMatchesAllowlist(HostLower, pConfiguredList, HasConfigured))
			return true;
		if(HasConfigured)
			return false;

		bool HasDefault = false;
		return HostMatchesAllowlist(HostLower, DEFAULT_ALLOWED_DOMAINS, HasDefault);
	}

	inline bool IsAllowedContentType(const std::string &RawContentType, bool AllowHtml, bool &OutIsHtml)
	{
		OutIsHtml = false;
		if(RawContentType.empty())
			return false;
		std::string Mime = RawContentType;
		const size_t Semi = Mime.find(';');
		if(Semi != std::string::npos)
			Mime.resize(Semi);
		Mime = TrimAscii(ToLowerAscii(std::move(Mime)));

		if(Mime == "image/png" || Mime == "image/jpeg" || Mime == "image/jpg" || Mime == "image/gif" ||
			Mime == "image/webp" || Mime == "video/mp4" || Mime == "video/webm")
			return true;
		if(AllowHtml && (Mime == "text/html" || Mime == "application/xhtml+xml"))
		{
			OutIsHtml = true;
			return true;
		}
		return false;
	}

	inline bool IsBoundedPngHeader(const unsigned char *pData, size_t Size, unsigned MaxSide = MAX_UNTRUSTED_DIMENSION, size_t MaxSingleFrameBytes = MAX_UNTRUSTED_SINGLE_FRAME_BYTES)
	{
		static constexpr unsigned char aPngSigAndIhdr[16] = {
			0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n',
			0x00, 0x00, 0x00, 0x0d, 'I', 'H', 'D', 'R',
		};
		if(!pData || Size < 33 || std::memcmp(pData, aPngSigAndIhdr, sizeof(aPngSigAndIhdr)) != 0)
			return false;
		const auto ReadU32Be = [](const unsigned char *pBytes) -> uint32_t {
			return (uint32_t(pBytes[0]) << 24) | (uint32_t(pBytes[1]) << 16) | (uint32_t(pBytes[2]) << 8) | uint32_t(pBytes[3]);
		};
		const uint32_t Width = ReadU32Be(pData + 16);
		const uint32_t Height = ReadU32Be(pData + 20);
		if(Width == 0 || Height == 0 || Width > MaxSide || Height > MaxSide)
			return false;
		const size_t Pixels = (size_t)Width * (size_t)Height;
		if(Pixels > MaxSingleFrameBytes / 4)
			return false;
		return true;
	}

	inline bool StartsWithNoCase(const unsigned char *pData, size_t Size, const char *pPrefix)
	{
		const size_t PrefixLen = std::strlen(pPrefix);
		if(!pData || Size < PrefixLen)
			return false;
		for(size_t i = 0; i < PrefixLen; ++i)
		{
			if(std::tolower(pData[i]) != std::tolower((unsigned char)pPrefix[i]))
				return false;
		}
		return true;
	}

	/**
	 * Strict magic-byte classification for untrusted payloads.
	 * Explicitly rejects playlist/concat/SVG/HTML payloads and NEVER falls back to VIDEO.
	 */
	inline EMediaPayloadKind DetectStrictMediaKind(const unsigned char *pData, size_t Size)
	{
		if(!pData || Size < 12)
			return EMediaPayloadKind::UNKNOWN;

		// Explicitly reject dangerous text/playlist/vector formats
		const unsigned char *pScan = pData;
		size_t Remaining = Size;
		while(Remaining > 0 && (pScan[0] == ' ' || pScan[0] == '\t' || pScan[0] == '\r' || pScan[0] == '\n'))
		{
			++pScan;
			--Remaining;
		}
		if(StartsWithNoCase(pScan, Remaining, "#extm3u") ||
			StartsWithNoCase(pScan, Remaining, "ffconcat") ||
			StartsWithNoCase(pScan, Remaining, "<svg") ||
			StartsWithNoCase(pScan, Remaining, "<?xml") ||
			StartsWithNoCase(pScan, Remaining, "<!doctype html") ||
			StartsWithNoCase(pScan, Remaining, "<html"))
			return EMediaPayloadKind::UNKNOWN;

		// GIF87a / GIF89a
		if(Size >= 6 && (std::memcmp(pData, "GIF87a", 6) == 0 || std::memcmp(pData, "GIF89a", 6) == 0))
			return EMediaPayloadKind::ANIMATED;

		// WebP (RIFF....WEBP)
		if(Size >= 12 && std::memcmp(pData, "RIFF", 4) == 0 && std::memcmp(pData + 8, "WEBP", 4) == 0)
			return EMediaPayloadKind::ANIMATED;

		// PNG (must pass strict IHDR dimension & byte bounds)
		static constexpr unsigned char aPngSig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
		if(std::memcmp(pData, aPngSig, 8) == 0)
			return IsBoundedPngHeader(pData, Size) ? EMediaPayloadKind::PHOTO : EMediaPayloadKind::UNKNOWN;

		// JPEG
		if(pData[0] == 0xFF && pData[1] == 0xD8 && pData[2] == 0xFF)
			return EMediaPayloadKind::PHOTO;

		// MP4 (ftyp box)
		if(Size >= 12 && std::memcmp(pData + 4, "ftyp", 4) == 0)
			return EMediaPayloadKind::VIDEO;

		// WebM / Matroska EBML header
		static constexpr unsigned char aEbmlSig[4] = {0x1A, 0x45, 0xDF, 0xA3};
		if(std::memcmp(pData, aEbmlSig, 4) == 0)
			return EMediaPayloadKind::VIDEO;

		return EMediaPayloadKind::UNKNOWN;
	}

	inline bool ResolveAndValidateRedirect(const char *pBaseUrl, const std::string &RawLocation, const char *pConfiguredAllowlist, bool EnforceFilter, std::string &OutResolvedUrl)
	{
		OutResolvedUrl.clear();
		const std::string Location = TrimAscii(RawLocation);
		if(Location.empty() || !pBaseUrl)
			return false;

		std::string Candidate;
		if(ToLowerAscii(Location.substr(0, 8)) == "https://")
		{
			Candidate = Location;
		}
		else if(Location.size() >= 2 && Location[0] == '/' && Location[1] == '/')
		{
			Candidate = "https:" + Location;
		}
		else if(Location[0] == '/')
		{
			const std::string Base(pBaseUrl);
			const size_t PathStart = Base.find('/', 8);
			const std::string Origin = PathStart == std::string::npos ? Base : Base.substr(0, PathStart);
			Candidate = Origin + Location;
		}
		else
		{
			// Reject http:// redirects, javascript:, data:, relative surprises, etc.
			return false;
		}

		std::string HostLower;
		if(!ValidateUrl(Candidate.c_str(), HostLower))
			return false;
		if(!IsAllowedHost(HostLower, pConfiguredAllowlist, EnforceFilter))
			return false;

		OutResolvedUrl = std::move(Candidate);
		return true;
	}
}

#endif

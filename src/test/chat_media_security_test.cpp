#include <gtest/gtest.h>

#include <game/client/components/bestclient/chat_media_security.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace
{
	uint32_t MakeIpv4(uint8_t A, uint8_t B, uint8_t C, uint8_t D)
	{
		return (uint32_t(A) << 24) | (uint32_t(B) << 16) | (uint32_t(C) << 8) | uint32_t(D);
	}

	std::array<uint8_t, 16> MakeIpv4Mapped(uint8_t A, uint8_t B, uint8_t C, uint8_t D)
	{
		return {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, A, B, C, D};
	}

	std::array<uint8_t, 16> MakeNat64(uint8_t A, uint8_t B, uint8_t C, uint8_t D)
	{
		return {0x00, 0x64, 0xFF, 0x9B, 0, 0, 0, 0, 0, 0, 0, 0, A, B, C, D};
	}

	std::vector<unsigned char> MakePngIhdr(uint32_t Width, uint32_t Height)
	{
		std::vector<unsigned char> vData = {
			0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n',
			0x00, 0x00, 0x00, 0x0d, 'I', 'H', 'D', 'R',
			uint8_t((Width >> 24) & 0xFF), uint8_t((Width >> 16) & 0xFF), uint8_t((Width >> 8) & 0xFF), uint8_t(Width & 0xFF),
			uint8_t((Height >> 24) & 0xFF), uint8_t((Height >> 16) & 0xFF), uint8_t((Height >> 8) & 0xFF), uint8_t(Height & 0xFF),
			8, 6, 0, 0, 0,
			0, 0, 0, 0,
		};
		return vData;
	}
}

TEST(ChatMediaHttpSecurity, PublicVsPrivateIpv4)
{
	EXPECT_TRUE(ChatMediaSecurity::IsPublicIpv4(MakeIpv4(1, 1, 1, 1)));
	EXPECT_TRUE(ChatMediaSecurity::IsPublicIpv4(MakeIpv4(8, 8, 8, 8)));
	EXPECT_TRUE(ChatMediaSecurity::IsPublicIpv4(MakeIpv4(142, 250, 180, 14)));

	EXPECT_FALSE(ChatMediaSecurity::IsPublicIpv4(MakeIpv4(0, 0, 0, 0)));
	EXPECT_FALSE(ChatMediaSecurity::IsPublicIpv4(MakeIpv4(10, 0, 0, 1)));
	EXPECT_FALSE(ChatMediaSecurity::IsPublicIpv4(MakeIpv4(100, 64, 0, 1)));
	EXPECT_FALSE(ChatMediaSecurity::IsPublicIpv4(MakeIpv4(127, 0, 0, 1)));
	EXPECT_FALSE(ChatMediaSecurity::IsPublicIpv4(MakeIpv4(169, 254, 169, 254)));
	EXPECT_FALSE(ChatMediaSecurity::IsPublicIpv4(MakeIpv4(172, 16, 0, 1)));
	EXPECT_FALSE(ChatMediaSecurity::IsPublicIpv4(MakeIpv4(172, 31, 255, 255)));
	EXPECT_FALSE(ChatMediaSecurity::IsPublicIpv4(MakeIpv4(192, 0, 0, 1)));
	EXPECT_FALSE(ChatMediaSecurity::IsPublicIpv4(MakeIpv4(192, 168, 1, 1)));
	EXPECT_FALSE(ChatMediaSecurity::IsPublicIpv4(MakeIpv4(198, 18, 0, 1)));
	EXPECT_FALSE(ChatMediaSecurity::IsPublicIpv4(MakeIpv4(224, 0, 0, 1)));
	EXPECT_FALSE(ChatMediaSecurity::IsPublicIpv4(MakeIpv4(255, 255, 255, 255)));
}

TEST(ChatMediaHttpSecurity, PublicVsPrivateIpv6)
{
	const std::array<uint8_t, 16> Cloudflare = {0x26, 0x06, 0x47, 0x00, 0x47, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0x11, 0x11};
	EXPECT_TRUE(ChatMediaSecurity::IsPublicIpv6(Cloudflare.data()));

	const std::array<uint8_t, 16> Unspecified = {};
	const std::array<uint8_t, 16> Loopback = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
	const std::array<uint8_t, 16> UlaFc = {0xFC, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
	const std::array<uint8_t, 16> UlaFd = {0xFD, 0x12, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
	const std::array<uint8_t, 16> LinkLocal = {0xFE, 0x80, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
	const std::array<uint8_t, 16> Multicast = {0xFF, 0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};

	EXPECT_FALSE(ChatMediaSecurity::IsPublicIpv6(Unspecified.data()));
	EXPECT_FALSE(ChatMediaSecurity::IsPublicIpv6(Loopback.data()));
	EXPECT_FALSE(ChatMediaSecurity::IsPublicIpv6(UlaFc.data()));
	EXPECT_FALSE(ChatMediaSecurity::IsPublicIpv6(UlaFd.data()));
	EXPECT_FALSE(ChatMediaSecurity::IsPublicIpv6(LinkLocal.data()));
	EXPECT_FALSE(ChatMediaSecurity::IsPublicIpv6(Multicast.data()));

	EXPECT_FALSE(ChatMediaSecurity::IsPublicIpv6(MakeIpv4Mapped(127, 0, 0, 1).data()));
	EXPECT_FALSE(ChatMediaSecurity::IsPublicIpv6(MakeIpv4Mapped(192, 168, 1, 5).data()));
	EXPECT_TRUE(ChatMediaSecurity::IsPublicIpv6(MakeIpv4Mapped(1, 1, 1, 1).data()));

	EXPECT_FALSE(ChatMediaSecurity::IsPublicIpv6(MakeNat64(127, 0, 0, 1).data()));
	EXPECT_FALSE(ChatMediaSecurity::IsPublicIpv6(MakeNat64(169, 254, 169, 254).data()));
	EXPECT_TRUE(ChatMediaSecurity::IsPublicIpv6(MakeNat64(8, 8, 8, 8).data()));
}

TEST(ChatMediaSecurity, UrlValidationAndAllowlist)
{
	std::string Host;
	EXPECT_TRUE(ChatMediaSecurity::ValidateUrl("https://media.tenor.com/abc/test.gif", Host));
	EXPECT_EQ(Host, "media.tenor.com");
	EXPECT_TRUE(ChatMediaSecurity::IsAllowedHost(Host, ChatMediaSecurity::DEFAULT_ALLOWED_DOMAINS, true));

	EXPECT_TRUE(ChatMediaSecurity::ValidateUrl("https://i.imgur.com/AbCd123.png", Host));
	EXPECT_TRUE(ChatMediaSecurity::IsAllowedHost(Host, ChatMediaSecurity::DEFAULT_ALLOWED_DOMAINS, true));

	EXPECT_TRUE(ChatMediaSecurity::ValidateUrl("https://media.giphy.com/media/123456/giphy.gif", Host));
	EXPECT_TRUE(ChatMediaSecurity::IsAllowedHost(Host, ChatMediaSecurity::DEFAULT_ALLOWED_DOMAINS, true));

	EXPECT_TRUE(ChatMediaSecurity::ValidateUrl("https://media.tenor.com:443/abc/test.gif", Host));

	// Rejected schemes / obfuscation / SSRF attempts
	EXPECT_FALSE(ChatMediaSecurity::ValidateUrl("http://media.tenor.com/abc/test.gif", Host));
	EXPECT_FALSE(ChatMediaSecurity::ValidateUrl("https://tenor.com@evil.com/a.gif", Host));
	EXPECT_FALSE(ChatMediaSecurity::ValidateUrl("https://tenor.com\\evil.com/a.gif", Host));
	EXPECT_FALSE(ChatMediaSecurity::ValidateUrl("https://127.0.0.1/a.gif", Host));
	EXPECT_FALSE(ChatMediaSecurity::ValidateUrl("https://[::1]/a.gif", Host));
	EXPECT_FALSE(ChatMediaSecurity::ValidateUrl("https://2130706433/a.gif", Host));
	EXPECT_FALSE(ChatMediaSecurity::ValidateUrl("https://localhost/a.gif", Host));
	EXPECT_FALSE(ChatMediaSecurity::ValidateUrl("https://tenor.com:8443/a.gif", Host));
	EXPECT_FALSE(ChatMediaSecurity::ValidateUrl("https://media.tenor.com/a.gif#frag", Host));

	// Allowlist enforcement
	EXPECT_FALSE(ChatMediaSecurity::IsAllowedHost("gifs.teeworlds.xyz", ChatMediaSecurity::DEFAULT_ALLOWED_DOMAINS, true));
	EXPECT_FALSE(ChatMediaSecurity::IsAllowedHost("evil-tenor.com", ChatMediaSecurity::DEFAULT_ALLOWED_DOMAINS, true));
	EXPECT_FALSE(ChatMediaSecurity::IsAllowedHost("tenor.com.evil.org", ChatMediaSecurity::DEFAULT_ALLOWED_DOMAINS, true));
}

TEST(ChatMediaSecurity, RedirectValidation)
{
	std::string Resolved;
	EXPECT_TRUE(ChatMediaSecurity::ResolveAndValidateRedirect(
		"https://tenor.com/view/test",
		"https://media.tenor.com/xyz/test.gif",
		ChatMediaSecurity::DEFAULT_ALLOWED_DOMAINS,
		true,
		Resolved));
	EXPECT_EQ(Resolved, "https://media.tenor.com/xyz/test.gif");

	EXPECT_TRUE(ChatMediaSecurity::ResolveAndValidateRedirect(
		"https://imgur.com/abc",
		"/download/abc.png",
		ChatMediaSecurity::DEFAULT_ALLOWED_DOMAINS,
		true,
		Resolved));
	EXPECT_EQ(Resolved, "https://imgur.com/download/abc.png");

	EXPECT_FALSE(ChatMediaSecurity::ResolveAndValidateRedirect(
		"https://tenor.com/view/test",
		"https://evil-tracker.example/pixel.gif",
		ChatMediaSecurity::DEFAULT_ALLOWED_DOMAINS,
		true,
		Resolved));
	EXPECT_FALSE(ChatMediaSecurity::ResolveAndValidateRedirect(
		"https://tenor.com/view/test",
		"http://media.tenor.com/xyz/test.gif",
		ChatMediaSecurity::DEFAULT_ALLOWED_DOMAINS,
		true,
		Resolved));
	EXPECT_FALSE(ChatMediaSecurity::ResolveAndValidateRedirect(
		"https://tenor.com/view/test",
		"https://127.0.0.1/internal.gif",
		ChatMediaSecurity::DEFAULT_ALLOWED_DOMAINS,
		true,
		Resolved));
}

TEST(ChatMediaSecurity, MagicBytesAndBombs)
{
	const std::vector<unsigned char> GoodGif = {'G', 'I', 'F', '8', '9', 'a', 1, 0, 1, 0, 0, 0, 0};
	EXPECT_EQ(ChatMediaSecurity::DetectStrictMediaKind(GoodGif.data(), GoodGif.size()), ChatMediaSecurity::EMediaPayloadKind::ANIMATED);

	const std::vector<unsigned char> GoodPng = MakePngIhdr(512, 512);
	EXPECT_EQ(ChatMediaSecurity::DetectStrictMediaKind(GoodPng.data(), GoodPng.size()), ChatMediaSecurity::EMediaPayloadKind::PHOTO);

	const std::vector<unsigned char> BombPng = MakePngIhdr(65535, 65535);
	EXPECT_FALSE(ChatMediaSecurity::IsBoundedPngHeader(BombPng.data(), BombPng.size()));
	EXPECT_EQ(ChatMediaSecurity::DetectStrictMediaKind(BombPng.data(), BombPng.size()), ChatMediaSecurity::EMediaPayloadKind::UNKNOWN);

	const std::vector<unsigned char> HugeValidPng = MakePngIhdr(4096, 4096);
	EXPECT_FALSE(ChatMediaSecurity::IsBoundedPngHeader(HugeValidPng.data(), HugeValidPng.size()));

	const std::string HlsPayload = "#EXTM3U\n#EXT-X-MEDIA:TYPE=AUDIO\nfile:///etc/passwd";
	EXPECT_EQ(ChatMediaSecurity::DetectStrictMediaKind(reinterpret_cast<const unsigned char *>(HlsPayload.data()), HlsPayload.size()), ChatMediaSecurity::EMediaPayloadKind::UNKNOWN);

	const std::string ConcatPayload = "ffconcat version 1.0\nfile /etc/passwd";
	EXPECT_EQ(ChatMediaSecurity::DetectStrictMediaKind(reinterpret_cast<const unsigned char *>(ConcatPayload.data()), ConcatPayload.size()), ChatMediaSecurity::EMediaPayloadKind::UNKNOWN);

	const std::string SvgPayload = "<svg xmlns=\"http://www.w3.org/2000/svg\"></svg>";
	EXPECT_EQ(ChatMediaSecurity::DetectStrictMediaKind(reinterpret_cast<const unsigned char *>(SvgPayload.data()), SvgPayload.size()), ChatMediaSecurity::EMediaPayloadKind::UNKNOWN);

	bool IsHtml = false;
	EXPECT_TRUE(ChatMediaSecurity::IsAllowedContentType("image/gif; charset=binary", false, IsHtml));
	EXPECT_FALSE(IsHtml);
	EXPECT_FALSE(ChatMediaSecurity::IsAllowedContentType("image/svg+xml", false, IsHtml));
	EXPECT_FALSE(ChatMediaSecurity::IsAllowedContentType("application/vnd.apple.mpegurl", false, IsHtml));
	EXPECT_FALSE(ChatMediaSecurity::IsAllowedContentType("text/html; charset=utf-8", false, IsHtml));
	EXPECT_TRUE(ChatMediaSecurity::IsAllowedContentType("text/html; charset=utf-8", true, IsHtml));
	EXPECT_TRUE(IsHtml);
}

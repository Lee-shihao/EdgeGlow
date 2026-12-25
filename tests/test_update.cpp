#include "test_framework.h"

#include "update_check.h"

#include <cstring>

TEST_CASE(UpdateCheck_ParseVersion)
{
    int v[4] = {};
    CHECK_TRUE(UpdateCheck::ParseVersion("1.2.2", v));
    CHECK_EQ(v[0], 1);
    CHECK_EQ(v[1], 2);
    CHECK_EQ(v[2], 2);
    CHECK_EQ(v[3], 0);

    CHECK_TRUE(UpdateCheck::ParseVersion("v1.10.3", v));
    CHECK_EQ(v[0], 1);
    CHECK_EQ(v[1], 10);
    CHECK_EQ(v[2], 3);
    CHECK_EQ(v[3], 0);

    CHECK_TRUE(UpdateCheck::ParseVersion("V2.0.1.4", v));
    CHECK_EQ(v[3], 4);

    CHECK_FALSE(UpdateCheck::ParseVersion(nullptr, v));
    CHECK_FALSE(UpdateCheck::ParseVersion("", v));
    CHECK_FALSE(UpdateCheck::ParseVersion("v", v));
    CHECK_FALSE(UpdateCheck::ParseVersion("1.2.", v));
    CHECK_FALSE(UpdateCheck::ParseVersion("1.2.3-beta", v));
    CHECK_FALSE(UpdateCheck::ParseVersion("1..2", v));
    CHECK_FALSE(UpdateCheck::ParseVersion("1.2.3.4.5", v));
    CHECK_FALSE(UpdateCheck::ParseVersion("99999999999999999999", v));
}

TEST_CASE(UpdateCheck_IsNewer)
{
    const int local[4] = {1, 2, 2, 0};
    int remote[4] = {};
    CHECK_TRUE(UpdateCheck::ParseVersion("1.2.3", remote));
    CHECK_TRUE(UpdateCheck::IsNewer(remote, local));
    CHECK_TRUE(UpdateCheck::ParseVersion("1.10.0", remote));
    CHECK_TRUE(UpdateCheck::IsNewer(remote, local));
    CHECK_TRUE(UpdateCheck::ParseVersion("2.0.0", remote));
    CHECK_TRUE(UpdateCheck::IsNewer(remote, local));
    CHECK_TRUE(UpdateCheck::ParseVersion("1.2.2.1", remote));
    CHECK_TRUE(UpdateCheck::IsNewer(remote, local));

    CHECK_TRUE(UpdateCheck::ParseVersion("1.2.2", remote));
    CHECK_FALSE(UpdateCheck::IsNewer(remote, local));
    CHECK_TRUE(UpdateCheck::ParseVersion("1.2.1", remote));
    CHECK_FALSE(UpdateCheck::IsNewer(remote, local));
    CHECK_FALSE(UpdateCheck::IsNewer(local, local));
}

TEST_CASE(UpdateCheck_ExtractTag)
{
    const char json[] =
        "{\"tag_name\": \"v1.2.3\", \"name\": \"Release 1.2.3\", \"prerelease\": false}";
    char tag[64] = {};
    CHECK_TRUE(UpdateCheck::ExtractTag(json, sizeof(json) - 1, tag, sizeof(tag)));
    CHECK_EQ(std::strcmp(tag, "v1.2.3"), 0);

    const char spaced[] = "{\n  \"tag_name\"  :  \"1.3.0\"\n}";
    CHECK_TRUE(UpdateCheck::ExtractTag(spaced, sizeof(spaced) - 1, tag, sizeof(tag)));
    CHECK_EQ(std::strcmp(tag, "1.3.0"), 0);

    const char missing[] = "{\"name\": \"Release\"}";
    CHECK_FALSE(UpdateCheck::ExtractTag(missing, sizeof(missing) - 1, tag, sizeof(tag)));

    const char malformed[] = "{\"tag_name\": 123}";
    CHECK_FALSE(UpdateCheck::ExtractTag(malformed, sizeof(malformed) - 1, tag, sizeof(tag)));

    CHECK_FALSE(UpdateCheck::ExtractTag(nullptr, 0, tag, sizeof(tag)));
    CHECK_FALSE(UpdateCheck::ExtractTag(json, sizeof(json) - 1, nullptr, sizeof(tag)));
    CHECK_FALSE(UpdateCheck::ExtractTag(json, sizeof(json) - 1, tag, 1));
    CHECK_FALSE(UpdateCheck::ExtractTag(json, 4, tag, sizeof(tag)));
}

TEST_CASE(UpdateCheck_AssetNamingAndUrl)
{
    CHECK_EQ(UpdateCheck::BuildInstallerUrl("1.4.0", false),
             std::string("https://github.com/Lee-shihao/EdgeGlow/releases/download/v1.4.0/EdgeGlow-Setup-1.4.0.exe"));
    CHECK_EQ(UpdateCheck::BuildInstallerUrl("1.4.0", true),
             std::string("https://github.com/Lee-shihao/EdgeGlow/releases/download/v1.4.0/EdgeGlow-Portable-1.4.0.exe"));
    CHECK_EQ(UpdateCheck::LocalInstallerFileName("1.4.0", false), std::wstring(L"EdgeGlow-Setup-1.4.0.exe"));
    CHECK_EQ(UpdateCheck::LocalInstallerFileName("1.4.0", true), std::wstring(L"EdgeGlow-Portable-1.4.0.exe"));

    // Updates directory ends with \EdgeGlow\updates.
    const std::wstring dir = UpdateCheck::UpdatesDirectory();
    CHECK_TRUE(dir.size() >= 17);
    CHECK_EQ(dir.compare(dir.size() - 17, 17, L"\\EdgeGlow\\updates"), 0);
}

#include <base/str.h>

#include <gtest/gtest.h>
#include <insta/server/skin_info_manager.h>

TEST(InstaSkinInfo, CachePreservesPriorityAndExplicitValues)
{
	CSkinInfoManager Manager;
	CTeeInfo Info{};
	str_copy(Info.m_aSkinName, "default");
	Info.m_ColorBody = 123;
	Info.m_ColorFeet = 456;
	Info.m_UseCustomColor = true;
	str_copy(Info.m_aaSkinPartNames[protocol7::SKINPART_BODY], "standard");
	str_copy(Info.m_aaSkinPartNames[protocol7::SKINPART_EYES], "negative");
	Manager.SetUserChoice(Info);
	Manager.OnSendNetMessage7();
	EXPECT_FALSE(Manager.NeedsNetMessage7());
	Manager.SetColorBody(ESkinPrio::LOW, 42);
	Manager.SetColorBody(ESkinPrio::RAINBOW, 99);
	Manager.SetColorBody(ESkinPrio::HIGH, 0);
	Manager.SetUseCustomColor(ESkinPrio::HIGH, false);
	Manager.SetSkinName(ESkinPrio::HIGH, "");
	EXPECT_EQ(Manager.TeeInfoRef().m_ColorBody, 0);
	EXPECT_FALSE(Manager.TeeInfoRef().m_UseCustomColor);
	EXPECT_STREQ(Manager.TeeInfoRef().m_aSkinName, "");
	EXPECT_STREQ(Manager.TeeInfoRef().m_aaSkinPartNames[protocol7::SKINPART_EYES], "negative");
	const CTeeInfo Snapshot = Manager.TeeInfo();
	Manager.OnSendNetMessage7();
	for(int i = 0; i < 10; ++i)
	{
		Manager.SetColorBody(ESkinPrio::HIGH, 0);
		Manager.SetSkinName(ESkinPrio::HIGH, "");
		Manager.SetUseCustomColor(ESkinPrio::HIGH, false);
		Manager.UnsetColorFeet(ESkinPrio::HIGH);
		EXPECT_FALSE(Manager.NeedsNetMessage7());
	}
	Manager.UnsetAll(ESkinPrio::HIGH);
	EXPECT_TRUE(Manager.NeedsNetMessage7());
	EXPECT_EQ(Manager.TeeInfoRef().m_ColorBody, 99);
	EXPECT_EQ(Snapshot.m_ColorBody, 0);
	EXPECT_TRUE(Manager.TeeInfoRef().m_UseCustomColor);
	Manager.UnsetAll(ESkinPrio::RAINBOW);
	EXPECT_EQ(Manager.TeeInfoRef().m_ColorBody, 42);
	Manager.UnsetAll(ESkinPrio::LOW);
	EXPECT_EQ(Manager.TeeInfoRef().m_ColorBody, 123);
	EXPECT_STREQ(Manager.TeeInfoRef().m_aaSkinPartNames[protocol7::SKINPART_BODY], "standard");
	Manager.OnSendNetMessage7();
	str_copy(Info.m_aaSkinPartNames[protocol7::SKINPART_EYES], "standard");
	Manager.SetUserChoice(Info);
	EXPECT_FALSE(Manager.NeedsNetMessage7()); // Existing comparator checks 0.6 fields only.
	EXPECT_STREQ(Manager.TeeInfoRef().m_aaSkinPartNames[protocol7::SKINPART_EYES], "standard");
}

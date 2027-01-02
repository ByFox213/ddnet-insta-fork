#include "gameworld.h"

#include <base/mem.h>

#include <game/server/entities/character.h>
#include <game/server/player.h>

#include <insta/server/entities/text/laser.h>
#include <insta/server/entities/text/projectile.h>

#include <array>
#include <vector>

class CTextTestServer : public CServer
{
public:
	void SetTestTick(int Tick) { m_CurrentGameTick = Tick; }
};

class CTextWorld : public InstaGameWorld
{
public:
	CTextWorld() :
		InstaGameWorld(nullptr, new CTextTestServer)
	{
	}
};

TEST_F(CTextWorld, InstaTextGeometryAndIdRelease)
{
	const vec2 Origin(120, 200);
	auto *pFull = new CLaserText(&GameServer()->m_World, CClientMask().set(0), Origin, 50, "A f!");
	ASSERT_GT(pFull->m_vData.size(), 3u);
	std::array<vec2, 3> aPositions;
	for(size_t i = 0; i < aPositions.size(); ++i)
		aPositions[i] = pFull->m_vData[i].m_Pos;
	const float Center = pFull->m_CenterX;
	// First three pixels of the legacy 'A' glyph, before the horizontal centering step.
	EXPECT_EQ(aPositions[0], Origin + vec2(16.0f * 0.70f, 0));
	EXPECT_EQ(aPositions[1], Origin + vec2(2.0f * 16.0f * 0.70f, 0));
	EXPECT_EQ(aPositions[2], Origin + vec2(0, 16.0f * 0.70f));
	EXPECT_FLOAT_EQ(Center, ((4.75f + 1.65f + 4.75f + 1.75f) * 16.0f * 0.70f) / 2.0f);
	pFull->Reset();
	pFull->Destroy();
	m_pServer->m_IdPool.TimeoutIds();

	// Exhaust the actual snap pool, then expose only three IDs.
	std::vector<int> vReserved;
	while(auto Id = m_pServer->SnapNewId())
		vReserved.push_back(*Id);
	ASSERT_GE(vReserved.size(), 3u);
	std::array<int, 3> aReleased;
	for(auto &Id : aReleased)
	{
		Id = vReserved.back();
		vReserved.pop_back();
		m_pServer->SnapFreeId(Id);
	}
	m_pServer->m_IdPool.TimeoutIds();
	auto *pPartial = new CLaserText(&GameServer()->m_World, CClientMask().set(0), Origin, 50, "A f!");
	ASSERT_EQ(pPartial->m_vData.size(), 3u);
	EXPECT_FLOAT_EQ(pPartial->m_CenterX, Center);
	std::array<int, 3> aActualIds;
	for(size_t i = 0; i < aPositions.size(); ++i)
	{
		EXPECT_EQ(pPartial->m_vData[i].m_Pos, aPositions[i]);
		aActualIds[i] = pPartial->m_vData[i].m_Id;
	}
	pPartial->Reset();
	pPartial->Destroy();
	m_pServer->m_IdPool.TimeoutIds();
	std::array<int, 3> aReused;
	for(auto &Id : aReused)
	{
		auto Reused = m_pServer->SnapNewId();
		ASSERT_TRUE(Reused.has_value());
		Id = *Reused;
	}
	std::sort(aReleased.begin(), aReleased.end());
	std::sort(aActualIds.begin(), aActualIds.end());
	std::sort(aReused.begin(), aReused.end());
	EXPECT_EQ(aActualIds, aReleased);
	EXPECT_EQ(aReused, aReleased);
	for(int Id : aReused)
		m_pServer->SnapFreeId(Id);
	for(int Id : vReserved)
		m_pServer->SnapFreeId(Id);
}

TEST_F(CTextWorld, InstaProjectileTextSnapshotParity)
{
	GameServer()->CreatePlayer(0, TEAM_GAME, true, -1);
	CPlayer *pPlayer = GameServer()->m_apPlayers[0];
	ASSERT_NE(pPlayer, nullptr);
	pPlayer->m_ShowAll = false;
	pPlayer->m_ViewPos = vec2(0, 0);
	pPlayer->m_NetworkClipRadius = vec2(100, 100);
	auto *pText = new CProjectileText(&GameServer()->m_World, CClientMask().set(0), vec2(0, 0), 50, "MMMMMMMMMMMMMMMMMMMMMMMMMMMMMMM");
	ASSERT_GE(pText->m_vData.size(), 135u);
	const int OriginalTick = m_pServer->Tick();
	for(int Parity : {0, 1})
	{
		static_cast<CTextTestServer *>(m_pServer)->SetTestTick((OriginalTick & ~1) | Parity);
		for(bool Sixup : {false, true})
		{
			auto &Builder = m_pServer->m_SnapshotBuilder;
			CSnapshotBuffer Expected, Actual, Empty, Masked;
			Builder.Init(Sixup);
			int Idx = 0;
			for(const auto &Data : pText->m_vData)
			{
				const vec2 Pos = Data.m_Pos - vec2(pText->m_CenterX, 0);
				if(pText->NetworkClipped(0, Pos))
					continue;
				if(((Idx++ + m_pServer->Tick()) & 1) != 0)
					continue;
				CNetObj_DDNetProjectile Proj{};
				Proj.m_X = round_to_int(Pos.x * 100.0f);
				Proj.m_Y = round_to_int(Pos.y * 100.0f);
				Proj.m_Type = WEAPON_HAMMER;
				Proj.m_Owner = -1;
				GameServer()->Server()->SnapNewItem(Data.m_Id, Proj);
			}
			EXPECT_GT(Idx, 0);
			EXPECT_LT(size_t(Idx), pText->m_vData.size());
			const int ExpectedSize = Builder.Finish(&Expected);
			Builder.Init(Sixup);
			pText->Snap(0);
			const int ActualSize = Builder.Finish(&Actual);
			ASSERT_EQ(ActualSize, ExpectedSize);
			EXPECT_EQ(mem_comp(Expected.m_aData, Actual.m_aData, ActualSize), 0);
			Builder.Init(Sixup);
			const int EmptySize = Builder.Finish(&Empty);
			Builder.Init(Sixup);
			pText->Snap(1);
			const int MaskedSize = Builder.Finish(&Masked);
			ASSERT_EQ(MaskedSize, EmptySize);
			EXPECT_EQ(mem_comp(Empty.m_aData, Masked.m_aData, MaskedSize), 0);
		}
	}
	static_cast<CTextTestServer *>(m_pServer)->SetTestTick(OriginalTick);
	pText->Reset();
	pText->Destroy();
}

TEST_F(CTextWorld, InstaLaserTextSnapshotParity)
{
	GameServer()->CreatePlayer(0, TEAM_GAME, true, -1);
	CPlayer *pPlayer = GameServer()->m_apPlayers[0];
	ASSERT_NE(pPlayer, nullptr);
	pPlayer->m_ShowAll = false;
	pPlayer->m_ViewPos = vec2(0, 0);
	pPlayer->m_NetworkClipRadius = vec2(70, 100);
	auto *pText = new CLaserText(&GameServer()->m_World, CClientMask().set(0), vec2(0, 0), 50, "A f! A f!");
	for(bool Sixup : {false, true})
	{
		auto &Builder = m_pServer->m_SnapshotBuilder;
		CSnapshotBuffer Expected, Actual;
		Builder.Init(Sixup);
		size_t Count = 0;
		for(const auto &Data : pText->m_vData)
		{
			const vec2 Pos = Data.m_Pos - vec2(pText->m_CenterX, 0);
			if(pText->NetworkClipped(0, Pos))
				continue;
			CNetObj_DDNetLaser Obj{};
			Obj.m_ToX = Obj.m_FromX = (float)Pos.x;
			Obj.m_ToY = Obj.m_FromY = (float)Pos.y;
			Obj.m_StartTick = m_pServer->Tick();
			Obj.m_Owner = -1;
			Obj.m_Type = LASERTYPE_RIFLE;
			Obj.m_Flags = LASERFLAG_NO_PREDICT;
			GameServer()->Server()->SnapNewItem(Data.m_Id, Obj);
			Count++;
		}
		EXPECT_GT(Count, 0u);
		EXPECT_LT(Count, pText->m_vData.size());
		const int ExpectedSize = Builder.Finish(&Expected);
		Builder.Init(Sixup);
		pText->Snap(0);
		const int ActualSize = Builder.Finish(&Actual);
		ASSERT_EQ(ActualSize, ExpectedSize);
		EXPECT_EQ(mem_comp(Expected.m_aData, Actual.m_aData, ActualSize), 0);
	}
	pText->Reset();
	pText->Destroy();
}

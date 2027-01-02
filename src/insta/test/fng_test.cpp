#include "gameworld.h"

#include <game/mapitems.h>
#include <game/mapitems_insta.h>
#include <game/server/entities/character.h>

#include <random>

TEST_F(InstaGameWorld, InstaFngSpikeSamplesMatchLegacy)
{
	constexpr int aSpikes[] = {
		TILE_FNG_SPIKE_RED, TILE_FNG_SPIKE_BLUE, TILE_FNG_SPIKE_NORMAL,
		TILE_FNG_SPIKE_GOLD, TILE_FNG_SPIKE_GREEN, TILE_FNG_SPIKE_PURPLE};
	CNetObj_PlayerInput Input = {};
	CCharacter *pChr = new(0) CCharacter(&GameServer()->m_World, Input);
	GameServer()->m_World.InsertEntity(pChr);
	CCollision *pCollision = GameServer()->Collision();
	const int Width = pCollision->GetWidth(), Height = pCollision->GetHeight();
	ASSERT_GE(Width, 2);
	ASSERT_GE(Height, 2);
	// The mutable collision map belongs to this isolated world.
	CTile *pGame = const_cast<CTile *>(pCollision->GameLayer());
	CTile *pFront = const_cast<CTile *>(pCollision->FrontLayer());
	ASSERT_NE(pGame, nullptr);
	auto Legacy = [&]() {
		int ClosestTile = 0;
		float ClosestDistance = 1000;
		for(int Spike : aSpikes)
		{
			float Dist = pChr->DistToTouchingTile(Spike);
			if(Dist > 1000 || Dist > ClosestDistance)
				continue;
			ClosestDistance = Dist;
			ClosestTile = Spike;
		}
		return ClosestTile;
	};
	std::mt19937 Rng(12345);
	constexpr int aTiles[] = {0, 1, 3, 7, 8, 9, 10, 14, 15, 255};
	for(int i = 0; i < 128; ++i)
	{
		for(int j = 0; j < Width * Height; ++j)
		{
			pGame[j].m_Index = aTiles[Rng() % std::size(aTiles)];
			if(pFront)
				pFront[j].m_Index = aTiles[Rng() % std::size(aTiles)];
		}
		for(int j = 0; j < 256; ++j)
		{
			pChr->m_Pos = vec2(float(int(Rng() % (Width * 64 + 128)) - 64) / 2.0f,
				float(int(Rng() % (Height * 64 + 128)) - 64) / 2.0f);
			EXPECT_EQ(pChr->ClosestTouchingFngSpike(), Legacy()) << pChr->m_Pos.x << "," << pChr->m_Pos.y;
		}
	}
	for(int j = 0; j < Width * Height; ++j)
	{
		pGame[j].m_Index = 0;
		if(pFront)
			pFront[j].m_Index = 0;
	}
	pChr->m_Pos = vec2(32, 32);
	pGame[0].m_Index = TILE_FNG_SPIKE_RED;
	pGame[1].m_Index = TILE_FNG_SPIKE_PURPLE;
	EXPECT_EQ(Legacy(), TILE_FNG_SPIKE_PURPLE);
	EXPECT_EQ(pChr->ClosestTouchingFngSpike(), Legacy());
	pGame[1].m_Index = 0;
	if(pFront)
	{
		pFront[1].m_Index = TILE_FNG_SPIKE_PURPLE;
		EXPECT_EQ(Legacy(), TILE_FNG_SPIKE_PURPLE);
		EXPECT_EQ(pChr->ClosestTouchingFngSpike(), Legacy());
	}
}

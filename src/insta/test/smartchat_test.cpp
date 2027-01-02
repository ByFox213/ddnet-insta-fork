#include "gameworld.h"

#include <game/server/player.h>

#include <insta/server/gamemodes/base_pvp/base_pvp.h>

class CInstaDmWorld : public InstaGameWorld
{
public:
	CInstaDmWorld() :
		InstaGameWorld("dm")
	{
	}
};

TEST_F(CInstaDmWorld, SmartChatMatchesLegacyCounts)
{
	auto *pController = dynamic_cast<CGameControllerBasePvp *>(GameServer()->m_pController);
	ASSERT_NE(pController, nullptr);
	for(int i = 0; i < 4; ++i)
		GameServer()->CreatePlayer(i, i < 2 ? int(TEAM_GAME) : int(TEAM_SPECTATORS), true, -1);
	for(int State = 0; State < 256; ++State)
	{
		int Afks = 0;
		for(int i = 0; i < 4; ++i)
		{
			CPlayer *pPlayer = GameServer()->m_apPlayers[i];
			ASSERT_NE(pPlayer, nullptr);
			pPlayer->m_IsCompetitiveAfk = (State >> (i * 2)) & 1;
			pPlayer->m_IsDead = (State >> (i * 2 + 1)) & 1;
			if(pPlayer->m_IsCompetitiveAfk && pPlayer->GetTeam() != TEAM_SPECTATORS)
				Afks++;
		}
		const int Active = pController->NumActivePlayers();
		for(int FreeSlots = 0; FreeSlots < 2; ++FreeSlots)
		{
			g_Config.m_SvSpectatorSlots = m_pServer->MaxClients() - Active - FreeSlots;
			const bool Expected = Active < 2 || (Afks > 1 && FreeSlots);
			EXPECT_EQ(pController->DetectedCasualRound(), Expected);
		}
	}
	// A casual round with muted chat must reopen it exactly as before.
	ASSERT_EQ(m_pServer->Tick() % 10, 0);
	g_Config.m_SvSpectatorSlots = 0;
	for(int i = 0; i < 2; ++i)
		GameServer()->m_apPlayers[i]->m_IsCompetitiveAfk = true;
	ASSERT_TRUE(pController->DetectedCasualRound());
	for(int ChatMode : {0, 1, 2})
	{
		g_Config.m_SvTournamentChat = ChatMode;
		pController->SmartChatTick();
		EXPECT_EQ(g_Config.m_SvTournamentChat, 0);
	}
}

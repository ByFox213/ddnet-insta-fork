#include "gameworld.h"

#include <engine/message.h>

#include <game/server/entities/character.h>
#include <game/server/player.h>

#include <vector>

TEST_F(InstaGameWorld, InstaWinningScoreIncludesTiesAndSpectators)
{
	ASSERT_FALSE(GameServer()->m_pController->IsTeamPlay());
	GameServer()->CreatePlayer(0, TEAM_GAME, true, -1);
	GameServer()->CreatePlayer(1, TEAM_GAME, true, -1);
	GameServer()->CreatePlayer(2, TEAM_SPECTATORS, true, -1);
	auto *pController = GameServer()->m_pController;
	auto *pFirst = GameServer()->m_apPlayers[0];
	auto *pSecond = GameServer()->m_apPlayers[1];
	auto *pSpectator = GameServer()->m_apPlayers[2];
	ASSERT_NE(pFirst, nullptr);
	ASSERT_NE(pSecond, nullptr);
	ASSERT_NE(pSpectator, nullptr);
	pFirst->m_Score = -1;
	EXPECT_FALSE(pController->HasWinningScore(pFirst));
	pFirst->m_Score = 0;
	EXPECT_FALSE(pController->HasWinningScore(pFirst));
	pFirst->m_Score = 3;
	pSecond->m_Score = 3;
	EXPECT_TRUE(pController->HasWinningScore(pFirst));
	EXPECT_TRUE(pController->HasWinningScore(pSecond));
	pSpectator->m_Score = 4;
	EXPECT_FALSE(pController->HasWinningScore(pFirst));
	pSpectator->m_Score = 3;
	EXPECT_TRUE(pController->HasWinningScore(pFirst));
}

class CRainbowTestServer : public CServer
{
public:
	void SetTestTick(int Tick) { m_CurrentGameTick = Tick; }
	bool m_CaptureSkinChanges = false;
	std::vector<int> m_vSkinChangeRecipients;

	int SendMsg(CMsgPacker *pMsg, int Flags, int ClientId) override
	{
		if(m_CaptureSkinChanges && pMsg->m_NoTranslate && !pMsg->m_System && pMsg->m_MsgId == protocol7::NETMSGTYPE_SV_SKINCHANGE)
		{
			CUnpacker Unpacker;
			Unpacker.Reset(pMsg->Data(), pMsg->Size());
			if(Unpacker.GetInt() == 0)
			{
				EXPECT_EQ(Flags, MSGFLAG_VITAL | MSGFLAG_NORECORD);
				m_vSkinChangeRecipients.push_back(ClientId);
			}
			return 0;
		}
		return CServer::SendMsg(pMsg, Flags, ClientId);
	}
};

class CInstaDdRaceWorld : public InstaGameWorld
{
public:
	CInstaDdRaceWorld() :
		InstaGameWorld("ddrace", new CRainbowTestServer)
	{
	}
};

TEST_F(CInstaDdRaceWorld, RainbowRecipientsAndInvocationScope)
{
	ASSERT_FALSE(GameServer()->m_pController->IsTeamPlay());
	for(int i = 0; i < 6; ++i)
	{
		GameServer()->CreatePlayer(i, i == 5 ? int(TEAM_SPECTATORS) : int(TEAM_GAME), true, -1);
		// CreatePlayer bypasses the connection setup that maps the source to a Sixup ID.
		auto &Client = m_pServer->m_aClients[i];
		Client.Reset();
		Client.m_Sixup = i != 0 && i != 4;
		Client.m_aIdMap[0] = 0;
		Client.m_aReverseIdMap[0] = 0;
	}
	CPlayer *pSource = GameServer()->m_apPlayers[0];
	ASSERT_NE(pSource, nullptr);
	pSource->ForceSpawn(vec2(0, 0));
	ASSERT_NE(pSource->GetCharacter(), nullptr);
	pSource->Rainbow(true);
	const vec2 Near = pSource->GetCharacter()->GetPos();
	for(int i = 0; i < 6; ++i)
	{
		CPlayer *pPlayer = GameServer()->m_apPlayers[i];
		ASSERT_NE(pPlayer, nullptr);
		pPlayer->m_ShowAll = false;
		pPlayer->m_PlayerFlags = i == 3 ? PLAYERFLAG_SCOREBOARD : 0;
		pPlayer->m_ViewPos = Near + vec2(i == 1 || i == 4 ? 0 : 10000, 0);
		pPlayer->m_NetworkClipRadius = vec2(100, 100);
	}
	auto *pServer = static_cast<CRainbowTestServer *>(m_pServer);
	const int OriginalTick = m_pServer->Tick();
	pServer->SetTestTick((OriginalTick + 3) & ~3);
	pServer->m_CaptureSkinChanges = true;
	auto Check = [&](int SourceScore, int SpectatorScore, const std::vector<int> &vExpected) {
		pSource->m_Score = SourceScore;
		GameServer()->m_apPlayers[5]->m_Score = SpectatorScore;
		pSource->RainbowTick();
		pServer->m_vSkinChangeRecipients.clear();
		GameServer()->m_pController->Tick();
		EXPECT_EQ(pServer->m_vSkinChangeRecipients, vExpected);
	};
	GameServer()->m_apPlayers[1]->m_Score = 3;
	Check(0, 0, {1, 3});
	Check(3, 0, {1, 2, 3, 5}); // tie is a win
	Check(3, 4, {1, 3}); // spectator score still counts
	Check(5, 4, {1, 2, 3, 5}); // winner lookup is fresh on each invocation
	pServer->m_CaptureSkinChanges = false;
	pServer->SetTestTick(OriginalTick);
}

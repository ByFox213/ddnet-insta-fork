#include "test.h"

#include <base/logger.h>
#include <base/mem.h>
#include <base/types.h>

#include <engine/engine.h>
#include <engine/http.h>
#include <engine/kernel.h>
#include <engine/message.h>
#include <engine/server/databases/connection.h>
#include <engine/server/databases/connection_pool.h>
#include <engine/server/register.h>
#include <engine/server/server.h>
#include <engine/server/server_logger.h>
#include <engine/shared/assertion_logger.h>
#include <engine/shared/config.h>

#include <generated/protocol.h>

#include <game/mapitems.h>
#include <game/mapitems_insta.h>
#include <game/server/entities/character.h>
#include <game/server/entities/laser.h>
#include <game/server/gamecontext.h>
#include <game/server/gamecontroller.h>
#include <game/server/gameworld.h>
#include <game/server/player.h>
#include <game/version.h>

#include <gtest/gtest.h>
#include <insta/server/entities/text/laser.h>
#include <insta/server/entities/text/projectile.h>
#include <insta/server/gamemodes/base_pvp/base_pvp.h>
#include <insta/server/skin_info_manager.h>

#include <algorithm>
#include <array>
#include <limits>
#include <memory>
#include <random>
#include <thread>

bool IsInterrupted()
{
	return false;
}

#if defined(CONF_PLATFORM_ANDROID)
std::vector<std::string> FetchAndroidServerCommandQueue()
{
	return {};
}
#endif

class CInstaTestServer : public CServer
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

class GameWorld : public ::testing::Test // NOLINT(readability-identifier-naming)
{
public:
	IGameServer *m_pGameServer = nullptr;
	CInstaTestServer *m_pServer = nullptr;
	std::unique_ptr<IKernel> m_pKernel;
	CTestInfo m_TestInfo;
	std::unique_ptr<IStorage> m_pStorage;
	CConfig m_ConfigBackup;

	CGameContext *GameServer() // NOLINT(readability-make-member-function-const)
	{
		return (CGameContext *)m_pGameServer;
	}

	explicit GameWorld(const char *pGameType = nullptr)
	{
		m_ConfigBackup = g_Config;

		auto *pServer = new CInstaTestServer;
		m_pServer = pServer;

		m_pKernel = std::unique_ptr<IKernel>(IKernel::Create());
		m_pKernel->RegisterInterface(m_pServer);

		IEngine *pEngine = CreateTestEngine(GAME_NAME);
		m_pKernel->RegisterInterface(pEngine);

		m_TestInfo.m_DeleteTestStorageFilesOnSuccess = true;
		m_pStorage = m_TestInfo.CreateTestStorage();
		EXPECT_NE(m_pStorage, nullptr);
		m_pKernel->RegisterInterface(m_pStorage.get(), false);

		IConsole *pConsole = CreateConsole(CFGFLAG_SERVER | CFGFLAG_ECON).release();
		m_pKernel->RegisterInterface(pConsole);

		IConfigManager *pConfigManager = CreateConfigManager();
		m_pKernel->RegisterInterface(pConfigManager);

		IEngineHttp *pEngineHttp = CreateEngineHttp();
		m_pKernel->RegisterInterface(pEngineHttp); // IEngineHttp
		m_pKernel->RegisterInterface(static_cast<IHttp *>(pEngineHttp), false);

		IEngineAntibot *pEngineAntibot = CreateEngineAntibot();
		m_pKernel->RegisterInterface(pEngineAntibot);
		m_pKernel->RegisterInterface(static_cast<IAntibot *>(pEngineAntibot), false);

		m_pGameServer = CreateGameServer();
		m_pKernel->RegisterInterface(m_pGameServer);

		pEngine->Init();
		pConsole->Init();
		pConfigManager->Init();
		if(pGameType)
			str_copy(g_Config.m_SvGametype, pGameType);

		m_pServer->RegisterCommands();

		EXPECT_NE(m_pServer->LoadMap("coverage"), 0);

		m_pServer->m_RunServer = CServer::RUNNING;

		m_pServer->m_AuthManager.Init();

		{
			int Size = GameServer()->PersistentClientDataSize();
			for(auto &Client : m_pServer->m_aClients)
			{
				Client.m_HasPersistentData = false;
				Client.m_pPersistentData = malloc(Size);
			}
		}
		m_pServer->m_pPersistentData = malloc(GameServer()->PersistentDataSize());
		EXPECT_NE(m_pServer->LoadMap("coverage"), 0);

		EXPECT_TRUE(pEngineHttp->Init(std::chrono::seconds{2})) << "Failed to initialize the HTTP client";

		pServer->m_NetServer.SetCallbacks(
			CServer::NewClientCallback,
			CServer::NewClientNoAuthCallback,
			CServer::ClientRejoinCallback,
			CServer::DelClientCallback, pServer);

		pServer->m_Econ.Init(pServer->Config(), pServer->Console(), &pServer->m_ServerBan);

		pServer->m_Fifo.Init(pServer->Console(), pServer->Config()->m_SvInputFifo, CFGFLAG_SERVER);
		m_pServer->Antibot()->Init();
		GameServer()->OnInit(nullptr);
		pServer->ReadAnnouncementsFile();
		pServer->InitMaplist();
	}

	~GameWorld() override
	{
		m_pServer->m_Econ.Shutdown();
		m_pServer->m_Fifo.Shutdown();
		m_pGameServer->OnShutdown(nullptr);
		m_pServer->DbPool()->OnShutdown();

		g_Config = m_ConfigBackup;
	}
};

TEST_F(GameWorld, DebugDummiesConnectAndDrop)
{
	g_Config.m_DbgDummies = 2;
	m_pServer->UpdateDebugDummies(false);

	const int FirstDummy = m_pServer->MaxClients() - 1;
	const int SecondDummy = m_pServer->MaxClients() - 2;
	EXPECT_TRUE(m_pServer->ClientIngame(FirstDummy));
	EXPECT_TRUE(m_pServer->ClientIngame(SecondDummy));

	g_Config.m_DbgDummies = 1;
	m_pServer->UpdateDebugDummies(false);

	EXPECT_TRUE(m_pServer->ClientIngame(FirstDummy));
	EXPECT_FALSE(m_pServer->ClientIngame(SecondDummy));
}

TEST_F(GameWorld, ClosestCharacter)
{
	CNetObj_PlayerInput Input = {};
	CCharacter *pChr1 = new(0) CCharacter(&GameServer()->m_World, Input);
	pChr1->m_Pos = vec2(0, 0);
	GameServer()->m_World.InsertEntity(pChr1);

	CCharacter *pChr2 = new(1) CCharacter(&GameServer()->m_World, Input);
	pChr2->m_Pos = vec2(10, 10);
	GameServer()->m_World.InsertEntity(pChr2);

	CCharacter *pClosest = GameServer()->m_World.ClosestCharacter(vec2(1, 1), 20, nullptr);
	EXPECT_EQ(pClosest, pChr1);
}

TEST_F(GameWorld, IntersectEntity)
{
	CNetObj_PlayerInput Input = {};
	CCharacter *pChrLeft = new(0) CCharacter(&GameServer()->m_World, Input);
	pChrLeft->m_Pos = vec2(15, 10);
	GameServer()->m_World.InsertEntity(pChrLeft);

	CCharacter *pChrRight = new(1) CCharacter(&GameServer()->m_World, Input);
	pChrRight->m_Pos = vec2(16, 10);
	GameServer()->m_World.InsertEntity(pChrRight);

	float Radius = 5.0f;
	vec2 IntersectAt;
	CCharacter *pIntersectedChar;

	// both tees are exactly on the line
	// if we go intersect left to right we find the left one

	pIntersectedChar = (CCharacter *)GameServer()->m_World.IntersectEntity(
		vec2(10, 10), // intersect from
		vec2(20, 10), // intersect to
		Radius,
		CGameWorld::ENTTYPE_CHARACTER,
		IntersectAt,
		nullptr, // pNotThis
		-1, // CollideWith
		nullptr /* pThisOnly */);
	EXPECT_EQ(pIntersectedChar, pChrLeft);

	// if we intersect right to left we find the right one

	pIntersectedChar = (CCharacter *)GameServer()->m_World.IntersectEntity(
		vec2(20, 10), // intersect from
		vec2(10, 10), // intersect to
		Radius,
		CGameWorld::ENTTYPE_CHARACTER,
		IntersectAt,
		nullptr, // pNotThis
		-1, // CollideWith
		nullptr /* pThisOnly */);
	EXPECT_EQ(pIntersectedChar, pChrRight);

	// but not if we ignore the right one

	pIntersectedChar = (CCharacter *)GameServer()->m_World.IntersectEntity(
		vec2(20, 10), // intersect from
		vec2(10, 10), // intersect to
		Radius,
		CGameWorld::ENTTYPE_CHARACTER,
		IntersectAt,
		pChrRight, // pNotThis
		-1, // CollideWith
		nullptr /* pThisOnly */);
	EXPECT_EQ(pIntersectedChar, pChrLeft);

	// or we force find the left one

	pIntersectedChar = (CCharacter *)GameServer()->m_World.IntersectEntity(
		vec2(20, 10), // intersect from
		vec2(10, 10), // intersect to
		Radius,
		CGameWorld::ENTTYPE_CHARACTER,
		IntersectAt,
		nullptr, // pNotThis
		-1, // CollideWith
		pChrLeft /* pThisOnly */);
	EXPECT_EQ(pIntersectedChar, pChrLeft);

	// pNotThis == pThisOnly => nullptr

	pIntersectedChar = (CCharacter *)GameServer()->m_World.IntersectEntity(
		vec2(20, 10), // intersect from
		vec2(10, 10), // intersect to
		Radius,
		CGameWorld::ENTTYPE_CHARACTER,
		IntersectAt,
		pChrLeft, // pNotThis
		-1, // CollideWith
		pChrLeft /* pThisOnly */);
	EXPECT_EQ(pIntersectedChar, nullptr);

	// the tee closer to the start of the intersection line
	// will not be matched if it is further than Radius away
	// from the line

	vec2 CloserToFromButTooFarFromLine = vec2(11, 11 + Radius + pChrLeft->GetProximityRadius());
	pChrLeft->SetPosition(CloserToFromButTooFarFromLine);
	pChrLeft->m_Pos = CloserToFromButTooFarFromLine;

	pIntersectedChar = (CCharacter *)GameServer()->m_World.IntersectEntity(
		vec2(10, 10), // intersect from
		vec2(20, 10), // intersect to
		Radius,
		CGameWorld::ENTTYPE_CHARACTER,
		IntersectAt,
		nullptr, // pNotThis
		-1, // CollideWith
		nullptr /* pThisOnly */);
	EXPECT_EQ(pIntersectedChar, pChrRight);
}

static bool FindFreeHorizontalSegment(const CCollision *pCollision, float Length, vec2 &OutFrom)
{
	for(int y = 2; y < pCollision->GetHeight() - 2; y++)
	{
		for(int x = 2; x < pCollision->GetWidth() - 2; x++)
		{
			const vec2 From((x + 0.5f) * 32.0f, (y + 0.5f) * 32.0f);
			if(pCollision->IntersectLine(From, From + vec2(Length, 0.0f), nullptr, nullptr) != 0)
				continue;
			bool Free = true;
			for(float Offset = 0.0f; Offset <= Length && Free; Offset += 16.0f)
			{
				const int Index = pCollision->GetPureMapIndex(From + vec2(Offset, 0.0f));
				Free = pCollision->GetTileIndex(Index) == 0 && pCollision->GetFrontTileIndex(Index) == 0 &&
				       pCollision->IsTeleport(Index) == 0 && pCollision->IsTeleportWeapon(Index) == 0;
			}
			if(Free)
			{
				OutFrom = From;
				return true;
			}
		}
	}
	return false;
}

TEST_F(GameWorld, LaserOfPlayerWithoutCharacterHitsOthers)
{
	vec2 From;
	ASSERT_TRUE(FindFreeHorizontalSegment(GameServer()->Collision(), 200.0f, From));
	g_Config.m_SvHit = 1;

	g_Config.m_DbgDummies = 1;
	m_pServer->UpdateDebugDummies(false);
	GameServer()->OnTick();
	CCharacter *pTarget = GameServer()->GetPlayerChar(m_pServer->MaxClients() - 1);
	ASSERT_NE(pTarget, nullptr);
	pTarget->m_Pos = From + vec2(150.0f, 0.0f);
	pTarget->Freeze(10);
	ASSERT_NE(pTarget->m_FreezeTime, 0);

	g_Config.m_DbgDummies = 2;
	m_pServer->UpdateDebugDummies(false);
	const int OwnerId = m_pServer->MaxClients() - 2;
	ASSERT_EQ(GameServer()->GetPlayerChar(OwnerId), nullptr);

	new CLaser(&GameServer()->m_World, From, vec2(1.0f, 0.0f), 800.0f, OwnerId, WEAPON_LASER);

	EXPECT_EQ(pTarget->m_FreezeTime, 0); // NOLINT(clang-analyzer-unix.Malloc)
}

TEST_F(GameWorld, BasicTick)
{
	int ClientId = 0;
	bool Afk = true;
	int LastWhisperTo = -1;
	const int StartTeam = GameServer()->m_pController->GetAutoTeam(ClientId);
	GameServer()->CreatePlayer(ClientId, StartTeam, Afk, LastWhisperTo);

	GameServer()->OnTick();
}

TEST_F(GameWorld, CharacterEmote)
{
	int ClientId = 0;
	bool Afk = true;
	int LastWhisperTo = -1;
	GameServer()->CreatePlayer(ClientId, TEAM_GAME, Afk, LastWhisperTo);
	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	pPlayer->ForceSpawn(vec2(0, 0));
	CCharacter *pChr = pPlayer->GetCharacter();
	ASSERT_NE(pChr, nullptr);

	// afk
	pPlayer->SetAfk(true);
	ASSERT_EQ(pChr->DetermineEyeEmote(), EMOTE_BLINK);

	// not afk
	pPlayer->SetAfk(false);
	ASSERT_EQ(pChr->DetermineEyeEmote(), EMOTE_NORMAL);

	// frozen
	pChr->Freeze(10);
	ASSERT_EQ(pChr->DetermineEyeEmote(), EMOTE_BLINK);

	// frozen and paused
	pPlayer->Pause(CPlayer::PAUSE_PAUSED, true);
	ASSERT_EQ(pChr->DetermineEyeEmote(), EMOTE_NORMAL);

	// ninja jetpack
	pPlayer->Pause(CPlayer::PAUSE_NONE, true);
	pChr->Unfreeze();
	pPlayer->m_NinjaJetpack = true;
	pChr->m_NinjaJetpack = true;
	pChr->SetJetpack(true);
	pChr->SetActiveWeapon(WEAPON_GUN);
	ASSERT_EQ(pChr->DetermineEyeEmote(), EMOTE_HAPPY);

	// /emote angry 3 chat command
	pChr->SetEmote(EMOTE_ANGRY, GameServer()->Server()->Tick() + GameServer()->Server()->TickSpeed() * 3);
	ASSERT_EQ(pChr->DetermineEyeEmote(), EMOTE_ANGRY);

	// /emote angry 3 chat command and frozen
	pChr->Freeze(10);
	ASSERT_EQ(pChr->DetermineEyeEmote(), EMOTE_ANGRY);
}

TEST(Tunings, OutOfRangeBecomesIntMin)
{
	const float IntMin = std::numeric_limits<int>::min() / 100.0f;
	CTuneParam Param;
	EXPECT_EQ((float)(Param = 555555555555555.0f), IntMin);
	EXPECT_EQ((float)(Param = -555555555555555.0f), IntMin);
	EXPECT_EQ((float)(Param = std::numeric_limits<float>::quiet_NaN()), IntMin);
	EXPECT_EQ((float)(Param = 0.5f), 0.5f);
}

// The fork's FNG spike ordering and floating-point tie rules must not change.
TEST_F(GameWorld, InstaFngSpikeSamplesMatchLegacy)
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

TEST_F(GameWorld, InstaTextGeometryAndIdRelease)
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

TEST_F(GameWorld, InstaProjectileTextSnapshotParity)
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
		m_pServer->SetTestTick((OriginalTick & ~1) | Parity);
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
	m_pServer->SetTestTick(OriginalTick);
	pText->Reset();
	pText->Destroy();
}

TEST_F(GameWorld, InstaLaserTextSnapshotParity)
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

TEST_F(GameWorld, InstaWinningScoreIncludesTiesAndSpectators)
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

class InstaDDRaceWorld : public GameWorld
{
public:
	InstaDDRaceWorld() :
		GameWorld("ddrace")
	{
	}
};

TEST_F(InstaDDRaceWorld, RainbowRecipientsAndInvocationScope)
{
	ASSERT_FALSE(GameServer()->m_pController->IsTeamPlay());
	for(int i = 0; i < 6; ++i)
	{
		GameServer()->CreatePlayer(i, i == 5 ? int(TEAM_SPECTATORS) : int(TEAM_GAME), true, -1);
		m_pServer->m_aClients[i].m_Sixup = i != 0 && i != 4;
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
	const int OriginalTick = m_pServer->Tick();
	m_pServer->SetTestTick((OriginalTick + 3) & ~3);
	m_pServer->m_CaptureSkinChanges = true;
	auto Check = [&](int SourceScore, int SpectatorScore, const std::vector<int> &vExpected) {
		pSource->m_Score = SourceScore;
		GameServer()->m_apPlayers[5]->m_Score = SpectatorScore;
		pSource->RainbowTick();
		m_pServer->m_vSkinChangeRecipients.clear();
		GameServer()->m_pController->Tick();
		EXPECT_EQ(m_pServer->m_vSkinChangeRecipients, vExpected);
	};
	GameServer()->m_apPlayers[1]->m_Score = 3;
	Check(0, 0, {1, 3});
	Check(3, 0, {1, 2, 3, 5}); // tie is a win
	Check(3, 4, {1, 3}); // spectator score still counts
	Check(5, 4, {1, 2, 3, 5}); // winner lookup is fresh on each invocation
	m_pServer->m_CaptureSkinChanges = false;
	m_pServer->SetTestTick(OriginalTick);
}

class InstaDmWorld : public GameWorld
{
public:
	InstaDmWorld() :
		GameWorld("dm")
	{
	}
};

TEST_F(InstaDmWorld, SmartChatMatchesLegacyCounts)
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
